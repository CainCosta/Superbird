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
#include <UI/Qt/Superbird/Modules/BackgroundBlur/WaylandBackgroundEffect.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/Theme.h>
#include <UI/Qt/WebContentView.h>

#include <QEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QTimer>
#include <QWidget>
#include <QWindow>

namespace Superbird {

using namespace BackgroundBlur;

// Lies over the whole window, above the chrome, and takes no input. As it paints, it fades what the chrome under it
// painted in the same frame, so the frame's chrome comes out equally see-through everywhere.
class ChromeFadeLayer final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    ChromeFadeLayer(BackgroundBlurModule& module, Ladybird::BrowserWindow& window)
        : QWidget(&window)
        , m_module(module)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setAutoFillBackground(false);
        setFocusPolicy(Qt::NoFocus);
        setGeometry(window.rect());
    }

protected:
    virtual void paintEvent(QPaintEvent* event) override
    {
        auto chrome = m_module.chrome_region();
        m_module.chrome_painted(chrome);

        QPainter painter(this);
        painter.setClipRegion(chrome & event->region());
        // NB: The window's surface holds premultiplied alpha, so this scales the color and alpha of every pixel alike.
        painter.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        painter.fillRect(rect(), QColor(0, 0, 0, m_module.chrome_opacity()));
    }

private:
    BackgroundBlurModule& m_module;
};

class BackgroundBlurEventFilter final : public QObject {
public:
    AK_ALLOC_WITH_KMALLOC;

    BackgroundBlurEventFilter(Ladybird::BrowserWindow& window, QWidget& layer, Function<void()> surface_lost)
        : QObject(&layer)
        , m_window(window)
        , m_layer(layer)
        , m_surface_lost(move(surface_lost))
    {
    }

protected:
    virtual bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == &m_window) {
            switch (event->type()) {
            case QEvent::Resize:
                m_layer.setGeometry(m_window.rect());
                break;
            case QEvent::Show:
                m_layer.raise();
                m_layer.update();
                break;
            // Qt destroys the window's surface when the window hides, and makes a new one when its flags change.
            case QEvent::Hide:
            case QEvent::WinIdChange:
                m_surface_lost();
                m_layer.update();
                break;
            case QEvent::WindowStateChange:
                m_layer.update();
                break;
            default:
                break;
            }
            return false;
        }

        // A page moved, or came or went, and the chrome around it changed shape.
        switch (event->type()) {
        case QEvent::Move:
        case QEvent::Resize:
        case QEvent::Show:
        case QEvent::Hide:
            m_layer.update();
            break;
        default:
            break;
        }
        return false;
    }

private:
    Ladybird::BrowserWindow& m_window;
    QWidget& m_layer;
    Function<void()> m_surface_lost;
};

static constexpr Array<ModuleChoice, 3> STRENGTH_CHOICES { {
    { .value = STRENGTH_SUBTLE, .label = "Subtle"sv },
    { .value = STRENGTH_MEDIUM, .label = "Medium"sv },
    { .value = STRENGTH_STRONG, .label = "Strong"sv },
} };

static constexpr Array<ModuleOption, 1> OPTIONS { {
    { .id = STRENGTH_OPTION, .label = "See-through"sv, .description = "How much of the blurred desktop shows through the tab strip, toolbar and sidebar."sv, .kind = ModuleOption::Kind::Choice, .default_value = DEFAULT_STRENGTH, .choices = STRENGTH_CHOICES.span() },
} };

ModuleInfo BackgroundBlurModule::module_info()
{
    return {
        .id = MODULE_ID,
        .name = "Background Blur"sv,
        .description = "Make the tab strip, toolbar and sidebar see-through, with the desktop blurred behind them. Needs a Wayland compositor that supports background effects (ext-background-effect-v1), such as Hyprland. Elsewhere the chrome stays solid."sv,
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
    if (m_capabilities_observer != 0) {
        if (auto* manager = WaylandBackgroundEffectManager::the())
            manager->remove_capabilities_observer(m_capabilities_observer);
    }
    // NB: The window is going away too, so it doesn't repaint.
    uninstall(RepaintWindow::No);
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

void BackgroundBlurModule::on_tab_added(Ladybird::Tab&)
{
    watch_views();
}

void BackgroundBlurModule::on_active_tab_changed(Ladybird::Tab*)
{
    if (m_layer)
        m_layer->update();
}

void BackgroundBlurModule::update_state()
{
    auto enabled = ModuleRegistry::the().is_enabled(MODULE_ID);

    // NB: The compositor is asked for its globals only once someone wants the blur.
    auto* manager = enabled ? WaylandBackgroundEffectManager::the() : nullptr;
    if (manager && m_capabilities_observer == 0)
        m_capabilities_observer = manager->on_capabilities_changed([this] { update_state(); });

    m_chrome_opacity = chrome_opacity_for_strength(WindowHost::module_option(MODULE_ID, STRENGTH_OPTION));

    auto blurs = should_blur({
        .module_enabled = enabled,
        .window_is_translucent = m_window.testAttribute(Qt::WA_TranslucentBackground),
        .compositor_blurs = manager && manager->can_blur(),
        .increased_contrast = Ladybird::Theme::has_increased_contrast(),
    });
    if (blurs)
        install();
    else
        uninstall();
}

void BackgroundBlurModule::install()
{
    if (m_layer) {
        m_layer->update();
        return;
    }

    m_blur = make<WaylandWindowBlur>();
    auto* layer = new ChromeFadeLayer(*this, m_window);
    m_layer = layer;
    auto* filter = new BackgroundBlurEventFilter(m_window, *layer, [this] { surface_lost(); });
    m_event_filter = filter;
    m_window.installEventFilter(filter);
    watch_views();

    layer->raise();
    layer->show();
}

void BackgroundBlurModule::uninstall(RepaintWindow repaint_window)
{
    if (!m_layer)
        return;

    // NB: The filter is the layer's child, and leaves every object it watches as it goes.
    delete m_layer.data();
    m_layer = nullptr;
    m_event_filter = nullptr;

    // Without its effect object, the surface loses its blur on the next commit, which this repaint makes.
    m_blur = nullptr;
    if (repaint_window == RepaintWindow::Yes)
        m_window.update();
}

void BackgroundBlurModule::watch_views()
{
    if (!m_event_filter)
        return;
    // NB: Installing a filter twice on one object keeps a single copy of it.
    m_window.for_each_tab([&](auto& tab) {
        tab.view().installEventFilter(m_event_filter);
    });
}

void BackgroundBlurModule::surface_lost()
{
    if (m_blur)
        m_blur->surface_lost();
}

QRegion BackgroundBlurModule::chrome_region() const
{
    QRegion chrome(m_window.rect());
    // Outside the rounded corners of a window that draws its own frame, there is nothing to blur behind.
    if (auto mask = m_window.mask(); !mask.isEmpty())
        chrome &= mask;

    for (auto* view : m_window.findChildren<Ladybird::WebContentView*>()) {
        if (view->window() != &m_window || !view->isVisible())
            continue;
        chrome -= QRect(view->mapTo(&m_window, QPoint(0, 0)), view->size());
    }
    return chrome;
}

void BackgroundBlurModule::chrome_painted(QRegion const& chrome)
{
    auto* window_handle = m_window.windowHandle();
    if (m_blur && window_handle)
        m_blur->set_region(*window_handle, chrome);
}

}
