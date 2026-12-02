/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/ChromeStyle.h>
#include <UI/Qt/Superbird/Modules/AI/AcpPane.h>
#include <UI/Qt/Superbird/Modules/AI/AcpPaneWidgets.h>
#include <UI/Qt/Superbird/Modules/AI/AiModule.h>
#include <UI/Qt/Superbird/Modules/AI/AiText.h>
#include <UI/Qt/Superbird/Modules/AI/Core/AcpClient.h>
#include <UI/Qt/Superbird/Modules/AI/OrbWidget.h>
#include <UI/Qt/Theme.h>

#include <algorithm>

#include <QApplication>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QScrollBar>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <array>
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


// A small icon drawn on a 16-point grid in the given color: the agent picker's chevron, or the three dots of a menu.
enum class PaneIcon {
    Chevron,
    More,
};

QIcon pane_icon(PaneIcon kind, QColor const& color)
{
    QIcon icon;
    for (int scale = 1; scale <= 3; ++scale) {
        QPixmap pixmap(16 * scale, 16 * scale);
        pixmap.setDevicePixelRatio(scale);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        if (kind == PaneIcon::Chevron) {
            painter.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            QPointF points[] { { 5, 6.5 }, { 8, 9.5 }, { 11, 6.5 } };
            painter.drawPolyline(points, 3);
        } else {
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            for (qreal x : { 3.5, 8.0, 12.5 })
                painter.drawEllipse(QPointF(x, 8), 1.4, 1.4);
        }
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

// A color as written in a style sheet.
QString css(QColor const& color)
{
    return Ladybird::ChromeStyle::style_sheet_color(color);
}

// The pane's style sheet, from the interface theme alone: the toolbar's color as its ground, the panel's colors for its
// text, rows, chips and cards, and the accent for what it marks.
QString pane_style_sheet(Ladybird::Theme::PanelColors const& panel)
{
    QString sheet = R"(
QLabel {
    color: {text};
    background: transparent;
}

QLabel#SuperbirdAiStatus {
    color: {muted};
    font-size: 12px;
}

QLabel#SuperbirdAiSiteHost {
    color: {text};
    font-size: 13px;
    font-weight: 600;
}

QLabel#LadybirdSiteSettingsDetail {
    color: {muted};
    font-size: 11px;
}

QFrame#SuperbirdAiDivider {
    background: {separator};
    border: 0;
}

QScrollArea#SuperbirdAiSiteScroll, QScrollArea#SuperbirdAiSiteScroll > QWidget > QWidget,
QScrollArea#SuperbirdAiEarlierScroll, QScrollArea#SuperbirdAiEarlierScroll > QWidget > QWidget {
    background: transparent;
    border: 0;
}

QPushButton#SuperbirdAiSmallButton, QPushButton#SuperbirdAiPill {
    color: {text};
    background: {control};
    border: 1px solid {edge};
    border-radius: 6px;
    padding: 3px 10px;
    font-size: 12px;
}

QPushButton#SuperbirdAiPill {
    border-radius: 11px;
}

QPushButton#SuperbirdAiSmallButton:hover, QPushButton#SuperbirdAiPill:hover {
    background: {pressed};
}

QPushButton#LadybirdPopoverLink {
    color: {text};
    background: transparent;
    border: 0;
    border-radius: 5px;
    padding: 4px 6px;
    font-size: 12px;
}

QPushButton#LadybirdPopoverLink:hover {
    text-decoration: underline;
}

QToolButton#SuperbirdAiAgentPicker {
    color: {muted};
    background: transparent;
    border: 0;
    border-radius: 6px;
    padding: 3px 2px 3px 4px;
    font-size: 12px;
    font-weight: 500;
}

QToolButton#SuperbirdAiAgentPicker:hover {
    color: {text};
    background: {control};
}

QToolButton#SuperbirdAiIconButton {
    background: transparent;
    border: 0;
    border-radius: 6px;
    padding: 3px;
}

QToolButton#SuperbirdAiIconButton:hover {
    background: {control};
}

QTextBrowser#SuperbirdAiExchange {
    background: transparent;
    border: 0;
}

QPushButton#SuperbirdAiChip {
    color: {body};
    background: {control};
    border: 0;
    border-radius: 6px;
    padding: 6px 10px;
    font-size: 12px;
}

QPushButton#SuperbirdAiChip:hover {
    background: {pressed};
}

QFrame#SuperbirdAiCard {
    background: {surface};
    border: 1px solid {edge};
    border-radius: 8px;
}

QFrame#SuperbirdAiCard QLabel {
    color: {body};
}

QFrame#SuperbirdAiCard QPushButton {
    color: {text};
    background: {control};
    border: 1px solid {edge};
    border-radius: 6px;
    padding: 4px 12px;
}

