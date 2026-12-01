/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <AK/Function.h>
#include <LibWebView/Settings.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Motion.h>
#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Core/WindowHost.h>
#include <UI/Qt/Superbird/Modules/CompactChrome/CompactChromeModule.h>
#include <UI/Qt/SystemAppearance.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/TabBar.h>
#include <UI/Qt/WebContentView.h>
#include <UI/Qt/WindowToolbar.h>

#if defined(AK_OS_MACOS)
#    include <UI/Qt/MacWindow.h>
#endif

#include <QApplication>
#include <QEvent>
#include <QMouseEvent>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>
#include <QWindow>

namespace Superbird {

namespace {

// Holds the toolbar over the top of the page, clipped to as much of it as has slid down.
class ToolbarHost final : public QWidget {
public:
    explicit ToolbarHost(QWidget& parent)
        : QWidget(&parent)
    {
        setObjectName("SuperbirdCompactToolbarHost");
#if defined(AK_OS_MACOS) || defined(LADYBIRD_QT_USE_RHI_WIDGET)
        // The web view is native on these presentation paths, so what lies over it must be native too.
        setAttribute(Qt::WA_DontCreateNativeAncestors);
        setAttribute(Qt::WA_NativeWindow);
#endif
        hide();
    }
};

// Follows the pointer over the window, and the toolbar's size.
class WindowEventFilter final : public QObject {
public:
    WindowEventFilter(QObject* parent, QWidget& window, QWidget& toolbar, Function<void(QPointF, bool)> on_pointer_moved, Function<void()> on_pointer_left, Function<void()> on_toolbar_layout)
        : QObject(parent)
        , m_window(&window)
        , m_toolbar(&toolbar)
        , m_on_pointer_moved(move(on_pointer_moved))
        , m_on_pointer_left(move(on_pointer_left))
        , m_on_toolbar_layout(move(on_toolbar_layout))
    {
    }

private:
    // NB: The pointer's events go to the windows first, which see it wherever the widgets under it don't track it
    //     (such as over the page, which is presented by a native view of its own).
    bool event_is_for_this_window(QObject* watched) const
    {
        auto* event_window = qobject_cast<QWindow*>(watched);
        if (!event_window || !m_window)
            return false;
        while (event_window->parent())
            event_window = event_window->parent();
        return event_window == m_window->windowHandle();
    }

    virtual bool eventFilter(QObject* watched, QEvent* event) override
    {
        switch (event->type()) {
        case QEvent::MouseMove:
            if (event_is_for_this_window(watched)) {
                auto const& mouse_event = *static_cast<QMouseEvent*>(event);
                m_on_pointer_moved(mouse_event.globalPosition(), mouse_event.buttons() != Qt::NoButton);
            }
            break;
        case QEvent::Leave:
            if (m_window && watched == m_window->windowHandle())
                m_on_pointer_left();
            break;
        case QEvent::LayoutRequest:
            if (watched == m_toolbar)
                m_on_toolbar_layout();
            break;
        default:
            break;
        }
        return false;
    }

    QPointer<QWidget> m_window;
    QPointer<QWidget> m_toolbar;
    Function<void(QPointF, bool)> m_on_pointer_moved;
    Function<void()> m_on_pointer_left;
    Function<void()> m_on_toolbar_layout;
};

class ActiveWindowCompactChromeHandler final : public CompactChromeCommandHandler {
public:
    virtual bool can_toggle() const override
    {
        auto* module = active_module();
        return module && module->can_toggle();
    }

