/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/ChromeStyle.h>
#include <UI/Qt/Superbird/Modules/AI/AcpPane.h>
#include <UI/Qt/Superbird/Modules/AI/AcpPaneWidgets.h>
#include <UI/Qt/Superbird/Modules/AI/AiModule.h>
#include <UI/Qt/Superbird/Modules/AI/AiService.h>
#include <UI/Qt/Superbird/Modules/AI/AiText.h>
#include <UI/Qt/Superbird/Modules/AI/Core/AcpClient.h>
#include <UI/Qt/Superbird/Modules/AI/Core/AgentIsolation.h>
#include <UI/Qt/Superbird/Modules/AI/Core/AiFolder.h>
#include <UI/Qt/Superbird/Modules/AI/Core/ChatMarkdown.h>
#include <UI/Qt/Superbird/Modules/AI/Core/SiteChats.h>
#include <UI/Qt/Superbird/Modules/AI/Core/SiteSuggestions.h>
#include <UI/Qt/Superbird/Modules/AI/OrbWidget.h>
#include <UI/Qt/Theme.h>

#include <algorithm>

#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScrollBar>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocumentFragment>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <array>
#include <csignal>
#if defined(Q_OS_MACOS)
#    include <sys/xattr.h>
#endif
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <unistd.h>

namespace Superbird {

using namespace Ai;

namespace {

// How the parts of an answer look, in Qt's rich text. Its text color and size come from the answer around them.
QString answer_style_sheet(QString const& code_background, QString const& link)
{
    auto mono = QFontDatabase::systemFont(QFontDatabase::FixedFont).family();
    return QString(R"(
p { margin-top: 0; margin-bottom: 8px; line-height: 125%; }
li { margin-bottom: 2px; line-height: 125%; }
ul, ol { margin-top: 0; margin-bottom: 8px; }
li ul, li ol { margin-bottom: 0; }
h1 { font-size: 18px; font-weight: 600; margin-top: 10px; margin-bottom: 6px; }
h2 { font-size: 16px; font-weight: 600; margin-top: 10px; margin-bottom: 6px; }
h3, h4, h5, h6 { font-size: 15px; font-weight: 600; margin-top: 8px; margin-bottom: 4px; }
code { font-family: '%1'; font-size: 13px; background-color: %2; }
pre { font-family: '%1'; font-size: 13px; margin-top: 0; margin-bottom: 0; white-space: pre-wrap; }
table { margin-top: 2px; margin-bottom: 8px; }
td, th { vertical-align: middle; }
th { font-weight: 600; }
blockquote { margin-left: 12px; margin-right: 0; font-style: italic; }
a { color: %3; text-decoration: none; }
)")
        .arg(mono, code_background, link);
}

// A one-line label that ends in an ellipsis, with the whole text in its tooltip, when it is wider than its room.
class ElidedLabel final : public QLabel {
public:
    ElidedLabel()
    {
        setTextFormat(Qt::PlainText);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }

    void set_full_text(QString const& text)
    {
        m_full_text = text;
        update_elided();
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QLabel::resizeEvent(event);
        update_elided();
    }

private:
    void update_elided()
    {
        auto elided = fontMetrics().elidedText(m_full_text, Qt::ElideMiddle, std::max(0, width() - std::max(0, indent())));
        setText(elided);
        setToolTip(elided == m_full_text ? QString {} : m_full_text);
    }

    QString m_full_text;
};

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

// A small icon drawn on a 16-point grid in the given color: a chevron, the three dots of a menu, the arrow of "Follow
// me", or the plus of "New".
enum class PaneIcon {
    Chevron,
    More,
    Follow,
    Plus,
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
        } else if (kind == PaneIcon::Follow) {
            // A navigation arrow, pointing up and right, the way a map shows where you are going.
            painter.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            QPointF points[] { { 2.5, 7.5 }, { 13.5, 2.5 }, { 8.5, 13.5 }, { 7.3, 8.7 } };
            painter.drawPolygon(points, 4);
        } else if (kind == PaneIcon::Plus) {
            painter.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(QPointF(8, 3.5), QPointF(8, 12.5));
            painter.drawLine(QPointF(3.5, 8), QPointF(12.5, 8));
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
QString pane_style_sheet(Ladybird::Theme::PanelColors const& panel, QColor const& accent)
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

QLabel#SuperbirdAiOptionsTitle {
    color: {muted};
    font-size: 11px;
}

QLabel#SuperbirdAiSiteTitle {
    color: {muted};
    font-size: 12px;
    font-weight: 600;
}

QLabel#SuperbirdAiSiteEditorTitle {
    color: {text};
    font-size: 13px;
    font-weight: 600;
}

QPlainTextEdit#SuperbirdAiSiteEditor {
    color: {text};
    background: {page};
    border: 1px solid {edge};
    border-radius: 6px;
    padding: 4px;
    font-size: 12px;
}

QPlainTextEdit#SuperbirdAiSiteEditor:focus {
    border-color: {accent};
}

QLabel#SuperbirdAiSiteName {
    color: {text};
    font-size: 13px;
    font-weight: 600;
}

QLabel#SuperbirdAiFollowing {
    color: {accent};
    font-size: 11px;
}

QToolButton#SuperbirdAiHeaderButton {
    color: {muted};
    background: transparent;
    border: 0;
    border-radius: 6px;
    padding: 3px 7px 3px 5px;
    font-size: 12px;
}

QToolButton#SuperbirdAiHeaderButton:hover {
    color: {text};
}

QToolButton#SuperbirdAiHeaderButton:checked {
    color: {accent};
    background: {accent_soft};
}

QPushButton#SuperbirdAiNotes {
    color: {muted};
    background: transparent;
    border: 0;
    padding: 2px 4px;
    font-size: 11px;
    text-align: left;
}

QPushButton#SuperbirdAiNotes:hover {
    color: {text};
}

QFrame#SuperbirdAiToast {
    background: {surface};
    border: 1px solid {edge};
    border-radius: 10px;
}

QFrame#SuperbirdAiToast QLabel {
    color: {text};
    font-size: 12px;
}

QFrame#SuperbirdAiToast QPushButton {
    color: {text};
    background: {control};
    border: 1px solid {edge};
    border-radius: 6px;
    padding: 3px 10px;
    font-size: 12px;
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

QToolButton#SuperbirdAiIconButton:checked {
    background: {accent_soft};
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
    auto soft = accent;
    soft.setAlphaF(0.14f);
    sheet.replace("{accent_soft}", css(soft));
    sheet.replace("{accent}", css(accent));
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

}