QFrame#SuperbirdAiCard QPushButton:hover {
    background: {pressed};
}

QFrame#SuperbirdAiCard QPushButton:disabled {
    color: {muted};
}

QFrame#SuperbirdAiCard QLineEdit, QFrame#SuperbirdAiCard QPlainTextEdit {
    color: {text};
    background: {page};
    border: 1px solid {edge};
    border-radius: 6px;
    padding: 4px 6px;
}

QFrame#SuperbirdAiCompose {
    background: transparent;
    border: 0;
}

QPlainTextEdit#SuperbirdAiInput {
    background: transparent;
    border: 0;
    font-size: 14px;
}

QFrame#SuperbirdAiEarlierCard {
    background: {surface};
    border: 1px solid {edge};
    border-radius: 10px;
}

QPushButton#SuperbirdAiEarlierRow {
    background: transparent;
    border: 0;
    border-radius: 6px;
    text-align: left;
}

QPushButton#SuperbirdAiEarlierRow:hover {
    background: {pressed};
}

QLabel#SuperbirdAiEarlierQuestion {
    color: {text};
    font-size: 13px;
}

QLabel#SuperbirdAiEarlierPreview {
    color: {muted};
    font-size: 12px;
}

QScrollBar:vertical {
    background: transparent;
    width: 8px;
    margin: 0;
}

QScrollBar::handle:vertical {
    background: {separator};
    border-radius: 4px;
    min-height: 24px;
}

QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
    height: 0;
}

QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
    background: transparent;
}
)";
    sheet.replace("{text}", css(panel.text));
    sheet.replace("{body}", css(panel.body));
    sheet.replace("{muted}", css(panel.muted));
    sheet.replace("{separator}", css(panel.separator));
    sheet.replace("{control}", css(panel.control));
    sheet.replace("{pressed}", css(panel.pressed));
    sheet.replace("{surface}", css(panel.surface));
    sheet.replace("{edge}", css(panel.edge));
    sheet.replace("{page}", css(panel.page));
    return sheet;
}

