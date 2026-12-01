/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Core/WindowHost.h>
#include <UI/Qt/Superbird/Modules/BackgroundBlur/BackgroundBlurModel.h>
#include <UI/Qt/Superbird/Modules/BackgroundBlur/BackgroundBlurModule.h>
#include <UI/Qt/Superbird/Modules/BackgroundBlur/BackgroundBlurPlatform.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/Theme.h>
#include <UI/Qt/WebContentView.h>

#include <QEvent>
#include <QPlatformSurfaceEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QTimer>
#include <QWidget>
#include <QWindow>

namespace Superbird {

using namespace BackgroundBlur;

// Lies over one native surface of the window, above the chrome in it, and takes no input. As it paints, it fades what
// the chrome under it painted in the same frame, so the frame's chrome comes out equally see-through everywhere. The
// window has one, and so does each child with a native view of its own (such as the sidebar), as a layer can only
// fade the surface it paints into.
class ChromeFadeLayer final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    ChromeFadeLayer(BackgroundBlurModule& module, Ladybird::BrowserWindow& window, QWidget& host)
        : QWidget(&host)
        , m_module(module)
        , m_window(window)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setFocusPolicy(Qt::NoFocus);
        setGeometry(host.rect());
        host.installEventFilter(this);
    }

protected:
    virtual bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == parentWidget() && event->type() == QEvent::Resize)
            setGeometry(parentWidget()->rect());
        return false;
    }

    virtual void paintEvent(QPaintEvent* event) override
    {
        auto chrome = m_module.chrome_region();
        if (parentWidget() == &m_window)
            m_module.chrome_painted(chrome);
        else
            chrome.translate(-parentWidget()->mapTo(&m_window, QPoint(0, 0)));

        QPainter painter(this);
        painter.setClipRegion(chrome & event->region());
        // NB: The surface holds premultiplied alpha, so this scales the color and alpha of every pixel alike.
        painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        painter.fillRect(rect(), QColor(0, 0, 0, m_module.chrome_opacity()));
    }

private:
    BackgroundBlurModule& m_module;
    Ladybird::BrowserWindow& m_window;
};

// Watches the window, its native window and its pages for what changes the shape of the chrome or the window's surface.
// It lives as long as the module is on, also while the chrome is solid, so it notices when blur becomes possible.
class BackgroundBlurEventFilter final : public QObject {
public:
    AK_ALLOC_WITH_KMALLOC;

    BackgroundBlurEventFilter(Ladybird::BrowserWindow& window, BackgroundBlurModule& module)
        : QObject(&window)
        , m_window(window)
        , m_module(module)
    {
    }

protected:
    virtual bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == &m_window) {
            switch (event->type()) {
            case QEvent::Resize:
                m_module.chrome_changed();
                break;
            // A window's decorations, and so where its contents lie in its surface, are known once it shows.
            case QEvent::Show:
                m_module.window_shown();
                break;
            // Qt destroys the window's surface when the window hides, and makes a new one when its flags change.
            case QEvent::Hide:
            case QEvent::WinIdChange:
                m_module.surface_lost();
                break;
            case QEvent::WindowStateChange:
                m_module.chrome_changed();
                break;
            default:
                break;
            }
            return false;
        }

        if (watched == m_window.windowHandle()) {
            if (event->type() == QEvent::PlatformSurface
                && static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed)
                m_module.surface_lost();
            return false;
        }

        // A page moved, or came or went, and the chrome around it changed shape.
        switch (event->type()) {
        case QEvent::Move:
        case QEvent::Resize:
        case QEvent::Show:
        case QEvent::Hide:
            m_module.chrome_changed();
            break;
        default:
            break;
        }
        return false;
    }

private:
    Ladybird::BrowserWindow& m_window;
    BackgroundBlurModule& m_module;
};

// Before the slider, the settings kept a strength by name, which carries over until the slider moves.
static StringView see_through_from_legacy_strength()
{
    if (auto strength = WindowHost::stored_module_option(BACKGROUND_BLUR_MODULE_ID, LEGACY_STRENGTH_OPTION); strength.has_value())
        return see_through_for_legacy_strength(*strength);
    return DEFAULT_SEE_THROUGH_TEXT;
}