// One agent's page: the program it runs in, in the AI folder, and its conversations, one per site.
class AgentPage final
    : public QWidget
    , private AcpEvents {
public:
    AgentPage(AcpAgent const& agent, AcpPane& pane, QWidget* parent)
        : QWidget(parent)
        , m_agent(agent)
        , m_pane(pane)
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
        // NB: Lists in answers indent a little, as the pane is narrow.
        m_exchange->document()->setIndentWidth(16);
        QObject::connect(m_exchange, &QTextBrowser::anchorClicked, this, [this](QUrl const& url) {
            // NB: Only links to the web open, in a tab; mail links go to the mail app, and links to a heading scroll to it.
            if (url.scheme().isEmpty() && url.path().isEmpty() && url.hasFragment()) {
                m_exchange->scrollToAnchor(url.fragment());
                m_follow_answer = false;
            } else if (url.scheme() == "http" || url.scheme() == "https") {
                if (m_pane.window_hooks().open_url)
                    m_pane.window_hooks().open_url(url);
            } else if (url.scheme() == "mailto") {
                QDesktopServices::openUrl(url);
            }
        });
        QObject::connect(m_exchange->verticalScrollBar(), &QAbstractSlider::actionTriggered, this, [this] { m_follow_answer = false; });
        exchange_row->addWidget(m_exchange);
        layout->addLayout(exchange_row, 1);

        // What to ask, before the first message and after each answer: the current page's site's own, or the general
        // ones (SiteSuggestions), which the pane sets as the person moves between pages.
        m_chips = new QWidget;
        m_chips_layout = new FlowLayout(m_chips, 6);
        m_chips_layout->setContentsMargins(22, 4, 18, 6);
        set_suggestions(browser_page_suggestions());
        layout->addWidget(m_chips);

        // Versions of a theme the agent offered, to compare on the page and keep one. They belong to the conversation
        // that asked for them, and show only while it is on screen.
        m_options = new ThemeOptionCards;
        m_options->on_preview = [this](std::optional<int> index) {
            if (m_offer)
                AiService::the().preview_theme_option(m_offer, index ? std::optional<size_t>(static_cast<size_t>(*index)) : std::nullopt);
        };
        m_options->on_pick = [this](int index) {
            auto offer = std::exchange(m_offer, 0);
            auto key = std::exchange(m_offer_key, {});
            refresh();
            QPointer<AgentPage> page = this;
            AiService::the().pick_theme_option(offer, static_cast<size_t>(index), [page, key](std::optional<std::string> message) {
                // NB: The agent hears which one was kept, as the person's next message.
                if (page && message)
                    page->tell_agent(key, QString::fromStdString(*message));
            });
        };
        m_options->on_dismiss = [this] {
            AiService::the().drop_theme_offer(std::exchange(m_offer, 0));
            // NB: The agent hears it too, so it can ask what to change rather than wait for a pick.
            tell_agent(std::exchange(m_offer_key, {}), "None of those options. Nothing was saved.");
        };
        layout->addWidget(m_options);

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

        // What the agent keeps in its notes on the site, a click from the file.
        auto* notes_row = new QHBoxLayout;
        notes_row->setContentsMargins(14, 2, 14, 0);
        m_notes = new QPushButton;
        m_notes->setObjectName("SuperbirdAiNotes");
        m_notes->setCursor(Qt::PointingHandCursor);
        m_notes->setFocusPolicy(Qt::NoFocus);
        m_notes->setAttribute(Qt::WA_LayoutUsesWidgetRect);
        QObject::connect(m_notes, &QPushButton::clicked, this, [this] {
            auto path = notes_file(shown_key());
            if (!path.isEmpty() && QFileInfo::exists(path))
                QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        });
        notes_row->addWidget(m_notes);
        notes_row->addStretch(1);
        layout->addLayout(notes_row);

        m_input = new InputBox([this] { send(); });
        m_input->setObjectName("SuperbirdAiInput");
        m_send = new SendButton;
        QObject::connect(m_send, &QAbstractButton::clicked, this, [this] {
            auto key = shown_key();
            auto state = m_client ? m_client->state() : AcpClient::State::NotStarted;
            auto session = m_client ? m_client->session_state(key) : AcpClient::SessionState::Closed;
            if (session == AcpClient::SessionState::Working) {
                m_client->stop(key);
            } else if (state == AcpClient::State::Starting || state == AcpClient::State::NeedsSignIn) {
                // Gives up on a start or a sign-in that is taking too long, such as a browser sign-in left unfinished.
                end_process();
                note(QString("Stopped starting %1.").arg(agent_name()));
                refresh();
            } else if (session == AcpClient::SessionState::Opening) {
                // Gives up on this site's conversation only; the agent goes on with the others.
                auto& conversation = this->conversation(key);
                give_back_waiting(conversation);
                // NB: The hold stays: the agent may still be loading the conversation, which another window must not
                //     load too. It ends with New, with the agent, or as the conversation opens again here.
                m_client->close_session(key);
                conversation.loading = false;
                restore_before_load(conversation);
                refresh();
                render();
            } else {
                send();
            }
        });
        auto* compose = new ComposeBox(*m_input, *m_send);
        auto* compose_row = new QHBoxLayout;
        compose_row->setContentsMargins(12 - ComposeBox::RING, 4 - ComposeBox::RING, 12 - ComposeBox::RING, 12 - ComposeBox::RING);
        compose_row->addWidget(compose);
        layout->addLayout(compose_row);

        build_toast();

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

        // NB: Conversations left alone a while are let go, to spare the agent's memory; the agent keeps them, and they
        //     load again when the person comes back to their site.
        m_idle_timer = new QTimer(this);
        m_idle_timer->setInterval(IDLE_CHECK_MS);
        QObject::connect(m_idle_timer, &QTimer::timeout, this, [this] { let_go_of_idle_conversations(); });
        m_idle_timer->start();

        m_toast_timer = new QTimer(this);
        m_toast_timer->setSingleShot(true);
        QObject::connect(m_toast_timer, &QTimer::timeout, this, [this] { m_toast->hide(); });

        m_returning_timer = new QTimer(this);
        m_returning_timer->setSingleShot(true);
        QObject::connect(m_returning_timer, &QTimer::timeout, this, [this] {
            m_returning_site.clear();
            m_pane.marked_site_changed();
        });

        m_shown = shown_key();
        site_changed();
    }

    ~AgentPage() override
    {
        end_process();
        // NB: The buttons beside the site's name belong to the pane's header, and call this page.
        delete m_header_tools.data();
    }

    QWidget* header_tools() { return m_header_tools; }

    // Whether this agent is the one the pane shows; only it starts to pick up a site's earlier conversation.
    void set_active(bool active)
    {
        if (m_active == active)
            return;
        m_active = active;
        if (active)
            site_changed();
    }

    void focus_input() { m_input->setFocus(); }

    void start_message(QString const& text)
    {
        m_input->setPlainText(text);
        m_input->moveCursor(QTextCursor::End);
        m_input->setFocus();
    }

    // The site whose tabs are marked: the home of the conversation that follows the person, or of the one that just
    // went back there.
    std::string marked_site() const
    {
        if (!m_follow_site.empty())
            return m_follow_site == m_pane.site() ? std::string {} : m_follow_site;
        return m_returning_site;
    }

    // The chips for the page the person is on. The same chips stay put, so a page that keeps its site does not flicker.
    void set_suggestions(Suggestions const& suggestions)
    {
        if (m_suggestions == &suggestions)
            return;
        m_suggestions = &suggestions;
        while (auto* item = m_chips_layout->takeAt(0)) {
            if (auto* widget = item->widget()) {
                widget->hide();
                widget->deleteLater();
            }
            delete item;
        }
        for (auto suggestion : suggestions) {
            auto* chip = new QPushButton(QString::fromUtf8(suggestion.data(), static_cast<qsizetype>(suggestion.size())));
            chip->setObjectName("SuperbirdAiChip");
            chip->setCursor(Qt::PointingHandCursor);
            chip->setAttribute(Qt::WA_LayoutUsesWidgetRect);
            chip->setFocusPolicy(Qt::NoFocus);
            QObject::connect(chip, &QPushButton::clicked, this, [this, text = chip->text()] {
                m_input->setPlainText(text);
                send();
                m_input->setFocus();
            });
            m_chips_layout->addWidget(chip);
        }
    }

    // A tab's icon changed, which the header shows for its site: a page's icon arrives after the page, and a tab that goes
    // to another site still has the last site's icon until then.
    void site_icon_changed() { update_header(); }

    // The person went to another tab or another site: the pane shows that site's conversation, unless one follows them.
    void site_changed()
    {
        switch_shown();
        auto key = shown_key();
        auto& conversation = this->conversation(key);
        // NB: A site with an earlier conversation picks up where it left off, which takes the agent; one without waits
        //     for the person's first message.
        // NB: Only on screen: a hidden pane that follows the tabs does not start the agent; it picks up when shown.
        if (m_active && m_pane.isVisible() && conversation.turns.empty() && !conversation.loading && !held_elsewhere(key) && earlier_chat(key))
            open_conversation(key);
        update_header();
        update_notes();
        refresh();
        render();
    }

    // The AI folder, whether agents run commands without asking, or whether tool lines show changed in Settings: an agent works in one folder, and
    // in one mode, for its whole run, so a running one starts again with the next message, and picks the conversations
    // up again then. A new model or effort goes to the running conversations as they are; one handed back to the agent's
    // own default needs a new run too, as a conversation cannot be told "your default".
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
        if (m_chats_folder != AiModule::ai_folder()) {
            m_chats.reset();
            for (auto& [key, conversation] : m_conversations)
                conversation.saved_id.clear();
        }
        if (m_client && (config_dropped || m_running_folder != AiModule::ai_folder() || m_client->runs_freely() != AiModule::agents_run_freely())) {
            // NB: What waited to be sent goes back in the box, to be sent to the agent that starts next.
            auto& shown = this->shown();
            auto waiting = shown.queued;
            if (!waiting.isEmpty())
                drop_waiting_turn(shown);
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
        update_notes();
        refresh();
        // NB: Tool lines show or hide as the setting changes, in what is on screen now too.
        if (auto shows_tools = AiModule::shows_tool_calls(); shows_tools != m_shows_tools) {
            m_shows_tools = shows_tools;
            schedule_render();
        }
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
        m_new->setIcon(pane_icon(PaneIcon::Plus, panel.muted));
        m_follow_icon_off = pane_icon(PaneIcon::Follow, panel.muted);
        m_follow_icon_on = pane_icon(PaneIcon::Follow, accent);
        update_header();
        render();
    }