constexpr std::array<char const*, 3> SUGGESTIONS { {
    "Make this page easier to read at night",
    "Summarize this page",
    "What can you do here?",
} };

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
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);

        build_header_tools();

        // The orb, and in a few words what the agent is doing.
        m_stage = new OrbStage;
        layout->addSpacing(2);
        layout->addWidget(m_stage);
        m_status = new QLabel;
        m_status->setObjectName("SuperbirdAiStatus");
        m_status->setAlignment(Qt::AlignCenter);
        m_status->setTextFormat(Qt::PlainText);
        m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        m_status->setFixedHeight(18);
        layout->addWidget(m_status);

        // The latest question and its answer, or an earlier one the person picked.
        auto* back_row = new QHBoxLayout;
        back_row->setContentsMargins(16, 4, 16, 0);
        m_back_to_now = new QPushButton("Back to now");
        m_back_to_now->setObjectName("LadybirdPopoverLink");
        m_back_to_now->setCursor(Qt::PointingHandCursor);
        m_back_to_now->setAttribute(Qt::WA_LayoutUsesWidgetRect);
        // NB: These buttons hide as they are pressed; the focus stays where it was rather than going to the window's
        //     first control.
        m_back_to_now->setFocusPolicy(Qt::NoFocus);
        QObject::connect(m_back_to_now, &QPushButton::clicked, this, [this] { show_turn(-1); });
        back_row->addWidget(m_back_to_now);
        back_row->addStretch(1);
        layout->addLayout(back_row);

        auto* exchange_row = new QHBoxLayout;
        exchange_row->setContentsMargins(18, 6, 12, 4);
        m_exchange = new QTextBrowser;
        m_exchange->setObjectName("SuperbirdAiExchange");
        m_exchange->setOpenLinks(false);
        m_exchange->setFrameShape(QFrame::NoFrame);
        m_exchange->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_exchange->document()->setDocumentMargin(4);
        QObject::connect(m_exchange->verticalScrollBar(), &QAbstractSlider::actionTriggered, this, [this] { m_follow = false; });
        exchange_row->addWidget(m_exchange);
        layout->addLayout(exchange_row, 1);

        // What to ask, before the first message and after each answer.
        m_chips = new QWidget;
        auto* chips_layout = new FlowLayout(m_chips, 6);
        chips_layout->setContentsMargins(22, 4, 18, 6);
        for (auto const* suggestion : SUGGESTIONS) {
            auto* chip = new QPushButton(QString::fromUtf8(suggestion));
            chip->setObjectName("SuperbirdAiChip");
            chip->setCursor(Qt::PointingHandCursor);
            chip->setAttribute(Qt::WA_LayoutUsesWidgetRect);
            chip->setFocusPolicy(Qt::NoFocus);
            QObject::connect(chip, &QPushButton::clicked, this, [this, text = chip->text()] {
                m_input->setPlainText(text);
                send();
                m_input->setFocus();
            });
            chips_layout->addWidget(chip);
        }
        layout->addWidget(m_chips);

        auto* cards = new QVBoxLayout;
        cards->setContentsMargins(12, 0, 12, 0);
        cards->setSpacing(8);
        m_sign_in_box = new QFrame;
        m_sign_in_box->setObjectName("SuperbirdAiCard");
        m_sign_in_layout = new QVBoxLayout(m_sign_in_box);
        m_sign_in_layout->setContentsMargins(10, 10, 10, 10);
        m_sign_in_layout->setSpacing(6);
        m_sign_in_box->hide();
        cards->addWidget(m_sign_in_box);

        m_permission_box = new QFrame;
        m_permission_box->setObjectName("SuperbirdAiCard");
        auto* permission_layout = new QVBoxLayout(m_permission_box);
        permission_layout->setContentsMargins(10, 10, 10, 10);
        permission_layout->setSpacing(6);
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
        cards->addWidget(m_permission_box);
        layout->addLayout(cards);

        m_input = new InputBox([this] { send(); });
        m_input->setObjectName("SuperbirdAiInput");
        m_input->setPlaceholderText(QString("Ask %1…").arg(agent_name()));
        m_send = new SendButton;
        QObject::connect(m_send, &QAbstractButton::clicked, this, [this] {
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
        auto* compose = new ComposeBox(*m_input, *m_send);
        auto* compose_row = new QHBoxLayout;
        compose_row->setContentsMargins(12 - ComposeBox::RING, 8 - ComposeBox::RING, 12 - ComposeBox::RING, 12 - ComposeBox::RING);
        compose_row->addWidget(compose);
        layout->addLayout(compose_row);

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

        refresh();
        render();
    }

    ~AgentPage() override
    {
        end_process();
        // NB: The buttons beside the agent picker belong to the pane's header, and call this page.
        delete m_header_tools.data();
    }

    QWidget* header_tools() { return m_header_tools; }

    void focus_input() { m_input->setFocus(); }

    void start_message(QString const& text)
    {
        m_input->setPlainText(text);
        m_input->moveCursor(QTextCursor::End);
        m_input->setFocus();
    }

    // The AI folder or whether agents run commands without asking changed in Settings: an agent works in one folder, and
    // in one mode, for its whole session, so a running one starts again with the next message. A new model or effort
    // goes to the running session as it is; one handed back to the agent's own default needs a new session too, as a
    // session cannot be told "your default".
    void settings_changed()
    {
        auto config = AiModule::agent_config_values(m_agent);
        bool config_dropped = false;
        if (m_client) {
            for (auto const& running : m_client->config_values()) {
                if (std::none_of(config.begin(), config.end(), [&](auto const& value) { return value.id == running.id; }))
                    config_dropped = true;
            }
        }
        if (m_client && (config_dropped || m_running_folder != AiModule::ai_folder() || m_client->runs_freely() != AiModule::agents_run_freely())) {
            // NB: What waited to be sent goes back in the box, to be sent to the agent that starts next.
            auto waiting = m_queued;
            if (!waiting.isEmpty())
                drop_waiting_turn();
            end_process();
            if (!waiting.isEmpty()) {
                if (auto typed = m_input->toPlainText().trimmed(); !typed.isEmpty())
                    waiting << typed;
                m_input->setPlainText(waiting.join("\n\n"));
            }
            note(QString("Settings changed. %1 starts again with your next message.").arg(agent_name()));
        } else if (m_client && config != m_client->config_values()) {
            m_client->update_config_values(std::move(config));
        }
        refresh();
    }

    // Takes the interface theme's colors: the orb and its glow take the accent, lighter on a dark ground, where its dots
    // add up to a glow, and deeper on a light one.
    void restyle()
    {
        auto palette = Ladybird::Theme::chrome_palette(*this);
        auto const& chrome = Ladybird::Theme::chrome(palette);
        auto const& panel = Ladybird::Theme::panel(palette);
        auto accent = Ladybird::Theme::accent();
        auto dark = Ladybird::Theme::is_dark(palette);
        auto near = dark ? Ladybird::ChromeStyle::mix(accent, Qt::white, 0.25) : Ladybird::ChromeStyle::mix(accent, Qt::black, 0.10);
        auto far = dark ? Ladybird::ChromeStyle::mix(accent, Qt::white, 0.60) : Ladybird::ChromeStyle::mix(accent, Qt::white, 0.12);
        m_stage->orb().set_colors(near, far, dark);
        auto glow = accent;
        glow.setAlphaF(0.11f);
        m_stage->set_glow(glow);

        // NB: The message box sits on the address field's color, so it takes the chrome's text colors.
        auto input_palette = m_input->palette();
        for (auto group : { QPalette::Active, QPalette::Inactive, QPalette::Disabled }) {
            input_palette.setColor(group, QPalette::Text, chrome.text);
            input_palette.setColor(group, QPalette::PlaceholderText, chrome.muted);
            auto selection = Ladybird::Theme::address_field_text_selection(palette, group);
            input_palette.setColor(group, QPalette::Highlight, selection.background);
            input_palette.setColor(group, QPalette::HighlightedText, selection.text);
        }
        m_input->setPalette(input_palette);
        auto detail_palette = m_permission_detail->palette();
        detail_palette.setColor(QPalette::Text, panel.text);
        m_permission_detail->setPalette(detail_palette);

        m_more->setIcon(pane_icon(PaneIcon::More, panel.muted));
        render();
    }

private:
    struct Line {
        QString text;
        bool is_tool { false };
    };
    // One question and what came of it: the answer, and the tools the agent used and the notes on the way.
    struct Turn {
        QString question;
        QString answer;
        std::vector<Line> lines;
        // Not sent yet: it waits for the agent to finish the turn before it.
        bool waiting { false };
    };
    // What the agent is doing within a turn, as the orb and the status line show it.
    enum class Phase {
        None,
        Reading,
        Thinking,
        Tool,
        Answering,
    };

    QString agent_name() const { return to_qt(m_agent.name); }

    void build_header_tools()
    {
        m_header_tools = new QWidget;
        auto* tools = new QHBoxLayout(m_header_tools);
        tools->setContentsMargins(0, 0, 0, 0);
        tools->setSpacing(4);
        m_earlier = new QPushButton;
        m_earlier->setObjectName("SuperbirdAiPill");
        m_earlier->setCursor(Qt::PointingHandCursor);
        m_earlier->setAttribute(Qt::WA_LayoutUsesWidgetRect);
        m_earlier->setToolTip("Earlier in this conversation");
        m_earlier->setFocusPolicy(Qt::NoFocus);
        QObject::connect(m_earlier, &QPushButton::clicked, this, [this] { show_earlier(); });
        tools->addWidget(m_earlier);
        m_more = new QToolButton;
        m_more->setObjectName("SuperbirdAiIconButton");
        m_more->setAccessibleName("AI folder");
        m_more->setToolTip("AI folder");
        m_more->setIconSize(QSize(16, 16));
        m_more->setCursor(Qt::PointingHandCursor);
        QObject::connect(m_more, &QToolButton::clicked, this, [this] { show_folder_menu(); });
        tools->addWidget(m_more);
    }

    // The AI folder's path, and ways to open it or pick another.
    void show_folder_menu()
    {
        auto folder = QString::fromStdString(m_client ? m_running_folder : AiModule::ai_folder());
        auto shown = folder;
        if (auto home = QDir::homePath(); shown.startsWith(home + "/"))
            shown = "~" + shown.mid(home.size());
        // NB: Without a parent, so the menu is the system's own rather than one drawn with the pane's style sheet.
        QMenu menu;
        auto* path = menu.addAction(QFontMetrics(menu.font()).elidedText(shown, Qt::ElideMiddle, 320));
        path->setEnabled(false);
        menu.addSeparator();
        auto* open = menu.addAction("Open AI folder");
        auto* change = menu.addAction("Change folder…");
        QPointer<AgentPage> page = this;
        auto* chosen = menu.exec(m_more->mapToGlobal(QPoint(m_more->width() - menu.sizeHint().width(), m_more->height() + 2)));
        // NB: The page may be gone by the time the menu closes, as when AI is turned off meanwhile.
        if (!page || !chosen)
            return;
        if (chosen == open) {
            std::string problem;
            if (auto prepared = AiModule::prepare_ai_folder(problem))
                QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(prepared->path)));
            else
                note(QString::fromStdString(problem));
        } else if (chosen == change) {
            choose_folder();
        }
    }

    void choose_folder()
    {
        auto chosen = QFileDialog::getExistingDirectory(this, "AI folder", QString::fromStdString(AiModule::ai_folder()));
        if (chosen.isEmpty())
            return;
        // NB: Every window's pane follows the setting, this one included, through settings_changed().
        AiModule::set_ai_folder(chosen.toStdString());
    }

    void show_earlier()
    {
        if (m_turns.size() < 2)
            return;
        // The button opens the list and closes it again.
        if (m_earlier_list && m_earlier_list->isVisible()) {
            m_earlier_list->hide();
            return;
        }
        if (!m_earlier_list) {
            m_earlier_list = new EarlierList(*this, *m_earlier);
            m_earlier_list->on_pick = [this](int index) { show_turn(index); };
        }
        std::vector<EarlierList::Row> rows;
        for (size_t index = 0; index + 1 < m_turns.size(); ++index) {
            auto const& turn = m_turns[index];
            auto preview = turn.answer.trimmed();
            if (preview.isEmpty())
                preview = turn.lines.empty() ? QStringLiteral("No answer") : turn.lines.back().text;
            rows.push_back({ turn.question, preview });
        }
        // Over the top of the conversation, just under the button.
        m_earlier_list->show_rows(rows, QPoint(12, 4), width() - 24);
    }

    // Shows a turn: an earlier one by its index, or the latest with -1.
    void show_turn(int index)
    {
        m_view = index >= 0 && static_cast<size_t>(index) + 1 < m_turns.size() ? index : -1;
        // NB: Each turn starts at its top.
        m_follow = false;
        m_exchange->verticalScrollBar()->setValue(0);
        refresh();
        render();
    }

    void send()
    {
        auto text = m_input->toPlainText().trimmed();
        if (text.isEmpty())
            return;
        m_input->clear();
        // A new message always brings the pane back to now, and the view follows the answer as it comes in.
        m_view = -1;
        if (m_earlier_list)
            m_earlier_list->close();
        m_follow = true;
        if (!m_client || m_client->state() == AcpClient::State::Failed || m_client->state() == AcpClient::State::NotStarted) {
            // NB: Starting ends any earlier process and forgets what waited for it, so the message waits after it. One
            //     that cannot start gives the text back, so nothing the person wrote is lost.
            start_process();
            if (!m_client) {
                m_input->setPlainText(text);
                refresh();
                schedule_render();
                return;
            }
            m_turns.push_back(Turn { .question = text, .answer = {}, .lines = {}, .waiting = true });
            m_queued = { text };
            refresh();
            schedule_render();
            return;
        }
        if (m_client->state() == AcpClient::State::Ready) {
            m_turns.push_back(Turn { .question = text, .answer = {}, .lines = {}, .waiting = false });
            m_client->send_prompt(text.toStdString());
            prompt_sent();
        } else {
            // Messages sent while the agent is busy go to it as one, so they are one turn too.
            if (!m_turns.empty() && m_turns.back().waiting)
                m_turns.back().question += "\n\n" + text;
            else
                m_turns.push_back(Turn { .question = text, .answer = {}, .lines = {}, .waiting = true });
            m_queued << text;
        }
        refresh();
        schedule_render();
    }

    // Takes back the turn of messages that were never sent, as their text goes back in the box.
    void drop_waiting_turn()
    {
        if (!m_turns.empty() && m_turns.back().waiting)
            m_turns.pop_back();
        if (m_answering >= static_cast<int>(m_turns.size()))
            m_answering = -1;
    }

    // The agent has the person's words; what it says next belongs to the latest question.
    void prompt_sent()
    {
        if (!m_turns.empty())
            m_turns.back().waiting = false;
        m_answering = m_turns.empty() ? -1 : static_cast<int>(m_turns.size()) - 1;
        m_phase = Phase::Reading;
        m_tool_title.clear();
    }

    // The turn the agent's words, tools and problems go to.
    Turn* output_turn()
    {
        if (m_answering >= 0 && static_cast<size_t>(m_answering) < m_turns.size())
            return &m_turns[static_cast<size_t>(m_answering)];
        return m_turns.empty() ? nullptr : &m_turns.back();
    }

    void add_line(QString const& text, bool is_tool)
    {
        if (auto* turn = output_turn())
            turn->lines.push_back({ text, is_tool });
        else
            m_loose_notes.push_back({ text, is_tool });
        schedule_render();
    }

    void note(QString const& text) { add_line(text, false); }

    void set_phase(Phase phase)
    {
        if (m_phase == phase && phase != Phase::Tool)
            return;
        m_phase = phase;
        refresh();
    }

    void schedule_render()
    {
        if (m_render_pending)
            return;
        m_render_pending = true;
        QTimer::singleShot(0, this, [this] {
            m_render_pending = false;
            render();
        });
    }

    // Writes the shown turn into the exchange: the question, small and muted behind a rule, the tools and notes, and the
    // answer. The view stays at the end while the person reads along, and where they left it if they scrolled back.
    void render()
    {
        auto palette = Ladybird::Theme::chrome_palette(*this);
        auto const& chrome = Ladybird::Theme::chrome(palette);
        auto const& panel = Ladybird::Theme::panel(palette);
        // NB: Rich text takes opaque colors best, so the panel's translucent ones are laid over the pane's ground.
        auto opaque = [&](QColor const& color) { return Ladybird::ChromeStyle::mix(chrome.toolbar, QColor(color.red(), color.green(), color.blue()), color.alphaF()).name(); };
        auto escaped = [](QString const& text) { return text.toHtmlEscaped(); };

        std::vector<Line> const* lines = &m_loose_notes;
        Turn const* turn = nullptr;
        // NB: Now is the turn being answered, while messages that wait for it show as a note under it.
        Turn const* waiting = nullptr;
        if (m_view >= 0 && static_cast<size_t>(m_view) < m_turns.size()) {
            turn = &m_turns[static_cast<size_t>(m_view)];
        } else if (m_answering >= 0 && static_cast<size_t>(m_answering) + 1 < m_turns.size() && m_turns.back().waiting) {
            turn = &m_turns[static_cast<size_t>(m_answering)];
            waiting = &m_turns.back();
        } else if (!m_turns.empty()) {
            turn = &m_turns.back();
        }
        if (turn)
            lines = &turn->lines;

        QString html;
        if (turn && !turn->question.isEmpty()) {
            html += QString("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\"><tr><td width=\"2\" style=\"background-color:%1;\"></td>"
                            "<td style=\"padding-left:10px; color:%2; font-size:13px; white-space:pre-wrap;\">%3</td></tr></table>")
                        .arg(opaque(panel.separator), opaque(panel.muted), escaped(turn->question));
        }
        // NB: Only the last few tools of a turn, as a long run of them would push the answer out of sight.
        constexpr int SHOWN_TOOLS = 3;
        int tools = 0;
        for (auto const& line : *lines)
            tools += line.is_tool ? 1 : 0;
        int tool_index = 0;
        for (auto const& line : *lines) {
            if (line.is_tool && tool_index++ < tools - SHOWN_TOOLS)
                continue;
            html += QString("<p style=\"margin-top:6px; margin-bottom:0; color:%1; font-size:12px; white-space:pre-wrap;\">%2</p>").arg(opaque(panel.muted), escaped(line.text));
        }
        if (turn && !turn->answer.isEmpty())
            html += QString("<p style=\"margin-top:10px; margin-bottom:4px; color:%1; font-size:15px; line-height:125%; white-space:pre-wrap;\">%2</p>").arg(opaque(panel.text), escaped(turn->answer.trimmed()));

        if (waiting)
            html += QString("<p style=\"margin-top:10px; margin-bottom:0; color:%1; font-size:12px; white-space:pre-wrap;\">Sends next: %2</p>").arg(opaque(panel.muted), escaped(waiting->question));

        auto* bar = m_exchange->verticalScrollBar();
        auto at_end = m_follow || bar->value() >= bar->maximum() - 4;
        auto position = bar->value();
        m_exchange->setHtml(html);
        bar->setValue(at_end ? bar->maximum() : position);
    }

    void refresh()
    {
        auto state = m_client ? m_client->state() : AcpClient::State::NotStarted;
        QString status;
        auto orb = OrbState::Idle;
        switch (state) {
        case AcpClient::State::NotStarted:
            status = "Starts when you send a message";
            break;
        case AcpClient::State::Starting:
            status = m_signing_in ? QStringLiteral("Waiting for you to sign in…") : QStringLiteral("Starting…");
            orb = OrbState::Working;
            break;
        case AcpClient::State::NeedsSignIn:
            status = QString("Sign in to %1 to go on").arg(agent_name());
            break;
        case AcpClient::State::Ready:
            break;
        case AcpClient::State::Working:
            switch (m_phase) {
            case Phase::None:
            case Phase::Reading:
                status = "Reading the page";
                orb = OrbState::Reading;
                break;
            case Phase::Thinking:
                status = "Thinking it through";
                orb = OrbState::Reasoning;
                break;
            case Phase::Tool:
                status = m_tool_title.isEmpty() ? QStringLiteral("Working") : m_tool_title;
                orb = OrbState::Working;
                break;
            case Phase::Answering:
                status = "Answering";
                orb = OrbState::Speaking;
                break;
            }
            break;
        case AcpClient::State::Failed:
            status = QString("%1 stopped. Send a message to start it again.").arg(agent_name());
            break;
        }
        m_status->setText(m_status->fontMetrics().elidedText(status, Qt::ElideRight, std::max(width() - 32, 80)));
        m_status->setToolTip(status != m_status->text() ? status : QString {});
        // NB: What the agent may do without asking, for the person who wonders.
        m_stage->setToolTip(AiModule::agents_run_freely()
                ? QString("%1 works in the AI folder and acts without asking; you see what it does here.").arg(agent_name())
                : QString("%1 works in the AI folder, and uses your tabs and the folder's files without asking; it asks before it runs a command or changes files elsewhere.").arg(agent_name()));
        m_stage->orb().set_state(orb);

        m_send->set_mode(state == AcpClient::State::Working ? SendButton::Mode::Stop : (state == AcpClient::State::Starting || state == AcpClient::State::NeedsSignIn) ? SendButton::Mode::Cancel : SendButton::Mode::Send);
        m_sign_in_box->setVisible(state == AcpClient::State::NeedsSignIn);
        auto idle = state == AcpClient::State::NotStarted || state == AcpClient::State::Ready || state == AcpClient::State::Failed;
        m_chips->setVisible(idle && m_view < 0 && m_queued.isEmpty());

        auto earlier = static_cast<int>(m_turns.size()) - 1;
        m_earlier->setText(QString("%1 earlier").arg(earlier));
        m_earlier->setVisible(earlier > 0);
        m_back_to_now->setVisible(m_view >= 0);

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

    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        // NB: The status line is cut to the pane's width.
        refresh();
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
        m_client->set_config_values(AiModule::agent_config_values(m_agent));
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
        // NB: What waited is no longer going to the agent; its question stays, with the note that says why.
        if (!m_turns.empty())
            m_turns.back().waiting = false;
        m_answering = -1;
        m_phase = Phase::None;
        m_tool_title.clear();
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
        if (m_client && m_client->state() == AcpClient::State::Ready && !m_queued.isEmpty()) {
            // Everything sent while the agent was busy goes as one message, in order.
            // NB: Once this call returns, as the client reports the end of the turn just after it reports Ready; the
            //     message that waited must not be taken for the turn that ended.
            QTimer::singleShot(0, this, [this] {
                if (!m_client || m_client->state() != AcpClient::State::Ready || m_queued.isEmpty())
                    return;
                auto text = m_queued.join("\n\n");
                m_queued.clear();
                m_client->send_prompt(text.toStdString());
                prompt_sent();
                refresh();
                schedule_render();
            });
        }
        refresh();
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
        auto* turn = output_turn();
        if (!turn) {
            m_turns.push_back({});
            turn = &m_turns.back();
        }
        turn->answer += QString::fromStdString(text);
        set_phase(Phase::Answering);
        schedule_render();
    }

    void on_agent_thought(std::string const&) override
    {
        set_phase(Phase::Thinking);
    }

    void on_tool(std::string const& id, std::string const& title, std::string const& status) override
    {
        auto [known, is_new] = m_titles.try_emplace(id, title.empty() ? id : title);
        if (is_new)
            add_line("• " + QString::fromStdString(known->second), true);
        else if (!title.empty())
            known->second = title;
        if (status == "failed")
            add_line("  failed: " + QString::fromStdString(known->second), true);
        if (status == "completed" || status == "failed") {
            set_phase(Phase::Thinking);
        } else {
            m_tool_title = QString::fromStdString(known->second);
            set_phase(Phase::Tool);
        }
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

    void on_turn_ended(std::string const&) override
    {
        m_answering = -1;
        m_phase = Phase::None;
        m_tool_title.clear();
        refresh();
        schedule_render();
    }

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

    // Every turn of the conversation, oldest first, and the notes from before the first.
    std::vector<Turn> m_turns;
    std::vector<Line> m_loose_notes;
    // The turn the agent is answering, or -1.
    int m_answering { -1 };
    // The earlier turn the person is looking at, or -1 for the latest.
    int m_view { -1 };
    Phase m_phase { Phase::None };
    QString m_tool_title;
    bool m_render_pending { false };
    // Whether the exchange keeps to the end of the answer, until the person scrolls it.
    bool m_follow { false };

    QPointer<QWidget> m_header_tools;
    QPushButton* m_earlier { nullptr };
    QToolButton* m_more { nullptr };
    QPointer<EarlierList> m_earlier_list;
    OrbStage* m_stage { nullptr };
    QLabel* m_status { nullptr };
    QPushButton* m_back_to_now { nullptr };
    QTextBrowser* m_exchange { nullptr };
    QWidget* m_chips { nullptr };
    QFrame* m_sign_in_box { nullptr };
    QVBoxLayout* m_sign_in_layout { nullptr };
    QFrame* m_permission_box { nullptr };
    QLabel* m_permission_title { nullptr };
    QPlainTextEdit* m_permission_detail { nullptr };
    QHBoxLayout* m_permission_buttons { nullptr };
    InputBox* m_input { nullptr };
    SendButton* m_send { nullptr };
};

