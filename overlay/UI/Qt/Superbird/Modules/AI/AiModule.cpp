/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Core/WindowHost.h>
#include <UI/Qt/Superbird/Modules/AI/AcpPane.h>
#include <UI/Qt/Superbird/Modules/AI/AiModule.h>
#include <UI/Qt/Superbird/Modules/AI/AiService.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Json.h>

#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QLabel>
#include <QPlainTextEdit>
#include <QHBoxLayout>
#include <QPushButton>
#include <QVBoxLayout>

namespace Superbird {

static constexpr StringView CONNECTIONS_ACTION_ID = "ai.connections"sv;
static constexpr StringView PANE_ACTION_ID = "ai.pane"sv;

static constexpr Array<ModuleShortcut, 1> SHORTCUTS { {
    { .command_id = PANE_ACTION_ID, .title = "Show or hide the AI pane"sv, .default_shortcut = "Ctrl+Alt+I"sv },
} };

ModuleInfo AiModule::module_info()
{
    return {
        .id = MODULE_ID,
        .name = "AI"sv,
        .description = "Let apps such as Claude Desktop, and Claude Code and Codex in a pane beside the page, read your tabs and click, type and open tabs for you. Off until you turn it on; each app asks first, and private windows, built-in pages and password fields stay out of reach."sv,
        .enabled_by_default = false,
        .shortcuts = SHORTCUTS.span(),
    };
}

AiModule::AiModule(Ladybird::BrowserWindow& window)
    : m_window(window)
{
    AiService::the().add_window(*this);
}

AiModule::~AiModule()
{
    delete m_pane_dock;
    AiService::the().remove_window(*this);
}

void AiModule::on_enabled_changed(bool enabled)
{
    if (!enabled && m_pane_dock) {
        // The pane's agents end with it.
        delete m_pane_dock;
        m_pane_dock = nullptr;
    }
    AiService::the().refresh();
}

bool AiModule::can_show_pane() const
{
    return ModuleRegistry::the().is_enabled(MODULE_ID) && m_window.is_private() == WebView::IsPrivate::No;
}

void AiModule::toggle_pane()
{
    // NB: Hiding keeps the pane, its conversation and its agent; only turning AI off or closing the window ends them.
    if (m_pane_dock) {
        if (m_pane_dock->isVisible()) {
            m_pane_dock->hide();
            return;
        }
        if (!can_show_pane())
            return;
        m_pane_dock->show();
        if (auto* pane = static_cast<AcpPane*>(m_pane_dock->widget()))
            pane->focus_input();
        return;
    }
    if (!can_show_pane())
        return;
    m_pane_dock = new QDockWidget("AI", &m_window);
    // NB: The window's background is see-through, so the dock paints its own, or it shows what was drawn there before.
    m_pane_dock->setAutoFillBackground(true);
    m_pane_dock->setFeatures(QDockWidget::DockWidgetClosable);
    m_pane_dock->setAllowedAreas(Qt::RightDockWidgetArea);
    auto* pane = new AcpPane(m_pane_dock);
    m_pane_dock->setWidget(pane);
    m_window.addDockWidget(Qt::RightDockWidgetArea, m_pane_dock);
    m_window.resizeDocks({ m_pane_dock }, { 380 }, Qt::Horizontal);
    // NB: Closing the dock with its own button hides it, like the shortcut does.
    QObject::connect(m_pane_dock, &QObject::destroyed, &m_window, [this] { m_pane_dock = nullptr; });
    pane->focus_input();
}

Optional<u32> AiModule::tab_marker_rgb(Ladybird::Tab& tab) const
{
    return AiService::the().marker_for(tab);
}

// The setting that goes in an app's list of connections to start superbird-mcp.
static std::string connection_snippet()
{
    auto server = Ai::Json::object();
    server.set("command", Ai::Json::string(QCoreApplication::applicationFilePath().toStdString()));
    server.set("args", Ai::Json::array({ Ai::Json::string("--mcp") }));
    auto servers = Ai::Json::object();
    servers.set("superbird", std::move(server));
    auto root = Ai::Json::object();
    root.set("mcpServers", std::move(servers));
    return root.serialize();
}

// A heading in the dialog. NB: Bold by its font, not by markup, which a label may show as written.
static QLabel* heading(QString const& text)
{
    auto* label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    auto font = label->font();
    font.setBold(true);
    label->setFont(font);
    return label;
}

void AiModule::show_connections()
{
    auto& service = AiService::the();
    auto* dialog = new QDialog(&m_window);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle("AI connections");
    dialog->setMinimumWidth(520);
    auto* layout = new QVBoxLayout(dialog);

    layout->addWidget(heading("Connect an app"));
    auto* connect_help = new QLabel("Add this to the app's list of MCP servers (in Claude Desktop, the claude_desktop_config.json file), then restart the app. The first time it uses your tabs, Superbird asks you to allow it.");
    connect_help->setWordWrap(true);
    layout->addWidget(connect_help);
    auto snippet = QString::fromStdString(connection_snippet());
    auto* text = new QPlainTextEdit(snippet);
    text->setReadOnly(true);
    text->setFixedHeight(110);
    layout->addWidget(text);
    auto* copy = new QPushButton("Copy");
    QObject::connect(copy, &QPushButton::clicked, dialog, [snippet] { QApplication::clipboard()->setText(snippet); });
    layout->addWidget(copy, 0, Qt::AlignLeft);

    layout->addWidget(heading("Apps that may use your tabs"));
    auto apps = service.approved_apps();
    if (apps.empty()) {
        layout->addWidget(new QLabel("No app yet."));
    } else {
        for (auto const& app : apps) {
            // The program's path under its name, so two programs with the same name can be told apart.
            auto* name = new QLabel(QString::fromStdString(app.name));
            name->setTextFormat(Qt::PlainText);
            auto* path = new QLabel(QString::fromStdString(app.id));
            path->setTextFormat(Qt::PlainText);
            path->setWordWrap(true);
            path->setTextInteractionFlags(Qt::TextSelectableByMouse);
            path->setForegroundRole(QPalette::PlaceholderText);
            auto* text_layout = new QVBoxLayout;
            text_layout->setSpacing(0);
            text_layout->addWidget(name);
            text_layout->addWidget(path);
            auto* row_layout = new QHBoxLayout;
            row_layout->addLayout(text_layout, 1);
            auto* remove = new QPushButton("Remove");
            auto id = app.id;
            QObject::connect(remove, &QPushButton::clicked, dialog, [this, dialog, id] {
                AiService::the().forget_app(id);
                dialog->close();
                show_connections();
            });
            row_layout->addWidget(remove);
            layout->addLayout(row_layout);
        }
    }
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close);
    QObject::connect(close, &QDialogButtonBox::rejected, dialog, &QDialog::close);
    layout->addWidget(close);
    dialog->show();
}

namespace {

class ActiveWindowAiHandler {
public:
    static AiModule* active_module()
    {
        auto* window = Ladybird::Application::the().active_window_if_any();
        if (!window)
            return nullptr;
        return static_cast<AiModule*>(window->superbird().module(AiModule::MODULE_ID));
    }
};

}

void AiModule::register_actions(ModuleRegistry& registry)
{
    registry.register_action(ActionDescriptor {
        .id = PANE_ACTION_ID,
        .module_id = MODULE_ID,
        .title = "Show or hide the AI pane"sv,
        .category = "AI"sv,
        .is_available = [] {
            auto* module = ActiveWindowAiHandler::active_module();
            return module && module->can_show_pane();
        },
        .trigger = [] {
            if (auto* module = ActiveWindowAiHandler::active_module())
                module->toggle_pane();
        },
    });
    registry.register_action(ActionDescriptor {
        .id = CONNECTIONS_ACTION_ID,
        .module_id = MODULE_ID,
        .title = "AI connections…"sv,
        .category = "AI"sv,
        .is_available = [] { return ActiveWindowAiHandler::active_module() != nullptr; },
        .trigger = [] {
            if (auto* module = ActiveWindowAiHandler::active_module())
                module->show_connections();
        },
    });
}

}
