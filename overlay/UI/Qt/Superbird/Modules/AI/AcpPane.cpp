/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/AcpPane.h>
#include <UI/Qt/Superbird/Modules/AI/AiModule.h>
#include <UI/Qt/Superbird/Modules/AI/AiText.h>
#include <UI/Qt/Superbird/Modules/AI/Core/AcpClient.h>

#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QTemporaryFile>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <csignal>
#if defined(Q_OS_MACOS)
#    include <sys/xattr.h>
#endif
#include <map>
#include <memory>
#include <unistd.h>

namespace Superbird {

using namespace Ai;

namespace {

// How long an agent has to start (fetch its adapter, answer, open a session) before the pane gives up on it. A sign-in
// the person is doing has no limit; they can cancel it.
constexpr int START_TIMEOUT_MS = 3 * 60'000;
// How long an ended agent has to quit before it is made to.
constexpr int KILL_AFTER_MS = 3000;
// A line from an agent is a message; no honest one comes close to this size.
constexpr qsizetype MAX_LINE_BYTES = 32 * 1024 * 1024;

// Bold by its font, not by markup, which a label may show as written.
void make_bold(QLabel* label)
{
    auto font = label->font();
    font.setBold(true);
    label->setFont(font);
}

QString shell_quoted(std::string const& text)
{
    auto quoted = QString::fromStdString(text);
    quoted.replace("'", "'\\''");
    return "'" + quoted + "'";
}

// Runs an agent's own sign-in command in a terminal window, where it can open the browser and read what the person
// types. Returns whether a terminal was opened.
bool run_in_terminal(std::vector<std::string> const& command)
{
    QStringList words;
    for (auto const& word : command)
        words << shell_quoted(word);
    // NB: A new file with a name no one can guess, made for its owner alone, so another user cannot put one in its place.
    QTemporaryFile script(QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath("superbird-sign-in-XXXXXX.command"));
    script.setAutoRemove(false);
    if (!script.open())
        return false;
    auto path = script.fileName();
    script.write(QString("#!/bin/sh\n%1\necho\necho 'You can close this window and go back to Superbird.'\nrm -f %2\n").arg(words.join(' '), shell_quoted(path.toStdString())).toUtf8());
    script.close();
    script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
#if defined(Q_OS_MACOS)
    // NB: macOS marks files the browser writes as downloaded, and then refuses to open a script so marked; this one is
    //     the browser's own.
    ::removexattr(QFile::encodeName(path).constData(), "com.apple.quarantine", 0);
    return QProcess::startDetached("/usr/bin/open", { "-a", "Terminal", path });
#else
    return QProcess::startDetached("x-terminal-emulator", { "-e", path });
#endif
}

// The setting that lets an agent reach the browser: the same superbird-mcp that apps such as Claude Desktop use.
Json browser_connection()
{
    auto server = Json::object();
    server.set("name", Json::string("superbird"));
    server.set("command", Json::string(QCoreApplication::applicationFilePath().toStdString()));
    server.set("args", Json::array({ Json::string("--mcp") }));
    server.set("env", Json::array());
    return Json::array({ std::move(server) });
}

class InputBox final : public QPlainTextEdit {
public:
    explicit InputBox(std::function<void()> send)
        : m_send(std::move(send))
    {
    }

protected:
    void keyPressEvent(QKeyEvent* event) override
    {
        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && !(event->modifiers() & Qt::ShiftModifier)) {
            m_send();
            return;
        }
        QPlainTextEdit::keyPressEvent(event);
    }

private:
    std::function<void()> m_send;
};

}