    virtual void toggle() override
    {
        if (auto* module = active_module())
            module->toggle();
    }

private:
    static CompactChromeModule* active_module()
    {
        auto* window = Ladybird::Application::the().active_window_if_any();
        if (!window)
            return nullptr;
        return static_cast<CompactChromeModule*>(window->superbird().module(COMPACT_CHROME_MODULE_ID));
    }
};

}

static constexpr StringView HOVER_REVEALS_OPTION = "hover_reveals"sv;

static constexpr Array<ModuleOption, 1> OPTIONS { {
    { .id = HOVER_REVEALS_OPTION, .label = "Show the toolbar at the top edge"sv, .description = "Move the pointer to the top of the page to bring the toolbar down. Off, it comes down only for the address field (Cmd/Ctrl+L)."sv },
} };

static constexpr Array<ModuleShortcut, 1> SHORTCUTS { {
    { .command_id = COMPACT_CHROME_TOGGLE_ACTION_ID, .title = "Give the window its toolbar back, or hide it again"sv, .default_shortcut = "Ctrl+Alt+C"sv },
} };

ModuleInfo CompactChromeModule::module_info()
{
    return {
        .id = MODULE_ID,
        .name = "Compact Chrome"sv,
        .description = "Hide the toolbar for more room. It slides down over the page when you point at the top edge or focus the address field, and slides away again after."sv,
        .enabled_by_default = false,
        .options = OPTIONS.span(),
        .shortcuts = SHORTCUTS.span(),
    };
}

void CompactChromeModule::register_actions(ModuleRegistry& registry)
{
    static ActiveWindowCompactChromeHandler handler;
    register_compact_chrome_actions(registry, handler);
}

CompactChromeModule::CompactChromeModule(Ladybird::BrowserWindow& window)
    : m_window(window)
{
    // NB: The window is still being made when its modules are, and lays out its tabs after them.
    QTimer::singleShot(0, &m_window, [this] {
        if (is_enabled() && !m_toolbar_pinned)
            install();
    });
}

CompactChromeModule::~CompactChromeModule()
{
    uninstall();
}

bool CompactChromeModule::is_enabled() const
{
    return ModuleRegistry::the().is_enabled(MODULE_ID);
}

void CompactChromeModule::on_enabled_changed(bool enabled)
{
    // A window that got its toolbar back keeps it only until the module is next switched on.
    m_toolbar_pinned = false;
    if (enabled)
        install();
    else
        uninstall();
}

void CompactChromeModule::on_settings_changed()
{
    m_model.set_hover_reveals(WindowHost::module_option_is_on(MODULE_ID, HOVER_REVEALS_OPTION));
    update();
}

void CompactChromeModule::on_active_tab_changed(Ladybird::Tab*)
{
    // The page that the toolbar lies over is another tab's now.
    if (m_host)
        place();
}

bool CompactChromeModule::can_toggle() const
{
    return is_enabled();
}

void CompactChromeModule::toggle()
{
    if (!is_enabled())
        return;
    m_toolbar_pinned = !m_toolbar_pinned;
    if (m_toolbar_pinned)
        uninstall();
    else
        install();
}

void CompactChromeModule::reset_reveal()
{
    m_row = {};
    m_model = {};
    m_progress = 0;
    m_shown = false;
}

void CompactChromeModule::install()
{
    if (m_host)
        return;

    auto& tab_widget = m_window.tab_widget();
    auto& toolbar = m_window.toolbar();
    m_host = new ToolbarHost(tab_widget);
    reset_reveal();
    m_model.set_hover_reveals(WindowHost::module_option_is_on(MODULE_ID, HOVER_REVEALS_OPTION));

    m_conceal_timer = new QTimer(m_host);
    m_conceal_timer->setSingleShot(true);
    m_conceal_timer->setInterval(CompactChrome::CONCEAL_DELAY_MS);
    QObject::connect(m_conceal_timer, &QTimer::timeout, m_host, [this] { conceal_delay_elapsed(); });

    m_animation = new QVariantAnimation(m_host);
    QObject::connect(m_animation, &QVariantAnimation::valueChanged, m_host, [this](QVariant const& value) {
        // NB: Setting the next run's values reports them as of where the last run ended.
        if (m_animation->state() != QAbstractAnimation::Running)
            return;
        m_progress = value.toReal();
        place();
    });

    m_event_filter = new WindowEventFilter(
        m_host, m_window, toolbar,
        [this](QPointF position, bool button_is_down) { pointer_moved(position, button_is_down); },
        [this] { pointer_left_window(); },
        [this] {
            // The toolbar grew or shrank (another tab's address field, a bookmarks bar below it).
            if (m_row.isEmpty())
                return;
            m_row.setHeight(m_window.toolbar().sizeHint().height());
            row_changed(m_row);
        });
    qApp->installEventFilter(m_event_filter);
    toolbar.installEventFilter(m_event_filter);

    m_focus_connection = QObject::connect(qApp, &QApplication::focusChanged, m_host, [this](QWidget*, QWidget*) { focus_changed(); });

    tab_widget.set_toolbar_overlay_host(m_host, [this](QRect row) { row_changed(row); });
    focus_changed();
}

void CompactChromeModule::uninstall()
{
    if (!m_host)
        return;

    QObject::disconnect(m_focus_connection);
    if (m_event_filter) {
        qApp->removeEventFilter(m_event_filter);
        m_window.toolbar().removeEventFilter(m_event_filter);
    }
    set_page_overlay_height(0);
    // NB: The toolbar goes back to its row before its host goes, which would take it along.
    m_window.tab_widget().set_toolbar_overlay_host(nullptr, {});
    delete m_host.data();
    reset_reveal();
}

void CompactChromeModule::row_changed(QRect row)
{
    m_row = row;
    m_model.set_row({ .x = row.x(), .y = row.y(), .width = row.width(), .height = row.height() });
    update();
    place();
}

void CompactChromeModule::pointer_moved(QPointF global_position, bool button_is_down)
{
    if (!m_host)
        return;
    auto position = m_window.tab_widget().mapFromGlobal(global_position).toPoint();
    m_model.pointer_moved(position.x(), position.y(), button_is_down);
    update();
}

void CompactChromeModule::pointer_left_window()
{
    m_model.pointer_left_window();
    update();
}

void CompactChromeModule::focus_changed()
{
    if (!m_host)
        return;
    m_model.set_focus_within(focus_is_in_toolbar(), popup_is_open());
    update();
}

void CompactChromeModule::conceal_delay_elapsed()
{
    m_model.conceal_delay_elapsed(popup_is_open());
    update();
}

// NB: The address field isn't the toolbar's: it floats over its slot there in a panel of its own, a native child of the
//     window (see WindowToolbar's FieldPanel), so that it can grow over the page with its suggestions.
static constexpr char FIELD_PANEL_OBJECT_NAME[] = "LadybirdFieldPanel";

bool CompactChromeModule::focus_is_in_toolbar() const
{
    auto& toolbar = m_window.toolbar();
    for (QWidget* widget = QApplication::focusWidget(); widget; widget = widget->parentWidget()) {
        if (widget == &toolbar)
            return true;
        if (widget->window() == &m_window && widget->objectName() == QLatin1StringView(FIELD_PANEL_OBJECT_NAME))
            return true;
    }
    return false;
}

// A menu or popover of this window's, such as one from a toolbar button, which hangs from the toolbar.
bool CompactChromeModule::popup_is_open() const
{
    auto* popup = QApplication::activePopupWidget();
    if (!popup)
        return false;
    auto* anchor = popup->parentWidget();
    return anchor && anchor->window() == &m_window;
}

void CompactChromeModule::update()
{
    if (!m_host || !m_conceal_timer)
        return;
    if (m_model.conceal_is_pending()) {
        if (!m_conceal_timer->isActive())
            m_conceal_timer->start();
    } else {
        m_conceal_timer->stop();
    }
    animate_to(m_model.is_shown());
}

void CompactChromeModule::animate_to(bool shown)
{
    if (m_shown == shown || !m_animation)
        return;
    m_shown = shown;
    m_animation->stop();

    if (Ladybird::SystemAppearance::prefers_reduced_motion()) {
        m_progress = shown ? 1 : 0;
        place();
        return;
    }
    m_animation->setStartValue(m_progress);
    m_animation->setEndValue(shown ? 1.0 : 0.0);
    m_animation->setDuration(shown ? Ladybird::Motion::FAST : Ladybird::Motion::EXIT);
    m_animation->setEasingCurve(shown ? Ladybird::Motion::enter_easing() : Ladybird::Motion::exit_easing());
    m_animation->start();
}

// The toolbar slides out from under the top of the page: only its bottom shows at first, at its full size.
void CompactChromeModule::place()
{
    if (!m_host)
        return;
    if (m_row.isEmpty()) {
        m_host->hide();
        set_page_overlay_height(0);
        return;
    }

    // NB: The host stays shown at no height while the toolbar is up, so the address field can still take focus.
    auto height = qRound(m_row.height() * m_progress);
    m_host->setGeometry(m_row.x(), m_row.y(), m_row.width(), height);
    m_window.toolbar().setGeometry(0, height - m_row.height(), m_row.width(), m_row.height());
    if (m_host->isHidden())
        m_host->show();
    m_host->raise();
    if (height > 0) {
        // A newly shown page can place its native view above the toolbar even when its host is already on top.
        if (auto* handle = m_host->windowHandle())
            handle->raise();
#if defined(AK_OS_MACOS)
        Ladybird::ensure_appkit_window_is_exposed(*m_host);
#endif
    }
    set_page_overlay_height(height);
}

// Where the page is drawn into a surface of its own, it has to leave room for what lies over it.
void CompactChromeModule::set_page_overlay_height(int height)
{
    // NB: The bookmarks bar on hover has the same say over the page's top, and keeps it, so nothing is written then:
    //     even a 0 would take away the room it reserved.
    if (Ladybird::Application::settings().appearance().show_bookmarks_bar == WebView::ShowBookmarksBar::OnHover) {
        m_overlay_tab = nullptr;
        m_overlay_height = 0;
        return;
    }

    auto* tab = m_window.current_tab();
    if (m_overlay_tab && m_overlay_tab != tab && m_overlay_height != 0 && m_overlay_tab->is_loaded())
        m_overlay_tab->view().set_bookmarks_bar_overlay_height(0);
    m_overlay_tab = tab;
    m_overlay_height = height;
    if (tab && tab->is_loaded())
        tab->view().set_bookmarks_bar_overlay_height(height);
}

}