AcpPane::AcpPane(QWidget* parent)
    : QWidget(parent)
{
    setObjectName("SuperbirdAiPane");
    m_layout = new QVBoxLayout(this);
    // NB: The left edge is the line between the page and the pane, which the pane paints.
    m_layout->setContentsMargins(1, 0, 0, 0);
    m_layout->setSpacing(0);

    auto* header = new QHBoxLayout;
    header->setContentsMargins(12, 8, 12, 0);
    header->setSpacing(4);
    m_agent_picker = new QToolButton;
    m_agent_picker->setObjectName("SuperbirdAiAgentPicker");
    m_agent_picker->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    // NB: Right to left, so the chevron follows the name.
    m_agent_picker->setLayoutDirection(Qt::RightToLeft);
    m_agent_picker->setIconSize(QSize(12, 12));
    m_agent_picker->setCursor(Qt::PointingHandCursor);
    m_agent_picker->setToolTip("Pick the agent");
    QObject::connect(m_agent_picker, &QToolButton::clicked, this, [this] { show_agent_menu(); });
    header->addWidget(m_agent_picker);
    header->addStretch(1);
    m_header_tools = new QStackedWidget;
    m_header_tools->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    header->addWidget(m_header_tools);
    m_layout->addLayout(header);

    m_pages = new QStackedWidget;
    for (auto const& agent : acp_agents()) {
        auto* page = new AgentPage(agent, m_pages);
        m_pages->addWidget(page);
        m_header_tools->addWidget(page->header_tools());
    }
    m_layout->addWidget(m_pages, 1);
    select_agent(0);
    restyle();
}