// One agent's page: its conversation and the program it runs in, in the AI folder.
class AgentPage final
    : public QWidget
    , private AcpEvents {
public:
    explicit AgentPage(AcpAgent const& agent, QWidget* parent)
        : QWidget(parent)
        , m_agent(agent)
    {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(8, 8, 8, 8);

        auto* folder_row = new QHBoxLayout;
        m_folder_label = new QLabel;
        m_folder_label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        folder_row->addWidget(m_folder_label, 1);
        auto* open_folder = new QPushButton("Open");
        open_folder->setToolTip("Show the AI folder");
        QObject::connect(open_folder, &QPushButton::clicked, this, [this] {
            std::string problem;
            if (auto folder = AiModule::prepare_ai_folder(problem))
                QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(folder->path)));
            else
                note(QString::fromStdString(problem));
        });
        folder_row->addWidget(open_folder);
        auto* choose_folder_button = new QPushButton("Change…");
        choose_folder_button->setToolTip("Pick another AI folder, as in Settings");
        QObject::connect(choose_folder_button, &QPushButton::clicked, this, [this] { choose_folder(); });
        folder_row->addWidget(choose_folder_button);
        layout->addLayout(folder_row);

        m_status = new QLabel;
        m_status->setWordWrap(true);
        layout->addWidget(m_status);

        m_transcript = new QTextBrowser;
        m_transcript->setOpenLinks(false);
        layout->addWidget(m_transcript, 1);

        m_sign_in_box = new QWidget;
        m_sign_in_layout = new QVBoxLayout(m_sign_in_box);
        m_sign_in_layout->setContentsMargins(0, 0, 0, 0);
        m_sign_in_box->hide();
        layout->addWidget(m_sign_in_box);

        m_permission_box = new QWidget;
        auto* permission_layout = new QVBoxLayout(m_permission_box);
        permission_layout->setContentsMargins(0, 0, 0, 0);
        m_permission_title = new QLabel;
        m_permission_title->setWordWrap(true);
        m_permission_title->setTextFormat(Qt::PlainText);
        make_bold(m_permission_title);
        // NB: The whole of what the agent will do, as written, in a box that scrolls, so nothing is cut off or hidden.
        m_permission_detail = new QPlainTextEdit;
        m_permission_detail->setReadOnly(true);
        m_permission_detail->setLineWrapMode(QPlainTextEdit::WidgetWidth);
        m_permission_detail->setMaximumHeight(180);
        m_permission_buttons = new QHBoxLayout;
        permission_layout->addWidget(m_permission_title);
        permission_layout->addWidget(m_permission_detail);
        permission_layout->addLayout(m_permission_buttons);
        m_permission_box->hide();
        layout->addWidget(m_permission_box);

        auto* input_row = new QHBoxLayout;
        m_input = new InputBox([this] { send(); });
        m_input->setFixedHeight(64);
        m_input->setPlaceholderText(QString("Ask %1…").arg(agent_name()));
        input_row->addWidget(m_input, 1);
        m_send = new QPushButton("Send");
        QObject::connect(m_send, &QPushButton::clicked, this, [this] {
            auto state = m_client ? m_client->state() : AcpClient::State::NotStarted;
            if (state == AcpClient::State::Working) {
                m_client->stop();
            } else if (state == AcpClient::State::Starting || state == AcpClient::State::NeedsSignIn) {
                // Gives up on a start or a sign-in that is taking too long, such as a browser sign-in left unfinished.
                end_process();
                note(QString("Stopped starting %1.").arg(agent_name()));
                refresh();
            } else {
                send();
            }
        });
        input_row->addWidget(m_send);
        layout->addLayout(input_row);

        m_start_timer = new QTimer(this);
        m_start_timer->setSingleShot(true);
        QObject::connect(m_start_timer, &QTimer::timeout, this, [this] {
            if (!m_client || m_client->state() != AcpClient::State::Starting || m_signing_in)
                return;
            // The agent is ended, not only given up on, so it cannot go on later.
            end_process();
            note(QString("%1 did not answer. Check your internet connection and try again.").arg(agent_name()));
            refresh();
        });

        // NB: The pane sits in a window whose background is see-through, so it paints its own.
        setAutoFillBackground(true);

        refresh();
    }

    ~AgentPage() override { end_process(); }

    void focus_input() { m_input->setFocus(); }

    // The AI folder or whether agents run commands without asking changed in Settings: an agent works in one folder, and
    // in one mode, for its whole session, so a running one starts again with the next message.
    void settings_changed()
    {
        if (m_client && (m_running_folder != AiModule::ai_folder() || m_client->runs_freely() != AiModule::agents_run_freely())) {
            // NB: What waited to be sent goes back in the box, to be sent to the agent that starts next.
            auto waiting = m_queued;
            end_process();
            if (!waiting.isEmpty()) {
                if (auto typed = m_input->toPlainText().trimmed(); !typed.isEmpty())
                    waiting << typed;
                m_input->setPlainText(waiting.join("\n\n"));
            }
            note(QString("Settings changed. %1 starts again with your next message.").arg(agent_name()));
        }
        refresh();
    }