static constexpr Array<ModuleOption, 1> OPTIONS { {
    { .id = SEE_THROUGH_OPTION, .label = "See-through"sv, .description = "How much of the blurred desktop shows through the tab strip, toolbar and sidebar. Text and icons fade a little with them."sv, .kind = ModuleOption::Kind::Slider, .default_value = DEFAULT_SEE_THROUGH_TEXT, .minimum = MINIMUM_SEE_THROUGH, .maximum = MAXIMUM_SEE_THROUGH, .step = 5, .unit = "%"sv, .fallback_value = see_through_from_legacy_strength },
} };

ModuleInfo BackgroundBlurModule::module_info()
{
    return {
        .id = MODULE_ID,
        .name = "Background Blur"sv,
        .description = "Make the tab strip, toolbar and sidebar see-through, with the desktop blurred behind them. On macOS, it applies to windows you open after turning it on, and not while Reduce Transparency is on. On Linux, it needs a Wayland compositor that supports background effects (ext-background-effect-v1), such as Hyprland. Elsewhere the chrome stays solid."sv,
        .enabled_by_default = false,
        .options = OPTIONS.span(),
    };
}

void BackgroundBlurModule::register_actions(ModuleRegistry&)
{
}

BackgroundBlurModule::BackgroundBlurModule(Ladybird::BrowserWindow& window)
    : m_window(window)
{
    // NB: The window is still being made when its modules are, and decides whether its surface has alpha after them.
    QTimer::singleShot(0, &m_window, [this] { update_state(); });
}

BackgroundBlurModule::~BackgroundBlurModule()
{
    if (m_capabilities_observer != 0)
        remove_platform_blur_observer(m_capabilities_observer);
    // NB: The window is going away too, so it doesn't repaint.
    uninstall(RepaintWindow::No);
    delete m_event_filter.data();
}

void BackgroundBlurModule::on_enabled_changed(bool)
{
    update_state();
}

void BackgroundBlurModule::on_settings_changed()
{
    update_state();
}

void BackgroundBlurModule::on_chrome_style_changed()
{
    // The interface theme may have turned increased contrast on or off.
    update_state();
}

void BackgroundBlurModule::on_active_tab_changed(Ladybird::Tab*)
{
    chrome_changed();
}

bool BackgroundBlurModule::wants_translucent_window()
{
    return ModuleRegistry::the().is_enabled(MODULE_ID) && platform_can_blur();
}

bool BackgroundBlurModule::decorations_are_in_surface() const
{
#if defined(AK_OS_MACOS)
    // NB: The window's contents fill its whole frame on macOS, title bar included.
    return false;
#else
    // NB: Without a frame of our own, and with a compositor that draws no frame either, Qt draws its own frame into the
    //     window's surface, and the window's contents lie inset in it. Such compositors don't blur, but a compositor
    //     that blurs and draws no frame would get the blur in the wrong place, so the chrome stays solid there.
    if (m_window.windowFlags().testFlag(Qt::FramelessWindowHint))
        return false;
    auto* window_handle = m_window.windowHandle();
    return window_handle && !window_handle->frameMargins().isNull();
#endif
}

void BackgroundBlurModule::update_state()
{
    auto enabled = ModuleRegistry::the().is_enabled(MODULE_ID);

    // NB: On Wayland, the compositor is asked for its globals only once someone wants the blur.
    auto can_blur = enabled && platform_can_blur();
    if (enabled && m_capabilities_observer == 0)
        m_capabilities_observer = on_platform_blur_changed([this] { update_state(); });

    if (enabled && !m_event_filter) {
        auto* filter = new BackgroundBlurEventFilter(m_window, *this);
        m_event_filter = filter;
        m_window.installEventFilter(filter);
        watch_native_window();
    } else if (!enabled && m_event_filter) {
        delete m_event_filter.data();
        m_event_filter = nullptr;
    }

    m_chrome_opacity = chrome_opacity_for_see_through(WindowHost::module_option(MODULE_ID, SEE_THROUGH_OPTION));

    auto blurs = should_blur({
        .module_enabled = enabled,
        .window_is_translucent = m_window.testAttribute(Qt::WA_TranslucentBackground),
        .compositor_blurs = can_blur,
        .increased_contrast = Ladybird::Theme::has_increased_contrast(),
        .decorations_in_surface = decorations_are_in_surface(),
    });
    if (blurs)
        install();
    else
        uninstall();
}

void BackgroundBlurModule::install()
{
    if (!m_blur)
        m_blur = WindowBlur::create(m_window);
    update_layers();
}

