/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <UI/Qt/Superbird/Modules/BackgroundBlur/BackgroundBlurPlatform.h>

#include <QWidget>

#import <AppKit/AppKit.h>

namespace Superbird::BackgroundBlur {

struct BlurObserver {
    u64 id { 0 };
    Function<void()> callback;
};

static Vector<BlurObserver>& blur_observers()
{
    static Vector<BlurObserver> observers;
    return observers;
}

bool platform_can_blur()
{
    return !NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceTransparency;
}

static void notify_blur_observers()
{
    // NB: An observer can go away while we tell the others.
    Vector<u64> ids;
    for (auto const& observer : blur_observers())
        ids.append(observer.id);
    for (auto id : ids) {
        for (auto& observer : blur_observers()) {
            if (observer.id == id) {
                observer.callback();
                break;
            }
        }
    }
}

u64 on_platform_blur_changed(Function<void()> callback)
{
    static bool listening = false;
    if (!listening) {
        listening = true;
        [NSWorkspace.sharedWorkspace.notificationCenter addObserverForName:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification
                                                                    object:nil
                                                                     queue:NSOperationQueue.mainQueue
                                                                usingBlock:^(NSNotification*) {
                                                                    notify_blur_observers();
                                                                }];
    }
    static u64 next_id = 1;
    auto id = next_id++;
    blur_observers().append({ id, move(callback) });
    return id;
}

void remove_platform_blur_observer(u64 id)
{
    blur_observers().remove_all_matching([id](auto const& observer) { return observer.id == id; });
}

void make_native_view_see_through(QWidget& widget)
{
    auto* view = (__bridge NSView*)reinterpret_cast<void*>(widget.winId());
    if (!view)
        return;
    view.wantsLayer = YES;
    view.layer.opaque = NO;
}

// AppKit's vibrancy behind the window's content view, masked to the chrome. Qt draws the chrome see-through above it.
class MacWindowBlur final : public WindowBlur {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit MacWindowBlur(QWidget& window)
        : m_window(window)
    {
    }

    virtual ~MacWindowBlur() override
    {
        surface_lost();
    }

    virtual void set_region(QRegion const& region) override
    {
        auto* content_view = (__bridge NSView*)reinterpret_cast<void*>(m_window.winId());
        auto* frame_view = content_view.superview;
        if (!content_view.window || !frame_view)
            return;

        if (!m_effect_view || m_effect_view.superview != frame_view) {
            surface_lost();
            auto* effect_view = [[NSVisualEffectView alloc] initWithFrame:content_view.frame];
            effect_view.blendingMode = NSVisualEffectBlendingModeBehindWindow;
            // NB: Under the chrome's own fill, the window and sidebar materials are all but opaque. The HUD material
            //     lets the most of the desktop's color through, closest to Safari's sidebar. A window that isn't key
            //     would show no blur at all if it followed the window's state.
            effect_view.material = NSVisualEffectMaterialHUDWindow;
            effect_view.state = NSVisualEffectStateActive;
            effect_view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
            // NB: The content view fills the window's frame, so a view right below it shows only through what Qt
            //     leaves see-through.
            [frame_view addSubview:effect_view positioned:NSWindowBelow relativeTo:content_view];
            m_effect_view = effect_view;
            m_region = {};
        }

        if (!NSEqualRects(m_effect_view.frame, content_view.frame))
            m_effect_view.frame = content_view.frame;

        auto size = content_view.bounds.size;
        if (region == m_region && NSEqualSizes(size, m_mask_size))
            return;
        m_region = region;
        m_mask_size = size;

        // NB: The region is in Qt's coordinates, which start at the top left, as a flipped image's do.
        auto rects = Vector<NSRect> {};
        for (auto const& rect : region)
            rects.append(NSMakeRect(rect.x(), rect.y(), rect.width(), rect.height()));
        m_effect_view.maskImage = [NSImage imageWithSize:size
                                                 flipped:YES
                                          drawingHandler:^BOOL(NSRect) {
                                              [NSColor.blackColor setFill];
                                              for (auto const& rect : rects)
                                                  NSRectFill(rect);
                                              return YES;
                                          }];
    }

    virtual void surface_lost() override
    {
        [m_effect_view removeFromSuperview];
        m_effect_view = nil;
        m_region = {};
        m_mask_size = NSZeroSize;
    }

private:
    QWidget& m_window;
    NSVisualEffectView* m_effect_view { nil };
    QRegion m_region;
    NSSize m_mask_size { 0, 0 };
};

OwnPtr<WindowBlur> WindowBlur::create(QWidget& window)
{
    return make<MacWindowBlur>(window);
}

}