private:
    QString agent_name() const { return to_qt(m_agent.name); }

    void choose_folder()
    {
        auto chosen = QFileDialog::getExistingDirectory(this, "AI folder", QString::fromStdString(AiModule::ai_folder()));
        if (chosen.isEmpty())
            return;
        // NB: Every window's pane follows the setting, this one included, through settings_changed().
        AiModule::set_ai_folder(chosen.toStdString());
    }

    void send()
    {
        auto text = m_input->toPlainText().trimmed();
        if (text.isEmpty())
            return;
        m_input->clear();
        say("You", text);
        m_in_agent_text = false;
        if (!m_client || m_client->state() == AcpClient::State::Failed || m_client->state() == AcpClient::State::NotStarted) {
            // NB: Starting ends any earlier process and forgets what waited for it, so the message waits after it. One
            //     that cannot start gives the text back, so nothing the person wrote is lost.
            start_process();
            if (!m_client) {
                m_input->setPlainText(text);
                return;
            }
            m_queued = { text };
            return;
        }
        if (m_client->state() == AcpClient::State::Ready)
            m_client->send_prompt(text.toStdString());
        else
            m_queued << text;
    }

    void say(QString const& who, QString const& text)
    {
        m_transcript->moveCursor(QTextCursor::End);
        QTextCursor cursor = m_transcript->textCursor();
        QTextCharFormat bold;
        bold.setFontWeight(QFont::Bold);
        // A blank line between one speaker and the next.
        if (!m_transcript->document()->isEmpty())
            cursor.insertText(m_transcript->document()->toPlainText().endsWith('\n') ? "\n" : "\n\n", QTextCharFormat());
        cursor.insertText(who + "\n", bold);
        cursor.insertText(text + "\n");
        scroll_to_end();
    }

    void note(QString const& text)
    {
        QTextCursor cursor = m_transcript->textCursor();
        cursor.movePosition(QTextCursor::End);
        QTextCharFormat muted;
        muted.setForeground(palette().color(QPalette::PlaceholderText));
        if (m_in_agent_text)
            cursor.insertText("\n");
        cursor.insertText(text + "\n", muted);
        scroll_to_end();
    }

    void scroll_to_end()
    {
        m_transcript->moveCursor(QTextCursor::End);
        m_transcript->ensureCursorVisible();
    }

    void refresh()
    {
        auto folder = QString::fromStdString(m_client ? m_running_folder : AiModule::ai_folder());
        auto shown = folder;
        if (auto home = QDir::homePath(); shown.startsWith(home + "/"))
            shown = "~" + shown.mid(home.size());
        QFontMetrics metrics(m_folder_label->font());
        m_folder_label->setText(metrics.elidedText(shown, Qt::ElideMiddle, 200));
        m_folder_label->setToolTip(folder);
        auto state = m_client ? m_client->state() : AcpClient::State::NotStarted;
        QString status;
        switch (state) {
        case AcpClient::State::NotStarted:
            status = AiModule::agents_run_freely()
                ? QString("%1 starts when you send a message. It works in the AI folder and acts without asking; you see what it does here.").arg(agent_name())
                : QString("%1 starts when you send a message. It works in the AI folder, and uses your tabs and the folder's files without asking; it asks before it runs a command or changes files elsewhere.").arg(agent_name());
            break;
        case AcpClient::State::Starting:
            status = m_signing_in ? QString("Waiting for you to finish signing in to %1…").arg(agent_name()) : QString("Starting %1…").arg(agent_name());
            break;
        case AcpClient::State::NeedsSignIn:
            status = QString("%1 needs you to sign in. It keeps the sign-in itself; Superbird keeps nothing.").arg(agent_name());
            break;
        case AcpClient::State::Ready:
            status = QString("%1 is ready. It reaches your tabs through Superbird's AI connection.").arg(agent_name());
            break;
        case AcpClient::State::Working:
            status = QString("%1 is working…").arg(agent_name());
            break;
        case AcpClient::State::Failed:
            status = QString("%1 stopped. Send a message to start it again.").arg(agent_name());
            break;
        }
        m_status->setText(status);
        m_send->setText(state == AcpClient::State::Working ? "Stop" : (state == AcpClient::State::Starting || state == AcpClient::State::NeedsSignIn) ? "Cancel" : "Send");
        m_sign_in_box->setVisible(state == AcpClient::State::NeedsSignIn);
        if (state == AcpClient::State::Starting && !m_signing_in) {
            if (!m_start_timer->isActive())
                m_start_timer->start(START_TIMEOUT_MS);
        } else {
            m_start_timer->stop();
        }
        if (state != AcpClient::State::Starting)
            m_signing_in = false;
        // NB: The pane sits in a see-through window, so a change of size repaints it whole rather than over itself.
        update();
    }

    void start_process()
    {
        end_process();
        std::string problem;
        auto folder = AiModule::prepare_ai_folder(problem);
        if (!folder) {
            m_queued.clear();
            note(QString::fromStdString(problem));
            refresh();
            return;
        }
        m_running_folder = folder->path;
        // NB: In a folder of the person's own, Superbird leaves its instructions out; the agent still reads them from
        //     the browser's site guide.
        if (!folder->has_instructions)
            note("This folder is not Superbird's, so Superbird did not put its instructions for agents in it. They come from the browser's site guide instead.");
        m_client.reset(new AcpClient(*this, [this](std::string line) {
            if (m_process) {
                line += '\n';
                m_process->write(line.data(), static_cast<qint64>(line.size()));
            }
        }));
        // NB: Not a child of the page: an ended agent is left to quit, and its process is deleted when it has.
        m_client->set_runs_freely(AiModule::agents_run_freely());
        m_process = new QProcess;
        auto arguments = acp_launch_arguments(m_agent);
        // NB: A program started from the Dock has almost no PATH, so the person's own shell finds Node.js (Homebrew,
        //     nvm), and the usual Homebrew folders are added in case their shell setup lives somewhere it does not read.
        QStringList command;
        for (auto const& argument : arguments)
            command << QString::fromStdString(argument);
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("PATH", "/opt/homebrew/bin:/usr/local/bin:" + environment.value("PATH", "/usr/bin:/bin"));
        m_process->setProcessEnvironment(environment);
        m_process->setWorkingDirectory(QString::fromStdString(folder->path));
        auto shell = qEnvironmentVariable("SHELL", "/bin/sh");
        m_process->setProgram(shell);
        m_process->setArguments({ "-l", "-c", "exec " + command.join(' ') });
        // NB: The adapter starts the agent as its own child; its own process group lets every one of them be ended.
        m_process->setChildProcessModifier([] { ::setsid(); });
        QObject::connect(m_process, &QProcess::readyReadStandardOutput, this, [this] { read_output(); });
        QObject::connect(m_process, &QProcess::readyReadStandardError, this, [this] {
            m_errors += m_process->readAllStandardError();
            if (m_errors.size() > 4096)
                m_errors = m_errors.right(4096);
        });
        QObject::connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart && m_client)
                m_client->process_ended("Could not start the agent.");
        });
        QObject::connect(m_process, &QProcess::finished, this, [this](int exit_code, QProcess::ExitStatus) {
            if (!m_client)
                return;
            QString why = QString("%1 stopped.").arg(agent_name());
            if (exit_code == 127)
                why = "Node.js was not found. Install it from nodejs.org, then try again.";
            else if (!m_errors.trimmed().isEmpty())
                why += " " + QString::fromUtf8(m_errors.trimmed().right(300));
            m_client->process_ended(why.toStdString());
        });
        m_process->start();
        m_client->start(folder->path, browser_connection());
        refresh();
    }

    void end_process()
    {
        if (m_process) {
            auto* process = m_process;
            m_process = nullptr;
            process->disconnect(this);
            auto pid = static_cast<pid_t>(process->processId());
            process->closeWriteChannel();
            if (pid > 0 && process->state() != QProcess::NotRunning) {
                ::kill(-pid, SIGTERM);
                // An agent that does not quit when asked is made to; its process is deleted once it has.
                QObject::connect(process, &QProcess::finished, process, &QObject::deleteLater);
                QPointer<QProcess> watched = process;
                QTimer::singleShot(KILL_AFTER_MS, process, [watched, pid] {
                    if (watched && watched->state() != QProcess::NotRunning)
                        ::kill(-pid, SIGKILL);
                });
            } else {
                process->deleteLater();
            }
        }
        m_client.reset();
        m_buffer.clear();
        m_errors.clear();
        m_queued.clear();
        m_titles.clear();
        m_permission_box->hide();
        m_in_agent_text = false;
        m_signing_in = false;
        m_start_timer->stop();
    }

    void read_output()
    {
        m_buffer += m_process->readAllStandardOutput();
        if (m_buffer.size() > MAX_LINE_BYTES && m_buffer.indexOf('\n') < 0) {
            if (m_client)
                m_client->process_ended(QString("%1 sent more than Superbird reads at once, so it was stopped.").arg(agent_name()).toStdString());
            end_process();
            refresh();
            return;
        }
        qsizetype newline;
        while (m_client && (newline = m_buffer.indexOf('\n')) >= 0) {
            auto line = m_buffer.left(newline);
            m_buffer.remove(0, newline + 1);
            m_client->receive_line(std::string_view(line.constData(), static_cast<size_t>(line.size())));
        }
    }

    // MARK: AcpEvents

    void on_state_changed() override
    {
        // NB: An agent that failed (one that refused the mode that asks first) is ended, after this call returns, as
        //     its client is deleted with it.
        if (m_client && m_client->state() == AcpClient::State::Failed && m_process) {
            QTimer::singleShot(0, this, [this] {
                if (m_client && m_client->state() == AcpClient::State::Failed && m_process) {
                    end_process();
                    refresh();
                }
            });
        }
        refresh();
        if (m_client && m_client->state() == AcpClient::State::Ready && !m_queued.isEmpty()) {
            // Everything sent while the agent was busy goes as one message, in order.
            auto text = m_queued.join("\n\n");
            m_queued.clear();
            m_client->send_prompt(text.toStdString());
        }
    }

    void on_sign_in_needed(std::vector<AcpAuthMethod> const& methods) override
    {
        while (auto* item = m_sign_in_layout->takeAt(0)) {
            delete item->widget();
            delete item;
        }
        bool runs_in_terminal = false;
        for (auto const& method : methods) {
            auto* button = new QPushButton(QString::fromStdString(method.name));
            button->setToolTip(QString::fromStdString(method.description));
            auto id = method.id;
            auto command = method.terminal_command;
            runs_in_terminal = runs_in_terminal || !command.empty();
            // A sign-in with an API key takes the key here; it goes to the agent and Superbird keeps nothing.
            QLineEdit* key_field = nullptr;
            if (method.takes_api_key) {
                key_field = new QLineEdit;
                key_field->setEchoMode(QLineEdit::Password);
                key_field->setPlaceholderText("API key (or leave empty to use the one in your shell)");
                m_sign_in_layout->addWidget(key_field);
            }
            QPointer<QLineEdit> key = key_field;
            QObject::connect(button, &QPushButton::clicked, this, [this, id, command, key] {
                if (!m_client)
                    return;
                if (!command.empty()) {
                    // The agent's sign-in runs in a terminal; the person comes back and presses Try again.
                    if (!run_in_terminal(command))
                        note("Superbird could not open a terminal for the sign-in.");
                    else
                        note(QString("Finish signing in in the Terminal window, then press Try again."));
                    return;
                }
                m_signing_in = true;
                std::string api_key;
                if (key) {
                    api_key = key->text().trimmed().toStdString();
                    key->clear();
                }
                m_client->sign_in(id, std::move(api_key));
            });
            m_sign_in_layout->addWidget(button);
        }
        if (methods.empty() || runs_in_terminal) {
            if (methods.empty()) {
                auto* help = new QLabel(QString("Sign in to %1 in a terminal (run %2 there), then try again.").arg(agent_name(), m_agent.id == std::string_view("codex") ? "codex login" : "claude"));
                help->setWordWrap(true);
                help->setTextFormat(Qt::PlainText);
                m_sign_in_layout->addWidget(help);
            }
            auto* retry = new QPushButton("Try again");
            QObject::connect(retry, &QPushButton::clicked, this, [this] {
                if (m_client)
                    m_client->retry_after_sign_in();
            });
            m_sign_in_layout->addWidget(retry);
        }
        refresh();
    }

    void on_agent_text(std::string const& text) override
    {
        QTextCursor cursor = m_transcript->textCursor();
        cursor.movePosition(QTextCursor::End);
        if (!m_in_agent_text) {
            QTextCharFormat bold;
            bold.setFontWeight(QFont::Bold);
            cursor.insertText("\n" + agent_name() + "\n", bold);
            m_in_agent_text = true;
        }
        // NB: A tool line before it was muted, and the cursor keeps the format of the text it follows.
        cursor.insertText(QString::fromStdString(text), QTextCharFormat());
        scroll_to_end();
    }

    void on_agent_thought(std::string const&) override { }

    void on_tool(std::string const& id, std::string const& title, std::string const& status) override
    {
        auto [known, is_new] = m_titles.try_emplace(id, title.empty() ? id : title);
        if (is_new)
            note("• " + QString::fromStdString(known->second));
        else if (!title.empty())
            known->second = title;
        if (status == "failed")
            note("  failed: " + QString::fromStdString(known->second));
    }

    void on_permission_request(AcpPermissionRequest const& request) override
    {
        m_permission_title->setText(QString("%1 asks to: %2").arg(agent_name(), QString::fromStdString(request.title)));
        m_permission_detail->setPlainText(QString::fromStdString(request.detail));
        m_permission_detail->setVisible(!request.detail.empty());
        while (auto* item = m_permission_buttons->takeAt(0)) {
            // NB: Later, as the click of one of these buttons may be what showed this question.
            if (auto* widget = item->widget()) {
                widget->hide();
                widget->deleteLater();
            }
            delete item;
        }
        for (auto const& option : request.options) {
            auto* button = new QPushButton(QString::fromStdString(option.kind == "allow_once" ? "Allow" : "Deny"));
            // NB: Off for a moment, so the second click of a double click on the last question's buttons does not
            //     answer this one unread.
            button->setEnabled(false);
            QTimer::singleShot(std::max(QApplication::doubleClickInterval(), 400), button, [button] { button->setEnabled(true); });
            auto id = option.id;
            QObject::connect(button, &QPushButton::clicked, this, [this, id] {
                m_permission_box->hide();
                if (m_client)
                    m_client->answer_permission(id);
            });
            m_permission_buttons->addWidget(button);
        }
        m_permission_box->show();
    }

    void on_permission_withdrawn() override { m_permission_box->hide(); }

    void on_turn_ended(std::string const&) override { m_in_agent_text = false; }

    void on_problem(std::string const& problem) override
    {
        note(QString::fromStdString(problem));
    }

    AcpAgent const& m_agent;
    // The folder the running agent works in.
    std::string m_running_folder;
    std::unique_ptr<AcpClient> m_client;
    QProcess* m_process { nullptr };
    QByteArray m_buffer;
    QByteArray m_errors;
    QStringList m_queued;
    bool m_signing_in { false };
    QTimer* m_start_timer { nullptr };
    std::map<std::string, std::string> m_titles;
    bool m_in_agent_text { false };

    QLabel* m_folder_label { nullptr };
    QLabel* m_status { nullptr };
    QTextBrowser* m_transcript { nullptr };
    QWidget* m_sign_in_box { nullptr };
    QVBoxLayout* m_sign_in_layout { nullptr };
    QWidget* m_permission_box { nullptr };
    QLabel* m_permission_title { nullptr };
    QPlainTextEdit* m_permission_detail { nullptr };
    QHBoxLayout* m_permission_buttons { nullptr };
    InputBox* m_input { nullptr };
    QPushButton* m_send { nullptr };
};

AcpPane::AcpPane(QWidget* parent)
    : QWidget(parent)
{
    // NB: Paints its own background, as the window behind it is see-through.
    setAutoFillBackground(true);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    m_agents = new QComboBox;
    m_pages = new QStackedWidget;
    for (auto const& agent : acp_agents()) {
        m_agents->addItem(to_qt(agent.name));
        m_pages->addWidget(new AgentPage(agent, m_pages));
    }
    QObject::connect(m_agents, &QComboBox::currentIndexChanged, m_pages, &QStackedWidget::setCurrentIndex);
    auto* header = new QHBoxLayout;
    header->setContentsMargins(8, 8, 8, 0);
    header->addWidget(m_agents, 1);
    layout->addLayout(header);
    layout->addWidget(m_pages, 1);
}

AcpPane::~AcpPane() = default;

void AcpPane::settings_changed()
{
    for (int index = 0; index < m_pages->count(); ++index)
        static_cast<AgentPage*>(m_pages->widget(index))->settings_changed();
}

void AcpPane::focus_input()
{
    if (auto* page = static_cast<AgentPage*>(m_pages->currentWidget()))
        page->focus_input();
}

}