private:
    // A conversation not on screen and quiet this long is let go; it loads again when its site comes back.
    static constexpr int IDLE_CHECK_MS = 5 * 60'000;
    static constexpr qint64 LET_GO_AFTER_MS = 15 * 60'000;
    static constexpr int TOAST_MS = 6000;
    static constexpr int RETURN_MARK_MS = 1600;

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
        // The site the person was on, when not the conversation's own: the conversation followed them there.
        QString site;
        // What the agent told again of the person's words, Superbird's blocks and all, while the conversation loads.
        QString told;
    };
    // What the agent is doing within a turn, as the orb and the status line show it.
    enum class Phase {
        None,
        Reading,
        Thinking,
        Tool,
        Answering,
    };
    // One site's conversation, as the pane shows it.
    struct Conversation {
        std::vector<Turn> turns;
        // Notes from before the first turn.
        std::vector<Line> loose_notes;
        // The turn the agent is answering, or -1.
        int answering { -1 };
        // The earlier turn the person is looking at, or -1 for the latest.
        int view { -1 };
        Phase phase { Phase::None };
        QString tool_title;
        std::map<std::string, std::string> titles;
        // Messages written while the agent was busy or starting, sent as one when it can take them.
        QStringList queued;
        // What the person had written in the box when they left the site.
        QString draft;
        // The agent's question waiting for the person, while this conversation is not on screen too.
        std::optional<AcpPermissionRequest> asking;
        // Whether the agent is telling the earlier conversation again; the turns shown before go back if it cannot.
        bool loading { false };
        std::vector<Turn> before_load;
        // Whether this window holds the site's kept conversation, the one site-chats.json names; a site open in
        // another window too has a conversation here that is not kept.
        bool kept { false };
        // The id of the conversation this window saved for the site, which New forgets while it is still the saved
        // one, even once the conversation was let go for being quiet.
        std::string saved_id;
        // A conversation that began while another window held the site stays one of its own until it is started over,
        // so it never turns into the kept one with its own turns in it.
        bool apart { false };
        // When the person or the agent last did something in it.
        qint64 last_active { 0 };
    };

    QString agent_name() const { return to_qt(m_agent.name); }

    static qint64 now_ms() { return QDateTime::currentMSecsSinceEpoch(); }
    static int64_t now_seconds() { return QDateTime::currentSecsSinceEpoch(); }

    // The conversation on screen: the one that follows the person, or the current site's.
    std::string shown_key() const { return m_follow_site.empty() ? m_pane.site() : m_follow_site; }
    Conversation& conversation(std::string const& key) { return m_conversations[key]; }
    Conversation& shown() { return conversation(shown_key()); }

    // NB: Each site keeps what the person had started to write, and its own place in its turns.
    void switch_shown()
    {
        auto key = shown_key();
        if (key == m_shown)
            return;
        conversation(m_shown).draft = m_input->toPlainText();
        m_shown = key;
        auto& conversation = this->conversation(key);
        m_input->setPlainText(conversation.draft);
        m_input->moveCursor(QTextCursor::End);
        if (m_earlier_list)
            m_earlier_list->hide();
        m_follow_answer = false;
        m_exchange->verticalScrollBar()->setValue(0);
        if (conversation.asking)
            show_permission(*conversation.asking);
        else
            m_permission_box->hide();
    }

    SiteChats& chats()
    {
        auto folder = AiModule::ai_folder();
        if (!m_chats || m_chats_folder != folder) {
            // NB: What this window saved belongs to the folder it saved it in.
            if (m_chats) {
                for (auto& [key, conversation] : m_conversations)
                    conversation.saved_id.clear();
            }
            m_chats_folder = folder;
            m_chats = shared_site_chats((std::filesystem::path(folder) / ".superbird" / "site-chats.json").string());
        }
        return *m_chats;
    }

    // NB: One store for each file, which every agent and every window shares: each writes the whole file, so separate
    //     stores would write over each other's conversations.
    static std::shared_ptr<SiteChats> shared_site_chats(std::string const& path)
    {
        static std::map<std::string, std::weak_ptr<SiteChats>> stores;
        if (auto store = stores[path].lock())
            return store;
        auto store = std::make_shared<SiteChats>(path);
        stores[path] = store;
        return store;
    }

    // NB: Each window runs an agent of its own, and a site's kept conversation can be open in only one of them: the
    //     first to open it holds it until it lets it go. Another window gets a conversation of its own, not kept.
    static std::map<std::string, AgentPage const*>& site_holders()
    {
        static std::map<std::string, AgentPage const*> holders;
        return holders;
    }

    std::string holder_key(std::string const& key) const
    {
        return AiModule::ai_folder() + '\n' + std::string(m_agent.id) + '\n' + key;
    }

    bool held_elsewhere(std::string const& key) const
    {
        auto it = site_holders().find(holder_key(key));
        return it != site_holders().end() && it->second != this;
    }

    bool hold_site(std::string const& key)
    {
        if (held_elsewhere(key))
            return false;
        site_holders()[holder_key(key)] = this;
        return true;
    }

    void let_go_of_site(std::string const& key)
    {
        auto& conversation = this->conversation(key);
        if (!conversation.kept)
            return;
        conversation.kept = false;
        auto it = site_holders().find(holder_key(key));
        if (it != site_holders().end() && it->second == this)
            site_holders().erase(it);
    }

    void let_go_of_all_sites()
    {
        for (auto& [key, conversation] : m_conversations)
            conversation.kept = false;
        std::erase_if(site_holders(), [this](auto const& entry) { return entry.second == this; });
    }

    std::optional<SiteChat> earlier_chat(std::string const& key)
    {
        return chats().find(m_agent.id, key, now_seconds());
    }

    // NB: Only a file of its own inside the AI folder: a link that leads elsewhere is neither shown nor opened.
    QString notes_file(std::string const& key) const
    {
        auto relative = site_notes_path(key);
        if (relative.empty())
            return {};
        auto folder = QString::fromStdString(m_client ? m_running_folder : AiModule::ai_folder());
        auto path = QDir(folder).filePath(QString::fromStdString(relative));
        QFileInfo info(path);
        if (info.isSymLink())
            return {};
        if (!info.exists())
            return path;
        auto root = QFileInfo(folder).canonicalFilePath();
        if (info.isSymLink() || !info.isFile() || root.isEmpty() || !info.canonicalFilePath().startsWith(root + "/"))
            return {};
        return path;
    }

    // "Remembers 3 things about Outlook", from the lines of the site's notes file.
    void update_notes()
    {
        auto key = shown_key();
        auto path = notes_file(key);
        QFile file(path);
        int count = 0;
        QString preview;
        if (!path.isEmpty() && file.open(QIODevice::ReadOnly | QIODevice::Text) && file.size() < 256 * 1024) {
            for (auto const& line : QString::fromUtf8(file.readAll()).split('\n')) {
                auto text = line.trimmed();
                if (text.isEmpty() || text.startsWith('#'))
                    continue;
                ++count;
                if (count <= 8)
                    preview += text + "\n";
            }
        }
        m_notes->setVisible(count > 0);
        auto label = QString::fromStdString(site_label(key));
        m_notes->setText(count == 1 ? QString("Remembers 1 thing about %1").arg(label) : QString("Remembers %1 things about %2").arg(count).arg(label));
        m_notes->setToolTip(preview.trimmed() + "\n\nClick to open the notes file.");
    }

    void build_header_tools()
    {
        m_header_tools = new QWidget;
        auto* rows = new QVBoxLayout(m_header_tools);
        rows->setContentsMargins(0, 0, 0, 0);
        rows->setSpacing(0);
        auto* tools = new QHBoxLayout;
        tools->setContentsMargins(0, 0, 0, 0);
        tools->setSpacing(2);
        rows->addLayout(tools);

        // The site the conversation belongs to: its icon and name, and while it follows the person, where they are, on
        // a line of its own under them, which has the width of the header and not only what the buttons leave.
        m_site_icon = new QLabel;
        m_site_icon->setFixedSize(16, 16);
        tools->addWidget(m_site_icon);
        m_site_icon_gap = new QWidget;
        m_site_icon_gap->setFixedWidth(5);
        tools->addWidget(m_site_icon_gap);
        m_site_name = new QLabel;
        m_site_name->setObjectName("SuperbirdAiSiteName");
        m_site_name->setTextFormat(Qt::PlainText);
        m_site_name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        tools->addWidget(m_site_name, 1);
        m_site_following = new ElidedLabel;
        m_site_following->setObjectName("SuperbirdAiFollowing");
        rows->addWidget(m_site_following);

        m_earlier = new QPushButton;
        m_earlier->setObjectName("SuperbirdAiPill");
        m_earlier->setCursor(Qt::PointingHandCursor);
        m_earlier->setAttribute(Qt::WA_LayoutUsesWidgetRect);
        m_earlier->setToolTip("Earlier in this conversation");
        m_earlier->setFocusPolicy(Qt::NoFocus);
        QObject::connect(m_earlier, &QPushButton::clicked, this, [this] { show_earlier(); });
        tools->addWidget(m_earlier);

        auto header_button = [&](QString const& text) {
            auto* button = new QToolButton;
            button->setObjectName("SuperbirdAiHeaderButton");
            button->setText(text);
            button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            button->setIconSize(QSize(12, 12));
            button->setCursor(Qt::PointingHandCursor);
            button->setFocusPolicy(Qt::NoFocus);
            tools->addWidget(button);
            return button;
        };
        m_follow = header_button("Follow me");
        m_follow->setCheckable(true);
        QObject::connect(m_follow, &QToolButton::clicked, this, [this] { toggle_follow(); });
        m_new = header_button("New");
        m_new->setToolTip("Start this site's conversation over. Its notes stay.");
        QObject::connect(m_new, &QToolButton::clicked, this, [this] { start_over(); });

        m_more = new QToolButton;
        m_more->setObjectName("SuperbirdAiIconButton");
        m_more->setAccessibleName("Agent");
        m_more->setToolTip("Agent");
        m_more->setIconSize(QSize(16, 16));
        m_more->setCursor(Qt::PointingHandCursor);
        QObject::connect(m_more, &QToolButton::clicked, this, [this] { show_more_menu(); });
        tools->addWidget(m_more);
    }

    void update_header()
    {
        auto key = shown_key();
        m_site_name->setText(QString::fromStdString(site_label(key)));
        m_site_name->setToolTip(key == BROWSER_SITE ? QString("Superbird's own pages") : QString::fromStdString(key));
        auto icon = m_pane.window_hooks().site_icon ? m_pane.window_hooks().site_icon(key) : QIcon {};
        m_site_icon->setPixmap(icon.isNull() ? QPixmap {} : icon.pixmap(QSize(16, 16), devicePixelRatioF()));
        m_site_icon->setVisible(!icon.isNull());
        m_site_icon_gap->setVisible(!icon.isNull());
        // NB: The line under the name starts where the name does.
        m_site_following->setIndent(icon.isNull() ? 0 : 16 + 5);

        bool following = !m_follow_site.empty();
        m_follow->setChecked(following);
        m_follow->setText(following ? "Following" : "Follow me");
        m_follow->setIcon(following ? m_follow_icon_on : m_follow_icon_off);
        auto here = m_pane.site();
        auto home_label = QString::fromStdString(site_label(m_follow_site));
        m_follow->setToolTip(following
                ? (here == m_follow_site ? QString("Stop following. This conversation stays with %1.").arg(home_label)
                                         : QString("Stop following: %1 goes back to its tabs, and you see %2.").arg(home_label, QString::fromStdString(site_label(here))))
                : QString("Keep this conversation with you while you switch sites"));
        bool away = following && here != m_follow_site;
        m_site_following->set_full_text(away ? QString("Following you to %1").arg(here == BROWSER_SITE ? QString("Superbird pages") : QString::fromStdString(here)) : QString {});
        m_site_following->setVisible(away);

        m_input->setPlaceholderText(away ? QString("Ask about %1 (in %2)").arg(QString::fromStdString(here), home_label)
                                         : QString("Ask about %1…").arg(key == BROWSER_SITE ? QString("this page") : QString::fromStdString(key)));
    }

    // "Follow me": the conversation on screen stays there as the person goes to other sites. Stopping sends it back to
    // its own site, with what was done elsewhere, and the pane shows the current site's conversation.
    void toggle_follow()
    {
        if (m_follow_site.empty()) {
            m_follow_site = m_pane.site();
            m_returning_site.clear();
        } else {
            auto home = m_follow_site;
            m_follow_site.clear();
            switch_shown();
            if (home != m_pane.site())
                went_home(home);
            site_changed();
        }
        update_header();
        refresh();
        m_pane.marked_site_changed();
    }

    // Shows the conversation going back to its site: its name flies off toward the tabs, the site's tabs stay marked a
    // moment, and a note says where it went, with a button that goes there.
    void went_home(std::string const& home)
    {
        auto label = QString::fromStdString(site_label(home));
        m_returning_site = home;
        m_returning_timer->start(RETURN_MARK_MS);
        fly_home(label);
        show_toast(QString("%1 went back to its tabs, with what you did here. You're now in %2.").arg(label, QString::fromStdString(site_label(m_pane.site()))),
            home == BROWSER_SITE ? std::string {} : home);
    }

    void fly_home(QString const& label)
    {
        auto* top = window();
        if (!top || !m_site_name->isVisible())
            return;
        auto* flight = new QLabel(label, top);
        flight->setTextFormat(Qt::PlainText);
        auto accent = Ladybird::Theme::accent();
        auto soft = accent;
        soft.setAlphaF(0.18f);
        flight->setStyleSheet(QString("QLabel { color: %1; background: %2; border: 1px solid %3; border-radius: 8px; padding: 4px 9px; font-size: 12px; font-weight: 600; }")
                .arg(css(Ladybird::Theme::panel(Ladybird::Theme::chrome_palette(*this)).text), css(soft), css(accent)));
        flight->adjustSize();
        auto start = m_site_name->mapTo(top, QPoint(0, 0));
        flight->move(start);
        flight->show();
        flight->raise();
        // NB: Toward the tabs: up and to the left, where both the tab strip and the tab tree are.
        auto end = QPoint(std::max(start.x() - top->width() / 3, 24), 6);
        auto* move = new QPropertyAnimation(flight, "pos", flight);
        move->setDuration(650);
        move->setStartValue(start);
        move->setEndValue(end);
        move->setEasingCurve(QEasingCurve::InOutCubic);
        auto* effect = new QGraphicsOpacityEffect(flight);
        flight->setGraphicsEffect(effect);
        auto* fade = new QPropertyAnimation(effect, "opacity", flight);
        fade->setDuration(650);
        fade->setStartValue(1.0);
        fade->setKeyValueAt(0.6, 0.9);
        fade->setEndValue(0.0);
        QObject::connect(move, &QPropertyAnimation::finished, flight, &QObject::deleteLater);
        move->start();
        fade->start();
    }

    void build_toast()
    {
        m_toast = new QFrame(this);
        m_toast->setObjectName("SuperbirdAiToast");
        auto* row = new QHBoxLayout(m_toast);
        row->setContentsMargins(12, 8, 8, 8);
        row->setSpacing(10);
        m_toast_text = new QLabel;
        m_toast_text->setWordWrap(true);
        m_toast_text->setTextFormat(Qt::PlainText);
        row->addWidget(m_toast_text, 1);
        m_toast_go = new QPushButton("Go there");
        m_toast_go->setCursor(Qt::PointingHandCursor);
        m_toast_go->setFocusPolicy(Qt::NoFocus);
        QObject::connect(m_toast_go, &QPushButton::clicked, this, [this] {
            m_toast->hide();
            if (m_pane.window_hooks().go_to_site)
                m_pane.window_hooks().go_to_site(m_toast_site);
        });
        row->addWidget(m_toast_go);
        m_toast->hide();
    }

    // A short note over the bottom of the conversation, with a button to a site's tab when `site` is given.
    void show_toast(QString const& text, std::string const& site)
    {
        m_toast_text->setText(text);
        m_toast_site = site;
        m_toast_go->setVisible(!site.empty());
        place_toast();
        m_toast->show();
        m_toast->raise();
        m_toast_timer->start(TOAST_MS);
    }

    void place_toast()
    {
        auto width = std::max(this->width() - 24, 120);
        m_toast->setFixedWidth(width);
        m_toast->adjustSize();
        // NB: Just over the message box.
        m_toast->move(12, std::max(height() - 64 - m_toast->height(), 0));
    }

    // Starts the site's conversation over: the agent lets the old one go, and the site's notes stay.
    void start_over()
    {
        auto key = shown_key();
        auto& conversation = this->conversation(key);
        if (m_client)
            m_client->close_session(key);
        // NB: Only the window that holds the site's kept conversation, or saved the one still kept while no other window
        //     holds it, forgets it: another window may have loaded that same conversation since, and it is now its.
        if (conversation.kept) {
            chats().forget(m_agent.id, key);
            chats().save();
        } else if (!conversation.saved_id.empty() && !held_elsewhere(key) && chats().forget_if(m_agent.id, key, conversation.saved_id)) {
            chats().save();
        }
        let_go_of_site(key);
        auto draft = m_input->toPlainText();
        conversation = Conversation {};
        conversation.draft = draft;
        m_permission_box->hide();
        show_toast(QString("Started fresh on %1. Its notes stay.").arg(QString::fromStdString(site_label(key))), {});
        refresh();
        render();
    }

    // Which agent the pane uses. The AI folder is in Settings, Superbird, AI.
    void show_more_menu()
    {
        // NB: Without a parent, so the menu is the system's own rather than one drawn with the pane's style sheet.
        QMenu menu;
        auto const& agents = acp_agents();
        std::vector<QAction*> agent_actions;
        for (size_t index = 0; index < agents.size(); ++index) {
            auto* action = menu.addAction(to_qt(agents[index].name));
            action->setCheckable(true);
            action->setChecked(static_cast<int>(index) == m_pane.agent_index());
            agent_actions.push_back(action);
        }
        QPointer<AgentPage> page = this;
        QPointer<AcpPane> pane = &m_pane;
        auto* chosen = menu.exec(m_more->mapToGlobal(QPoint(m_more->width() - menu.sizeHint().width(), m_more->height() + 2)));
        // NB: The page may be gone by the time the menu closes, as when AI is turned off meanwhile.
        if (!page || !pane || !chosen)
            return;
        for (size_t index = 0; index < agent_actions.size(); ++index) {
            if (chosen == agent_actions[index]) {
                pane->select_agent(static_cast<int>(index));
                return;
            }
        }
    }

    void show_earlier()
    {
        auto& conversation = shown();
        if (conversation.turns.size() < 2)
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
        for (size_t index = 0; index + 1 < conversation.turns.size(); ++index) {
            auto const& turn = conversation.turns[index];
            // NB: The answer's Markdown shows as the text it renders to.
            auto preview = turn.answer.trimmed().isEmpty()
                ? QString {}
                : QTextDocumentFragment::fromHtml(to_qt(chat_markdown_html(to_std(turn.answer), false, {}))).toPlainText().simplified();
            if (preview.isEmpty()) {
                // NB: Hidden tool lines stay out of the preview too.
                auto shows_tools = AiModule::shows_tool_calls();
                auto last = std::find_if(turn.lines.rbegin(), turn.lines.rend(), [&](auto const& line) { return shows_tools || !line.is_tool; });
                preview = last == turn.lines.rend() ? QStringLiteral("No answer") : last->text;
            }
            rows.push_back({ turn.question, preview });
        }
        // Over the top of the conversation, just under the button.
        m_earlier_list->show_rows(rows, QPoint(12, 4), width() - 24);
    }

    // Shows a turn: an earlier one by its index, or the latest with -1.
    void show_turn(int index)
    {
        auto& conversation = shown();
        conversation.view = index >= 0 && static_cast<size_t>(index) + 1 < conversation.turns.size() ? index : -1;
        // NB: Each turn starts at its top.
        m_follow_answer = false;
        m_exchange->verticalScrollBar()->setValue(0);
        refresh();
        render();
    }

    // What goes before a message sent from another site than the conversation's own.
    std::string context_for(std::string const& key) const
    {
        auto here = m_pane.site();
        auto text = site_context(key, here);
        if (text.empty())
            return {};
        return superbird_context_block(here, text);
    }

    // Opens a site's conversation with the agent: the earlier one when there is one to go on with, or a new one.
    bool needs_process() const
    {
        return !m_client || m_client->state() == AcpClient::State::Failed || m_client->state() == AcpClient::State::NotStarted;
    }

    void open_conversation(std::string const& key)
    {
        if (needs_process())
            start_process();
        if (!m_client || m_client->session_state(key) != AcpClient::SessionState::Closed)
            return;
        auto& conversation = this->conversation(key);
        AcpSessionSetup setup;
        setup.instructions = combine_session_instructions(read_ai_folder_instructions(m_running_folder), site_instructions(key));
        conversation.kept = !conversation.apart && hold_site(key);
        if (!conversation.kept && !conversation.apart) {
            conversation.apart = true;
            add_line(key, QString("%1 is open in another window, so this conversation starts fresh and is not kept.").arg(QString::fromStdString(site_label(key))), false);
        }
        // NB: Until the agent says whether it can load, it is taken to; one that cannot starts a new conversation.
        auto can_load = m_client->state() != AcpClient::State::Ready || m_client->can_load_sessions();
        if (auto earlier = conversation.kept ? earlier_chat(key) : std::nullopt; earlier && can_load) {
            setup.load_id = earlier->session_id;
            // NB: Turns kept from an earlier try that did not finish come back first, so none are lost.
            restore_before_load(conversation);
            // NB: The agent tells the turns again; those shown come back if it cannot.
            conversation.loading = true;
            conversation.before_load = std::move(conversation.turns);
            conversation.turns.clear();
            conversation.answering = -1;
            conversation.view = -1;
            conversation.titles.clear();
            // NB: Messages that wait are kept, and go once the conversation is open; they move out of what comes back
            //     if it cannot be loaded, which takes them again from the turns.
            for (auto& turn : conversation.before_load) {
                if (turn.waiting)
                    conversation.turns.push_back(std::move(turn));
            }
            std::erase_if(conversation.before_load, [](Turn const& turn) { return turn.waiting; });
        }
        m_client->open_session(key, std::move(setup));
    }

    void restore_before_load(Conversation& conversation)
    {
        if (conversation.before_load.empty())
            return;
        auto waiting = std::move(conversation.turns);
        conversation.turns = std::move(conversation.before_load);
        conversation.before_load.clear();
        for (auto& turn : waiting) {
            if (turn.waiting)
                conversation.turns.push_back(std::move(turn));
        }
    }

    void send()
    {
        auto text = m_input->toPlainText().trimmed();
        if (text.isEmpty())
            return;
        m_input->clear();
        send_text(text);
    }

    // Sends a message to a conversation as if the person had typed it there: at once when it is on screen, and
    // otherwise as the start of what they write next on its site.
    void tell_agent(std::string const& key, QString const& text)
    {
        if (key == shown_key()) {
            send_text(text);
            return;
        }
        auto& conversation = this->conversation(key);
        conversation.draft = conversation.draft.trimmed().isEmpty() ? text : text + "\n\n" + conversation.draft;
    }

    // Sends a message to the conversation on screen as if the person had typed it.
    void send_text(QString const& text)
    {
        auto key = shown_key();
        auto& conversation = this->conversation(key);
        conversation.draft.clear();
        conversation.last_active = now_ms();
        // A new message always brings the pane back to now, and the view follows the answer as it comes in.
        conversation.view = -1;
        if (m_earlier_list)
            m_earlier_list->close();
        m_follow_answer = true;
        auto here = m_pane.site();
        auto asked_on = here != key ? QString::fromStdString(here) : QString {};
        auto session = m_client ? m_client->session_state(key) : AcpClient::SessionState::Closed;
        if (session == AcpClient::SessionState::Ready && m_client->state() == AcpClient::State::Ready) {
            conversation.turns.push_back(Turn { .question = text, .answer = {}, .lines = {}, .waiting = false, .site = asked_on, .told = {} });
            m_client->send_prompt(key, text.toStdString(), context_for(key));
            prompt_sent(conversation);
            if (conversation.kept) {
                chats().touch(m_agent.id, key, now_seconds());
                chats().save();
            }
        } else {
            // NB: Starting ends any earlier process and forgets what waited for it, so the agent starts before the
            //     message waits for it. One that cannot start gives the text back, so nothing the person wrote is lost.
            if (session == AcpClient::SessionState::Closed && needs_process()) {
                start_process();
                if (!m_client) {
                    m_input->setPlainText(text);
                    refresh();
                    schedule_render();
                    return;
                }
            }
            // Messages sent while the agent is busy or starting go to it as one, so they are one turn too.
            if (!conversation.turns.empty() && conversation.turns.back().waiting)
                conversation.turns.back().question += "\n\n" + text;
            else
                conversation.turns.push_back(Turn { .question = text, .answer = {}, .lines = {}, .waiting = true, .site = asked_on, .told = {} });
            conversation.queued << text;
            if (session == AcpClient::SessionState::Closed)
                open_conversation(key);
        }
        refresh();
        schedule_render();
    }

    // The messages that waited for a conversation to open go after the turns the agent told again as it loaded, as one
    // turn, which the agent's answer then goes to.
    static void settle_waiting(Conversation& conversation)
    {
        std::vector<Turn> told;
        std::optional<Turn> waiting;
        for (auto& turn : conversation.turns) {
            if (!turn.waiting) {
                told.push_back(std::move(turn));
            } else if (!waiting) {
                waiting = std::move(turn);
            } else {
                waiting->question += "\n\n" + turn.question;
            }
        }
        if (waiting)
            told.push_back(std::move(*waiting));
        conversation.turns = std::move(told);
    }

    // Takes back the turn of messages that were never sent, as their text goes back in the box.
    void drop_waiting_turn(Conversation& conversation)
    {
        if (!conversation.turns.empty() && conversation.turns.back().waiting)
            conversation.turns.pop_back();
        conversation.queued.clear();
        if (conversation.answering >= static_cast<int>(conversation.turns.size()))
            conversation.answering = -1;
    }

    // Puts the messages that waited back in the box, as they will not be sent.
    void give_back_waiting(Conversation& conversation)
    {
        if (conversation.queued.isEmpty())
            return;
        auto waiting = conversation.queued;
        drop_waiting_turn(conversation);
        if (auto typed = m_input->toPlainText().trimmed(); !typed.isEmpty())
            waiting << typed;
        m_input->setPlainText(waiting.join("\n\n"));
    }

    // The agent has the person's words; what it says next belongs to the latest question.
    void prompt_sent(Conversation& conversation)
    {
        if (!conversation.turns.empty())
            conversation.turns.back().waiting = false;
        conversation.answering = conversation.turns.empty() ? -1 : static_cast<int>(conversation.turns.size()) - 1;
        conversation.phase = Phase::Reading;
        conversation.tool_title.clear();
    }

    // The turn the agent's words, tools and problems go to.
    static Turn* output_turn(Conversation& conversation)
    {
        if (conversation.answering >= 0 && static_cast<size_t>(conversation.answering) < conversation.turns.size())
            return &conversation.turns[static_cast<size_t>(conversation.answering)];
        return conversation.turns.empty() ? nullptr : &conversation.turns.back();
    }

    void add_line(std::string const& key, QString const& text, bool is_tool)
    {
        auto& conversation = this->conversation(key);
        if (auto* turn = output_turn(conversation))
            turn->lines.push_back({ text, is_tool });
        else
            conversation.loose_notes.push_back({ text, is_tool });
        if (key == shown_key())
            schedule_render();
    }

    void note(QString const& text) { add_line(shown_key(), text, false); }

    void set_phase(std::string const& key, Phase phase)
    {
        auto& conversation = this->conversation(key);
        if (conversation.phase == phase && phase != Phase::Tool)
            return;
        conversation.phase = phase;
        if (key == shown_key())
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

    // Writes the shown turn into the exchange: the site it was asked on when the conversation followed the person
    // there, the question, small and muted behind a rule, the tools and notes, and the answer. The view stays at the end
    // while the person reads along, and where they left it if they scrolled back.
    void render()
    {
        auto palette = Ladybird::Theme::chrome_palette(*this);
        auto const& chrome = Ladybird::Theme::chrome(palette);
        auto const& panel = Ladybird::Theme::panel(palette);
        // NB: Rich text takes opaque colors best, so the panel's translucent ones are laid over the pane's ground.
        auto opaque = [&](QColor const& color) { return Ladybird::ChromeStyle::mix(chrome.toolbar, QColor(color.red(), color.green(), color.blue()), color.alphaF()).name(); };
        auto escaped = [](QString const& text) { return text.toHtmlEscaped(); };
        auto& conversation = shown();

        std::vector<Line> const* lines = &conversation.loose_notes;
        Turn const* turn = nullptr;
        // NB: Now is the turn being answered, while messages that wait for it show as a note under it.
        Turn const* waiting = nullptr;
        auto const& turns = conversation.turns;
        if (conversation.view >= 0 && static_cast<size_t>(conversation.view) < turns.size()) {
            turn = &turns[static_cast<size_t>(conversation.view)];
        } else if (conversation.answering >= 0 && static_cast<size_t>(conversation.answering) + 1 < turns.size() && turns.back().waiting) {
            turn = &turns[static_cast<size_t>(conversation.answering)];
            waiting = &turns.back();
        } else if (!turns.empty()) {
            turn = &turns.back();
        }
        if (turn)
            lines = &turn->lines;

        QString html;
        if (turn && !turn->site.isEmpty()) {
            html += QString("<p style=\"margin-top:0; margin-bottom:4px; color:%1; font-size:11px;\">on %2</p>")
                        .arg(opaque(panel.muted), escaped(turn->site == QString::fromUtf8(BROWSER_SITE.data(), BROWSER_SITE.size()) ? QString("Superbird pages") : turn->site));
        }
        if (turn && !turn->question.isEmpty()) {
            html += QString("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"0\"><tr><td width=\"2\" style=\"background-color:%1;\"></td>"
                            "<td style=\"padding-left:10px; color:%2; font-size:13px; white-space:pre-wrap;\">%3</td></tr></table>")
                        .arg(opaque(panel.separator), opaque(panel.muted), escaped(turn->question));
        }
        // NB: Only the last few tools of a turn, as a long run of them would push the answer out of sight.
        constexpr int SHOWN_TOOLS = 3;
        // NB: None unless the person asked to see them in Settings.
        auto shown_tools = AiModule::shows_tool_calls() ? SHOWN_TOOLS : 0;
        int tools = 0;
        for (auto const& line : *lines)
            tools += line.is_tool ? 1 : 0;
        int tool_index = 0;
        for (auto const& line : *lines) {
            if (line.is_tool && tool_index++ < tools - shown_tools)
                continue;
            html += QString("<p style=\"margin-top:6px; margin-bottom:0; color:%1; font-size:12px; white-space:pre-wrap;\">%2</p>").arg(opaque(panel.muted), escaped(line.text));
        }
        // NB: The answer is Markdown, in the color of the tool lines and notes so it reads as part of the pane, a little
        //     larger. Text still arriving is settled first, so its markers don't flicker.
        if (turn && !turn->answer.trimmed().isEmpty()) {
            // NB: A prompt that failed leaves its turn as the one being answered, though no more text comes.
            auto working = m_client && m_client->session_state(shown_key()) == AcpClient::SessionState::Working;
            auto streaming = working && conversation.answering >= 0 && turn == &turns[static_cast<size_t>(conversation.answering)];
            // NB: Text still arriving keeps its line end, which tells a line that ended from one still being written.
            auto answer = chat_markdown_html(to_std(streaming ? turn->answer : turn->answer.trimmed()), streaming, { opaque(panel.control).toStdString(), opaque(panel.separator).toStdString() });
            html += QString("<div style=\"margin-top:10px; margin-bottom:4px; color:%1; font-size:15px;\">%2</div>").arg(opaque(panel.muted), to_qt(answer));
        }

        if (waiting)
            html += QString("<p style=\"margin-top:10px; margin-bottom:0; color:%1; font-size:12px; white-space:pre-wrap;\">Sends next: %2</p>").arg(opaque(panel.muted), escaped(waiting->question));

        auto* bar = m_exchange->verticalScrollBar();
        auto at_end = m_follow_answer || bar->value() >= bar->maximum() - 4;
        auto position = bar->value();
        m_exchange->document()->setDefaultStyleSheet(answer_style_sheet(opaque(panel.control), opaque(panel.link)));
        m_exchange->setHtml(html);
        bar->setValue(at_end ? bar->maximum() : position);
    }

    void refresh()
    {
        auto key = shown_key();
        auto& conversation = shown();
        auto state = m_client ? m_client->state() : AcpClient::State::NotStarted;
        auto session = m_client ? m_client->session_state(key) : AcpClient::SessionState::Closed;
        QString status;
        auto orb = OrbState::Idle;
        if (state == AcpClient::State::NotStarted) {
            status = QString("%1 starts when you send a message").arg(agent_name());
        } else if (state == AcpClient::State::Starting || (state == AcpClient::State::Ready && session == AcpClient::SessionState::Opening)) {
            status = m_signing_in ? QStringLiteral("Waiting for you to sign in…") : conversation.loading ? QStringLiteral("Picking up where you left off…")
                                                                                                         : QStringLiteral("Starting…");
            orb = OrbState::Working;
        } else if (state == AcpClient::State::NeedsSignIn) {
            status = QString("Sign in to %1 to go on").arg(agent_name());
        } else if (state == AcpClient::State::Failed) {
            status = QString("%1 stopped. Send a message to start it again.").arg(agent_name());
        } else if (session == AcpClient::SessionState::Working) {
            switch (conversation.phase) {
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
                status = conversation.tool_title.isEmpty() || !AiModule::shows_tool_calls() ? QStringLiteral("Working") : conversation.tool_title;
                orb = OrbState::Working;
                break;
            case Phase::Answering:
                status = "Answering";
                orb = OrbState::Speaking;
                break;
            }
        } else {
            status = agent_name();
        }
        m_status->setText(m_status->fontMetrics().elidedText(status, Qt::ElideRight, std::max(width() - 32, 80)));
        m_status->setToolTip(status != m_status->text() ? status : QString {});
        // NB: What the agent may do without asking, for the person who wonders.
        m_stage->setToolTip(AiModule::agents_run_freely()
                ? QString("%1 works in the AI folder and acts without asking.").arg(agent_name())
                : QString("%1 works in the AI folder, and uses your tabs and the folder's files without asking; it asks before it runs a command or changes files elsewhere.").arg(agent_name()));
        m_stage->orb().set_state(orb);

        auto starting = state == AcpClient::State::Starting || state == AcpClient::State::NeedsSignIn || (state == AcpClient::State::Ready && session == AcpClient::SessionState::Opening);
        m_send->set_mode(state == AcpClient::State::Ready && session == AcpClient::SessionState::Working ? SendButton::Mode::Stop : starting ? SendButton::Mode::Cancel
                                                                                                                                             : SendButton::Mode::Send);
        m_sign_in_box->setVisible(state == AcpClient::State::NeedsSignIn);
        auto idle = state == AcpClient::State::NotStarted || state == AcpClient::State::Failed || (state == AcpClient::State::Ready && (session == AcpClient::SessionState::Ready || session == AcpClient::SessionState::Closed));
        auto offering = m_offer && key == m_offer_key;
        m_chips->setVisible(idle && conversation.view < 0 && conversation.queued.isEmpty() && !offering);
        if (m_offer) {
            auto show_options = offering && conversation.view < 0;
            // NB: Hidden cards preview nothing; the page shows what is kept while another conversation is on screen.
            if (!show_options && m_options->isVisible())
                AiService::the().preview_theme_option(m_offer, std::nullopt);
            m_options->setVisible(show_options);
        }

        auto earlier = static_cast<int>(conversation.turns.size()) - 1;
        m_earlier->setText(QString("%1 earlier").arg(earlier));
        m_earlier->setVisible(earlier > 0);
        m_back_to_now->setVisible(conversation.view >= 0);
        m_new->setEnabled(!conversation.turns.empty() || session != AcpClient::SessionState::Closed || earlier_chat(key).has_value());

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
        if (m_toast->isVisible())
            place_toast();
    }

    // Lets go of conversations off screen and quiet a while, when the agent can load them again.
    void let_go_of_idle_conversations()
    {
        if (!m_client || !m_client->can_load_sessions())
            return;
        auto shown = shown_key();
        auto cutoff = now_ms() - LET_GO_AFTER_MS;
        std::vector<std::string> idle;
        for (auto const& [key, conversation] : m_conversations) {
            // NB: A conversation that is not kept cannot be loaded again, so it is not let go: its turns would stay
            //     on screen while the agent no longer had them.
            if (!conversation.kept || (key == shown && m_pane.isVisible()) || conversation.asking || !conversation.queued.isEmpty() || conversation.last_active > cutoff)
                continue;
            if (m_client->session_state(key) == AcpClient::SessionState::Ready)
                idle.push_back(key);
        }
        for (auto const& key : idle) {
            m_client->close_session(key);
            let_go_of_site(key);
            // NB: Its turns are told again when it loads; until then the pane keeps showing them.
        }
    }

    void start_process()
    {
        end_process();
        std::string problem;
        auto folder = AiModule::prepare_ai_folder(problem);
        if (!folder) {
            note(QString::fromStdString(problem));
            refresh();
            return;
        }
        m_running_folder = folder->path;
        // NB: In a folder of the person's own, Superbird leaves SUPERBIRD.md out of the folder; the agent still gets
        //     Superbird's instructions directly via ACP systemPrompt.
        if (!folder->has_instructions)
            note("This folder is not Superbird's, so Superbird did not add SUPERBIRD.md to it. The agent still gets Superbird's instructions.");
        auto environment = QProcessEnvironment::systemEnvironment();
        auto home = QDir::homePath().toStdString();
        auto user_codex_home = environment.value("CODEX_HOME").toStdString();
        auto claude_config_dir = environment.value("CLAUDE_CONFIG_DIR").toStdString();
        // NB: The pane's agent starts as a session of its own, never as the child of a Claude session Superbird was
        //     started from, and never inheriting external CODEX_CONFIG overrides.
        for (auto const& name : environment.keys()) {
            if (!acp_agent_keeps_variable(name.toStdString()))
                environment.remove(name);
        }
        std::string isolated_codex_home;
        if (m_agent.id == std::string_view("codex")) {
            isolated_codex_home = prepare_isolated_codex_home(folder->path, home, user_codex_home);
            if (isolated_codex_home.empty()) {
                note("Superbird could not prepare an isolated Codex configuration in the AI folder.");
                refresh();
                return;
            }
            environment.insert("CODEX_HOME", QString::fromStdString(isolated_codex_home));
        }
        m_client.reset(new AcpClient(*this, [this](std::string line) {
            if (m_process) {
                line += '\n';
                m_process->write(line.data(), static_cast<qint64>(line.size()));
            }
        }));
        // NB: Not a child of the page: an ended agent is left to quit, and its process is deleted when it has.
        m_client->set_runs_freely(AiModule::agents_run_freely());
        m_client->set_config_values(AiModule::agent_config_values(m_agent));
        if (m_agent.id == std::string_view("claude-code"))
            m_client->set_claude_settings(load_claude_settings_for_pane(home, claude_config_dir));
        m_process = new QProcess;
        auto arguments = acp_launch_arguments(m_agent);
        // NB: A program started from the Dock has almost no PATH, so the person's own shell finds Node.js (Homebrew,
        //     nvm), and the usual Homebrew folders are added in case their shell setup lives somewhere it does not read.
        QStringList command;
        if (!isolated_codex_home.empty()) {
            // NB: Re-apply via `env` after the login shell runs its profile, so ~/.zprofile cannot override CODEX_HOME
            //     or inject CODEX_CONFIG back into the pane's Codex process.
            command << "env" << "-u" << "CODEX_CONFIG" << shell_quoted("CODEX_HOME=" + isolated_codex_home);
        }
        for (auto const& argument : arguments)
            command << shell_quoted(argument);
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
        // NB: The agent runs in its own process group (see setsid above), so what it offers from the browser
        //     connection is known to come from this page.
        if (auto group = m_process->processId(); group > 0) {
            QPointer<AgentPage> page = this;
            AiService::the().add_offer_host(this, group, [page](AiService::ThemeOffer offer) {
                return page && page->show_offer(std::move(offer));
            });
        }
        m_client->start(folder->path, browser_connection());
        refresh();
    }

    // The conversation an offer came from: the one answering. NB: Every conversation shares the agent, so when more
    //     than one is answering, which one asked cannot be told, and there is none.
    std::optional<std::string> offering_conversation()
    {
        if (!m_client)
            return std::nullopt;
        std::vector<std::string> working;
        for (auto const& [key, conversation] : m_conversations) {
            if (m_client->session_state(key) == AcpClient::SessionState::Working)
                working.push_back(key);
        }
        if (working.size() == 1)
            return working.front();
        return std::nullopt;
    }

    bool show_offer(AiService::ThemeOffer offer)
    {
        auto key = offering_conversation();
        if (!key)
            return false;
        // NB: A new offer takes the place of one the person did not pick from.
        if (m_offer)
            AiService::the().drop_theme_offer(m_offer);
        m_offer = offer.id;
        m_offer_key = std::move(*key);
        std::vector<ThemeOptionCards::Option> options;
        for (auto const& option : offer.options) {
            std::vector<QColor> swatches;
            for (auto const& color : option.swatches)
                swatches.emplace_back(QString::fromStdString(color));
            options.push_back({ QString::fromStdString(option.label), QString::fromStdString(option.description), std::move(swatches) });
        }
        m_options->show_options(options);
        conversation(m_offer_key).view = -1;
        refresh();
        return true;
    }

    void end_process()
    {
        AiService::the().remove_offer_host(this);
        m_offer = 0;
        m_offer_key.clear();
        m_options->clear();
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
        m_permission_box->hide();
        for (auto& [key, conversation] : m_conversations) {
            // NB: Messages that waited on a site not on screen go back to its box, as the text of the one on screen
            //     does; nothing the person wrote is lost.
            if (!conversation.queued.isEmpty() && key != m_shown) {
                auto text = conversation.queued.join("\n\n");
                drop_waiting_turn(conversation);
                conversation.draft = conversation.draft.trimmed().isEmpty() ? text : text + "\n\n" + conversation.draft;
            }
            // NB: A conversation that was loading shows its turns again, with what waited after them, before what
            //     waited is marked as not going to the agent.
            if (conversation.loading) {
                conversation.loading = false;
                restore_before_load(conversation);
            }
            conversation.queued.clear();
            conversation.titles.clear();
            conversation.asking.reset();
            // NB: What waited is no longer going to the agent; its question stays, with the note that says why.
            if (!conversation.turns.empty())
                conversation.turns.back().waiting = false;
            conversation.answering = -1;
            conversation.phase = Phase::None;
            conversation.tool_title.clear();
        }
        let_go_of_all_sites();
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
        // Everything sent while a conversation was busy or opening goes as one message, in order.
        // NB: Once this call returns, as the client reports the end of the turn just after it reports Ready; the message
        //     that waited must not be taken for the turn that ended.
        if (m_client && m_client->state() == AcpClient::State::Ready && !m_send_pending) {
            m_send_pending = true;
            QTimer::singleShot(0, this, [this] {
                m_send_pending = false;
                send_waiting();
            });
        }
        refresh();
    }

    void send_waiting()
    {
        if (!m_client || m_client->state() != AcpClient::State::Ready)
            return;
        for (auto& [key, conversation] : m_conversations) {
            if (conversation.queued.isEmpty() || m_client->session_state(key) != AcpClient::SessionState::Ready)
                continue;
            auto text = conversation.queued.join("\n\n");
            conversation.queued.clear();
            m_client->send_prompt(key, text.toStdString(), context_for(key));
            prompt_sent(conversation);
            if (conversation.kept) {
                chats().touch(m_agent.id, key, now_seconds());
                chats().save();
            }
        }
        refresh();
        schedule_render();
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

    void on_session_opened(std::string const& key, std::string const& session_id, bool loaded) override
    {
        auto& conversation = this->conversation(key);
        if (conversation.kept) {
            chats().remember(m_agent.id, key, { session_id, now_seconds() });
            chats().save();
            conversation.saved_id = session_id;
        }
        bool tried_to_load = conversation.loading;
        conversation.loading = false;
        conversation.last_active = now_ms();
        if (!loaded && tried_to_load) {
            restore_before_load(conversation);
            add_line(key, QString("%1 could not pick up the earlier conversation, so this one starts fresh. Its notes on the site are kept.").arg(agent_name()), false);
        }
        conversation.before_load.clear();
        settle_waiting(conversation);
        // NB: Each turn the agent told again is complete; what comes next belongs to the person's next message.
        conversation.answering = -1;
        if (key == shown_key()) {
            refresh();
            schedule_render();
        }
    }

    void on_user_text(std::string const& key, std::string const& text) override
    {
        auto& conversation = this->conversation(key);
        // NB: Superbird's block and the person's words are separate blocks of one message, which the agent may tell
        //     one after the other; they make one turn.
        bool joins = !conversation.turns.empty() && conversation.turns.back().answer.isEmpty() && conversation.turns.back().lines.empty() && !conversation.turns.back().told.isEmpty();
        if (!joins)
            conversation.turns.push_back(Turn {});
        auto& turn = conversation.turns.back();
        turn.told += QString::fromStdString(text);
        auto words = user_words_of(turn.told.toStdString());
        turn.question = QString::fromStdString(words.text);
        turn.site = words.site.empty() || words.site == key ? QString {} : QString::fromStdString(words.site);
        if (key == shown_key())
            schedule_render();
    }

    void on_agent_text(std::string const& key, std::string const& text) override
    {
        auto& conversation = this->conversation(key);
        auto* turn = output_turn(conversation);
        if (!turn) {
            conversation.turns.push_back({});
            turn = &conversation.turns.back();
        }
        turn->answer += QString::fromStdString(text);
        if (!conversation.loading) {
            conversation.last_active = now_ms();
            set_phase(key, Phase::Answering);
        }
        if (key == shown_key())
            schedule_render();
    }

    void on_agent_thought(std::string const& key, std::string const&) override
    {
        set_phase(key, Phase::Thinking);
    }

    void on_tool(std::string const& key, std::string const& id, std::string const& title, std::string const& status) override
    {
        auto& conversation = this->conversation(key);
        auto [known, is_new] = conversation.titles.try_emplace(id, title.empty() ? id : title);
        if (is_new)
            add_line(key, "• " + QString::fromStdString(known->second), true);
        else if (!title.empty())
            known->second = title;
        if (status == "failed")
            add_line(key, "  failed: " + QString::fromStdString(known->second), true);
        if (conversation.loading)
            return;
        conversation.last_active = now_ms();
        if (status == "completed" || status == "failed") {
            set_phase(key, Phase::Thinking);
        } else {
            conversation.tool_title = QString::fromStdString(known->second);
            set_phase(key, Phase::Tool);
        }
    }

    void show_permission(AcpPermissionRequest const& request)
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
        auto key = shown_key();
        for (auto const& option : request.options) {
            auto* button = new QPushButton(QString::fromStdString(option.kind == "allow_once" ? "Allow" : "Deny"));
            // NB: Off for a moment, so the second click of a double click on the last question's buttons does not
            //     answer this one unread.
            button->setEnabled(false);
            QTimer::singleShot(std::max(QApplication::doubleClickInterval(), 400), button, [button] { button->setEnabled(true); });
            auto id = option.id;
            QObject::connect(button, &QPushButton::clicked, this, [this, key, id] {
                m_permission_box->hide();
                conversation(key).asking.reset();
                if (m_client)
                    m_client->answer_permission(key, id);
            });
            m_permission_buttons->addWidget(button);
        }
        m_permission_box->show();
    }

    void on_permission_request(std::string const& key, AcpPermissionRequest const& request) override
    {
        auto& conversation = this->conversation(key);
        conversation.asking = request;
        if (key == shown_key()) {
            show_permission(request);
            return;
        }
        // NB: A conversation off screen waits for the person; they are told, with a way to its site.
        show_toast(QString("%1 is waiting for your OK before it goes on.").arg(QString::fromStdString(site_label(key))), key);
    }

    void on_permission_withdrawn(std::string const& key) override
    {
        conversation(key).asking.reset();
        if (key == shown_key())
            m_permission_box->hide();
    }

    void on_turn_ended(std::string const& key, std::string const&) override
    {
        auto& conversation = this->conversation(key);
        conversation.answering = -1;
        conversation.phase = Phase::None;
        conversation.tool_title.clear();
        conversation.last_active = now_ms();
        if (key == shown_key()) {
            update_notes();
            refresh();
            schedule_render();
        }
    }

    void on_problem(std::string const& key, std::string const& problem) override
    {
        // NB: A conversation the agent let go as it opened shows its earlier turns again, and what waited for it goes
        //     back to its box, as it will not be sent; the next message opens it again.
        if (!key.empty() && m_client && m_client->session_state(key) == AcpClient::SessionState::Closed) {
            if (auto it = m_conversations.find(key); it != m_conversations.end()) {
                auto& conversation = it->second;
                if (conversation.loading) {
                    conversation.loading = false;
                    restore_before_load(conversation);
                }
                if (!conversation.queued.isEmpty()) {
                    if (key == shown_key()) {
                        give_back_waiting(conversation);
                    } else {
                        auto text = conversation.queued.join("\n\n");
                        drop_waiting_turn(conversation);
                        conversation.draft = conversation.draft.trimmed().isEmpty() ? text : text + "\n\n" + conversation.draft;
                    }
                }
                let_go_of_site(key);
            }
        }
        add_line(key.empty() ? shown_key() : key, QString::fromStdString(problem), false);
        if (key == shown_key())
            refresh();
    }

    AcpAgent const& m_agent;
    AcpPane& m_pane;
    // The folder the running agent works in.
    std::string m_running_folder;
    std::unique_ptr<AcpClient> m_client;
    QProcess* m_process { nullptr };
    QByteArray m_buffer;
    QByteArray m_errors;
    bool m_signing_in { false };
    bool m_send_pending { false };
    bool m_active { false };
    QTimer* m_start_timer { nullptr };
    QTimer* m_idle_timer { nullptr };

    // Every site's conversation, by its site.
    std::map<std::string, Conversation> m_conversations;
    // The conversation on screen last, whose draft is kept when another takes its place.
    std::string m_shown;
    // The site of the conversation that follows the person, or empty.
    std::string m_follow_site;
    // The site a conversation just went back to, whose tabs stay marked a moment.
    std::string m_returning_site;
    QTimer* m_returning_timer { nullptr };
    std::shared_ptr<SiteChats> m_chats;
    std::string m_chats_folder;
    bool m_render_pending { false };
    bool m_shows_tools { AiModule::shows_tool_calls() };
    // Whether the exchange keeps to the end of the answer, until the person scrolls it.
    bool m_follow_answer { false };

    QPointer<QWidget> m_header_tools;
    QLabel* m_site_icon { nullptr };
    QLabel* m_site_name { nullptr };
    ElidedLabel* m_site_following { nullptr };
    QWidget* m_site_icon_gap { nullptr };
    QPushButton* m_earlier { nullptr };
    QToolButton* m_follow { nullptr };
    QToolButton* m_new { nullptr };
    QToolButton* m_more { nullptr };
    QIcon m_follow_icon_off;
    QIcon m_follow_icon_on;
    QPointer<EarlierList> m_earlier_list;
    OrbStage* m_stage { nullptr };
    QLabel* m_status { nullptr };
    QPushButton* m_back_to_now { nullptr };
    QTextBrowser* m_exchange { nullptr };
    QWidget* m_chips { nullptr };
    FlowLayout* m_chips_layout { nullptr };
    Suggestions const* m_suggestions { nullptr };
    ThemeOptionCards* m_options { nullptr };
    // The theme options showing, or 0, and the conversation they belong to.
    uint64_t m_offer { 0 };
    std::string m_offer_key;
    QFrame* m_sign_in_box { nullptr };
    QVBoxLayout* m_sign_in_layout { nullptr };
    QFrame* m_permission_box { nullptr };
    QLabel* m_permission_title { nullptr };
    QPlainTextEdit* m_permission_detail { nullptr };
    QHBoxLayout* m_permission_buttons { nullptr };
    QPushButton* m_notes { nullptr };
    InputBox* m_input { nullptr };
    SendButton* m_send { nullptr };
    QFrame* m_toast { nullptr };
    QLabel* m_toast_text { nullptr };
    QPushButton* m_toast_go { nullptr };
    std::string m_toast_site;
    QTimer* m_toast_timer { nullptr };
};