AcpPane::~AcpPane() = default;

void AcpPane::select_agent(int index)
{
    auto const& agents = acp_agents();
    if (index < 0 || static_cast<size_t>(index) >= agents.size())
        return;
    m_pages->setCurrentIndex(index);
    m_header_tools->setCurrentIndex(index);
    m_agent_picker->setText(to_qt(agents[static_cast<size_t>(index)].name));
    m_agent_picker->setAccessibleName(QString("Agent: %1").arg(m_agent_picker->text()));
}

void AcpPane::show_agent_menu()
{
    // NB: Without a parent, so the menu is the system's own rather than one drawn with the pane's style sheet.
    QMenu menu;
    auto const& agents = acp_agents();
    for (size_t index = 0; index < agents.size(); ++index) {
        auto* action = menu.addAction(to_qt(agents[index].name));
        action->setCheckable(true);
        action->setChecked(static_cast<int>(index) == m_pages->currentIndex());
        action->setData(static_cast<int>(index));
    }
    QPointer<AcpPane> pane = this;
    auto* chosen = menu.exec(m_agent_picker->mapToGlobal(QPoint(0, m_agent_picker->height() + 2)));
    if (pane && chosen)
        select_agent(chosen->data().toInt());
}

void AcpPane::set_site_section(QWidget* section)
{
    if (m_site_section)
        delete m_site_section.data();
    m_site_section = section;
    if (!section)
        return;
    m_layout->insertWidget(0, section);
    fit_site_section();
}