static bool is_in_page(QWidget const& widget)
{
    for (auto const* ancestor = &widget; ancestor; ancestor = ancestor->parentWidget()) {
        if (dynamic_cast<Ladybird::WebContentView const*>(ancestor))
            return true;
    }
    return false;
}

void BackgroundBlurModule::update_layers()
{
    if (!m_blur)
        return;

    // The window, and each of its children that Qt gave a native view of its own.
    Vector<QWidget*> hosts;
    hosts.append(&m_window);
    for (auto* widget : m_window.findChildren<QWidget*>()) {
        if (widget->isWindow() || widget->window() != &m_window || !widget->internalWinId())
            continue;
        if (dynamic_cast<ChromeFadeLayer*>(widget) || is_in_page(*widget))
            continue;
        hosts.append(widget);
    }

    // A host can leave the window, such as a view that moves to another one, and its layer goes with it.
    m_layers.remove_all_matching([&](auto const& layer) {
        if (!layer)
            return true;
        if (hosts.contains_slow(layer->parentWidget()))
            return false;
        m_translucent_hosts.remove_all_matching([&](auto const& host) { return host == layer->parentWidget(); });
        delete layer.data();
        return true;
    });
    for (auto* host : hosts) {
        auto has_layer = false;
        for (auto const& layer : m_layers)
            has_layer |= layer->parentWidget() == host;
        if (!has_layer) {
            if (host != &m_window && !host->testAttribute(Qt::WA_TranslucentBackground)) {
                // NB: A native view without alpha would stay solid however its pixels are faded.
                host->setAttribute(Qt::WA_TranslucentBackground);
                m_translucent_hosts.append(host);
            }
            make_native_view_see_through(*host);

            auto* layer = new ChromeFadeLayer(*this, m_window, *host);
            layer->show();
            m_layers.append(layer);
        }
    }

    // NB: The chrome makes and raises children of its own as it goes, such as the toolbar's row, so each layer goes
    //     back over them. What floats over the page, such as Glance, lies outside the chrome and stays solid anyway.
    for (auto& layer : m_layers) {
        layer->raise();
        layer->update();
    }
}

void BackgroundBlurModule::uninstall(RepaintWindow repaint_window)
{
    if (!m_blur)
        return;

    for (auto& layer : m_layers)
        delete layer.data();
    m_layers.clear();
    for (auto& host : m_translucent_hosts) {
        if (host)
            host->setAttribute(Qt::WA_TranslucentBackground, false);
    }
    m_translucent_hosts.clear();

    // Without its effect object, the surface loses its blur on the next commit, which this repaint makes.
    m_blur = nullptr;
    if (repaint_window == RepaintWindow::Yes)
        m_window.update();
}

void BackgroundBlurModule::watch_native_window()
{
    auto* window_handle = m_window.windowHandle();
    if (m_event_filter && window_handle)
        window_handle->installEventFilter(m_event_filter);
}

void BackgroundBlurModule::window_shown()
{
    watch_native_window();
    update_state();
}

void BackgroundBlurModule::chrome_changed()
{
    // NB: Qt can give a child a native view of its own at any time, as when something asks for its window id.
    update_layers();
}

void BackgroundBlurModule::surface_lost()
{
    if (m_blur)
        m_blur->surface_lost();
    watch_native_window();
    // NB: A new surface comes with new window flags, which may give the window a frame drawn into its surface.
    QTimer::singleShot(0, &m_window, [this] { update_state(); });
}

QRegion BackgroundBlurModule::chrome_region()
{
    QRegion chrome(m_window.rect());
    // Outside the rounded corners of a window that draws its own frame, there is nothing to blur behind.
    if (auto mask = m_window.mask(); !mask.isEmpty())
        chrome &= mask;

    for (auto* view : m_window.findChildren<Ladybird::WebContentView*>()) {
        if (view->window() != &m_window || !view->isVisible())
            continue;
        chrome -= QRect(view->mapTo(&m_window, QPoint(0, 0)), view->size());
        // NB: Tabs make their pages as they first load, and Glance and Reader View have pages of their own, so every
        //     page met here is watched for moving. Installing a filter twice keeps a single copy of it.
        if (m_event_filter)
            view->installEventFilter(m_event_filter);
    }
    return chrome;
}

void BackgroundBlurModule::chrome_painted(QRegion const& chrome)
{
    if (m_blur)
        m_blur->set_region(chrome);
}

}