AcpPane::AcpPane(Window window, QWidget* parent)
    : QWidget(parent)
    , m_window(std::move(window))
    , m_site(BROWSER_SITE)
{
    setObjectName("SuperbirdAiPane");
    m_layout = new QVBoxLayout(this);
    // NB: The left edge is the line between the page and the pane, which the pane paints.
    m_layout->setContentsMargins(1, 0, 0, 0);
    m_layout->setSpacing(0);

    // One slim row: the site's name, and the agent's buttons for it.
    auto* header = new QHBoxLayout;
    header->setContentsMargins(14, 6, 8, 0);
    header->setSpacing(4);
    m_header_tools = new QStackedWidget;
    header->addWidget(m_header_tools, 1);
    m_layout->addLayout(header);

    m_pages = new QStackedWidget;
    for (auto const& agent : acp_agents()) {
        auto* page = new AgentPage(agent, *this, m_pages);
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
    for (int other = 0; other < m_pages->count(); ++other)
        static_cast<AgentPage*>(m_pages->widget(other))->set_active(other == index);
    marked_site_changed();
}

int AcpPane::agent_index() const
{
    return m_pages->currentIndex();
}

void AcpPane::set_site(std::string const& site)
{
    auto key = site.empty() ? std::string(BROWSER_SITE) : site;
    if (key == m_site)
        return;
    m_site = key;
    for (int index = 0; index < m_pages->count(); ++index)
        static_cast<AgentPage*>(m_pages->widget(index))->site_changed();
    marked_site_changed();
}

void AcpPane::site_icon_changed()
{
    for (int index = 0; index < m_pages->count(); ++index)
        static_cast<AgentPage*>(m_pages->widget(index))->site_icon_changed();
}

void AcpPane::set_page(std::string const& url)
{
    auto const& suggestions = suggestions_for(url);
    for (int index = 0; index < m_pages->count(); ++index)
        static_cast<AgentPage*>(m_pages->widget(index))->set_suggestions(suggestions);
}

std::string AcpPane::marked_site() const
{
    if (auto* page = static_cast<AgentPage*>(m_pages->currentWidget()))
        return page->marked_site();
    return {};
}

void AcpPane::marked_site_changed()
{
    if (m_window.marked_site_changed)
        m_window.marked_site_changed();
}

void AcpPane::set_site_section(QWidget* section)
{
    set_site_section_expanded(false);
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
        m_site_section->setMaximumHeight(m_site_section_expanded ? QWIDGETSIZE_MAX : std::max(height() / 3, 80));
}

void AcpPane::set_site_section_expanded(bool expanded)
{
    if (expanded == m_site_section_expanded)
        return;
    m_site_section_expanded = expanded;
    m_header_tools->setVisible(!expanded);
    m_pages->setVisible(!expanded);
    if (m_site_section)
        m_layout->setStretchFactor(m_site_section, expanded ? 1 : 0);
    fit_site_section();
    // NB: Coming back, the conversation takes the focus, as the person opened the pane to talk.
    if (!expanded)
        focus_input();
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
    if (auto sheet = pane_style_sheet(panel, Ladybird::Theme::accent()); sheet != styleSheet())
        setStyleSheet(sheet);
    for (int index = 0; index < m_pages->count(); ++index)
        static_cast<AgentPage*>(m_pages->widget(index))->restyle();
    update();
}

bool AcpPane::event(QEvent* event)
{
    // NB: A pane shown again picks up the earlier conversation of the site it shows, which it left while hidden.
    if (event->type() == QEvent::Show) {
        QTimer::singleShot(0, this, [this] {
            if (auto* page = static_cast<AgentPage*>(m_pages->currentWidget()); page && isVisible())
                page->site_changed();
        });
    }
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