void AcpPane::fit_site_section()
{
    if (m_site_section)
        m_site_section->setMaximumHeight(std::max(height() / 3, 80));
}

void AcpPane::start_message(QString const& text)
{
    if (auto* page = static_cast<AgentPage*>(m_pages->currentWidget()))
        page->start_message(text);
}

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

void AcpPane::restyle()
{
    m_restyle_pending = false;
    auto const& panel = Ladybird::Theme::panel(Ladybird::Theme::chrome_palette(*this));
    // NB: Set only when it changes, as setting a style sheet sends the events that ask for a restyle.
    if (auto sheet = pane_style_sheet(panel); sheet != styleSheet())
        setStyleSheet(sheet);
    m_agent_picker->setIcon(pane_icon(PaneIcon::Chevron, panel.muted));
    for (int index = 0; index < m_pages->count(); ++index)
        static_cast<AgentPage*>(m_pages->widget(index))->restyle();
    update();
}

bool AcpPane::event(QEvent* event)
{
    // NB: Light or dark, the color theme and the contrast reach the pane as a new palette, or as it is put in a window.
    //     The restyle waits for the change to settle, and comes once however many arrive.
    if ((event->type() == QEvent::PaletteChange || event->type() == QEvent::ParentChange) && !m_restyle_pending) {
        m_restyle_pending = true;
        QTimer::singleShot(0, this, [this] {
            if (m_restyle_pending)
                restyle();
        });
    }
    return QWidget::event(event);
}

void AcpPane::paintEvent(QPaintEvent*)
{
    // NB: The pane sits in a window whose background is see-through, so it paints its own: the toolbar's color, and the
    //     line between the page and the chrome at its left.
    QPainter painter(this);
    auto const& chrome = Ladybird::Theme::chrome(*this);
    painter.fillRect(rect(), chrome.toolbar);
    painter.fillRect(QRect(0, 0, 1, height()), chrome.divider);
}

void AcpPane::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    fit_site_section();
}

}
