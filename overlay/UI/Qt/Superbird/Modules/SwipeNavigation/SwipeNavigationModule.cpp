/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWebCommon/Page/EventResult.h>
#include <LibWebCommon/Page/InputEvent.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Motion.h>
#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Modules/SwipeNavigation/SwipeNavigationModule.h>
#include <UI/Qt/Superbird/Modules/SwipeNavigation/SwipeNavigationPlatform.h>
#include <UI/Qt/SystemAppearance.h>
#include <UI/Qt/Theme.h>
#include <UI/Qt/WebContentView.h>

#include <QApplication>
#include <QEvent>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QVariantAnimation>
#include <QWheelEvent>
#include <QWidget>

namespace Superbird {

static constexpr int SETTLE_TIMEOUT_MS = 300;
// How long after a swipe navigates a new scroll counts as the tail of that swipe, not fingers.
static constexpr double NAVIGATION_TAIL_MS = 500;

using SwipeNavigation::Direction;
using SwipeNavigation::SwipeTracker;

// The arrow that slides in from the side of the page while a swipe goes, as a window of its own, since nothing painted
// inside the browser window can cover the page's native view.
class SwipeIndicator final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    static constexpr int DIAMETER = 44;
    // Room around the circle for its shadow.
    static constexpr int MARGIN = 8;
    static constexpr int SIZE = DIAMETER + 2 * MARGIN;
    // How far in from the page's edge the circle comes, once letting go navigates.
    static constexpr int INSET = 18;

    SwipeIndicator()
        : QWidget(nullptr, Qt::ToolTip | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint | Qt::WindowTransparentForInput)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFixedSize(SIZE, SIZE);

        m_animation = new QVariantAnimation(this);
        QObject::connect(m_animation, &QVariantAnimation::valueChanged, this, [this](QVariant const& value) {
            // NB: Setting the next run's values reports them as of where the last run ended.
            if (m_animation->state() != QAbstractAnimation::Running)
                return;
            if (m_leaving)
                m_opacity = value.toReal();
            else
                m_shown_progress = value.toReal();
            place();
        });
        QObject::connect(m_animation, &QVariantAnimation::finished, this, [this] { hide(); });
    }

    // Follows the fingers: 0 is out of sight beyond the page's edge, 1 is fully in and armed.
    void show_swipe(Ladybird::WebContentView& view, Direction direction, double progress)
    {
        m_animation->stop();
        m_leaving = false;
        m_view = &view;
        if (direction != m_direction) {
            m_direction = direction;
            update();
        }
        set_armed(progress >= 1);
        m_shown_progress = progress;
        m_opacity = qBound(0.0, progress * 2, 1.0);
        place();
    }

    // The swipe went back or forward: the armed arrow fades where it is.
    void finish()
    {
        if (!isVisible())
            return;
        m_leaving = true;
        animate(m_opacity, 0);
    }

    // The swipe didn't go far enough: the arrow slides back out of sight.
    void retreat()
    {
        if (!isVisible() || m_leaving || m_animation->state() == QAbstractAnimation::Running)
            return;
        set_armed(false);
        animate(m_shown_progress, 0);
    }

private:
    void set_armed(bool armed)
    {
        if (armed == m_armed)
            return;
        m_armed = armed;
        update();
    }

    void animate(qreal from, qreal to)
    {
        m_animation->stop();
        if (Ladybird::SystemAppearance::prefers_reduced_motion()) {
            hide();
            return;
        }
        m_animation->setDuration(Ladybird::Motion::BASE);
        m_animation->setEasingCurve(Ladybird::Motion::exit_easing());
        m_animation->setStartValue(from);
        m_animation->setEndValue(to);
        m_animation->start();
    }

    void place()
    {
        if (!m_view || !m_view->isVisible()) {
            hide();
            return;
        }
        auto page = QRect(m_view->mapToGlobal(QPoint(0, 0)), m_view->size());
        auto reach = static_cast<qreal>(DIAMETER + INSET);
        auto eased = Ladybird::Motion::enter_easing().valueForProgress(qBound(0.0, m_shown_progress, 1.0));
        // The system asks for less motion: the arrow fades in where it ends up, rather than slide in.
        auto offset = static_cast<int>(Ladybird::SystemAppearance::prefers_reduced_motion() ? reach : reach * eased);
        auto x = m_direction == Direction::Back
            ? page.left() - DIAMETER + offset - MARGIN
            : page.right() + 1 - offset - MARGIN;
        auto y = page.center().y() - SIZE / 2;

        // NB: The arrow's window is clipped to the page, so it never shows over the sidebar or past the window's edge.
        auto visible = QRect(QPoint(x, y), QSize(SIZE, SIZE)).intersected(page);
        if (visible.isEmpty() || m_opacity <= 0) {
            hide();
            return;
        }
        move(x, y);
        setMask(QRegion(visible.translated(-x, -y)));
        setWindowOpacity(m_opacity);
        if (!isVisible()) {
            // NB: A window shown again can present what it last painted, such as the armed arrow of the last swipe.
            show();
            repaint();
        }
        raise();
    }

    virtual void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        auto const& panel = Ladybird::Theme::panel();
        auto accent = Ladybird::Theme::accent_fill();
        QRectF circle(MARGIN, MARGIN, DIAMETER, DIAMETER);

        // A soft shadow under the circle.
        for (int ring = 0; ring < 4; ++ring) {
            QColor shadow(0, 0, 0, Ladybird::Theme::is_dark() ? 34 - ring * 8 : 20 - ring * 5);
            painter.setPen(Qt::NoPen);
            painter.setBrush(shadow);
            painter.drawEllipse(circle.adjusted(-ring - 1, -ring + 1, ring + 1, ring + 3));
        }

        painter.setBrush(m_armed ? accent : panel.surface);
        painter.setPen(m_armed ? Qt::NoPen : QPen(panel.edge, 1));
        painter.drawEllipse(circle.adjusted(0.5, 0.5, -0.5, -0.5));

        // An arrow pointing the way the swipe goes.
        auto arrow_color = m_armed ? QColor(Qt::white) : panel.body;
        QPen pen(arrow_color, 2.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        auto center = circle.center();
        qreal half = 8;
        qreal head = 6;
        qreal sign = m_direction == Direction::Back ? -1 : 1;
        QPainterPath arrow;
        arrow.moveTo(center.x() - sign * half, center.y());
        arrow.lineTo(center.x() + sign * half, center.y());
        arrow.moveTo(center.x() + sign * half - sign * head, center.y() - head);
        arrow.lineTo(center.x() + sign * half, center.y());
        arrow.lineTo(center.x() + sign * half - sign * head, center.y() + head);
        painter.drawPath(arrow);
    }

    QPointer<Ladybird::WebContentView> m_view;
    Direction m_direction { Direction::Back };
    qreal m_shown_progress { 0 };
    qreal m_opacity { 0 };
    bool m_armed { false };
    bool m_leaving { false };
    QVariantAnimation* m_animation { nullptr };
};

namespace {

// Sees the scrolls and gestures over the pages in the module's window before the pages do.
class SwipeEventFilter final : public QObject {
public:
    SwipeEventFilter(QObject* parent, Ladybird::BrowserWindow& window, SwipeNavigationModule& module)
        : QObject(parent)
        , m_window(&window)
        , m_module(module)
    {
    }

private:
    virtual bool eventFilter(QObject* watched, QEvent* event) override
    {
        auto type = event->type();
        if (type != QEvent::Wheel && type != QEvent::NativeGesture)
            return false;
        auto* view = qobject_cast<Ladybird::WebContentView*>(watched);
        if (!view || !m_window || view->window() != m_window)
            return false;
        if (type == QEvent::Wheel)
            return m_module.handle_wheel_event(*view, *static_cast<QWheelEvent*>(event));
        return m_module.handle_native_gesture_event(*view, *static_cast<QNativeGestureEvent const*>(event));
    }

    QPointer<QWidget> m_window;
    SwipeNavigationModule& m_module;
};

}

ModuleInfo SwipeNavigationModule::module_info()
{
    return {
        .id = MODULE_ID,
        .name = "Swipe Navigation"sv,
        .description = "Swipe sideways on the trackpad to go back or forward, the way System Settings > Trackpad > More Gestures > Swipe between pages is set: with two fingers, three, or either."sv,
        .enabled_by_default = true,
    };
}

void SwipeNavigationModule::register_actions(ModuleRegistry&)
{
}

SwipeNavigationModule::SwipeNavigationModule(Ladybird::BrowserWindow& window)
    : m_window(window)
{
    if (is_enabled())
        install();
}

SwipeNavigationModule::~SwipeNavigationModule()
{
    uninstall();
}

bool SwipeNavigationModule::is_enabled() const
{
    return ModuleRegistry::the().is_enabled(MODULE_ID);
}

void SwipeNavigationModule::on_enabled_changed(bool enabled)
{
    if (enabled)
        install();
    else
        uninstall();
}

void SwipeNavigationModule::on_chrome_style_changed()
{
    if (m_indicator)
        m_indicator->update();
}

void SwipeNavigationModule::install()
{
    if (m_event_filter)
        return;
    m_event_filter = new SwipeEventFilter(&m_window, m_window, *this);
    qApp->installEventFilter(m_event_filter);
    m_settle_timer = new QTimer(m_event_filter);
    m_settle_timer->setSingleShot(true);
    m_settle_timer->setInterval(SETTLE_TIMEOUT_MS);
    QObject::connect(m_settle_timer, &QTimer::timeout, m_event_filter, [this] { finish_gesture(m_tracker.answers_timed_out()); });
}

void SwipeNavigationModule::uninstall()
{
    if (m_event_filter) {
        qApp->removeEventFilter(m_event_filter);
        delete m_event_filter.data();
    }
    // NB: A tab that moved to another window is that window's to listen to now.
    for (auto const& view : m_listened_views) {
        if (view && view->window() == &m_window)
            view->on_finish_handling_mouse_event = nullptr;
    }
    m_listened_views.clear();
    m_tracker.reset();
    m_gesture_view = nullptr;
    if (m_indicator)
        delete m_indicator.data();
}

void SwipeNavigationModule::listen_to_page_answers(Ladybird::WebContentView& view)
{
    // NB: A tab can move to another window, whose module then listens to its page instead. So this listens afresh at
    //     the start of each gesture, and a listener that outlives its module does nothing.
    view.on_finish_handling_mouse_event = [filter = QPointer<QObject> { m_event_filter }, this, view = QPointer { &view }](Web::MouseEvent const& event, Web::EventResult result) {
        if (!filter || !view)
            return;
        page_answered(*view, event, result);
    };
    m_listened_views.remove_all_matching([](auto const& listened) { return !listened; });
    if (!m_listened_views.contains_slow(QPointer { &view }))
        m_listened_views.append(&view);
}

void SwipeNavigationModule::begin_gesture(Ladybird::WebContentView& view)
{
    // Fingers that touch down again before the last swipe settled take it back.
    if (m_tracker.state() == SwipeTracker::State::Settling)
        finish_gesture(SwipeTracker::Outcome::Cancel);
    m_gesture_view = &view;
    // NB: Each gesture gets an arrow window of its own. A translucent window shown again on macOS can present what it
    //     last showed (the last swipe's armed arrow, pointing the other way) rather than what it paints now.
    if (m_indicator) {
        m_indicator->hide();
        m_indicator->deleteLater();
        m_indicator = nullptr;
    }
    listen_to_page_answers(view);
    m_tracker.begin(view.can_navigate_back(), view.can_navigate_forward());
}

void SwipeNavigationModule::page_answered(Ladybird::WebContentView const& view, Web::MouseEvent const& event, Web::EventResult result)
{
    if (&view != m_gesture_view.data() || event.type != Web::MouseEvent::Type::MouseWheel)
        return;
    // Only a step that goes sideways and nowhere else says whether the page scrolls sideways: a step with any drift up or
    // down may have scrolled the page down, which says nothing about its edge.
    if (event.scroll_gesture_phase != Web::ScrollGesturePhase::Ongoing || event.wheel_delta_x == 0 || event.wheel_delta_y != 0)
        return;
    if (result == Web::EventResult::Dropped)
        m_tracker.page_dropped_step();
    else
        m_tracker.page_answered(result == Web::EventResult::Handled || result == Web::EventResult::Cancelled);
    if (auto outcome = m_tracker.take_settled_outcome(); outcome.has_value()) {
        finish_gesture(*outcome);
        return;
    }
    update_indicator();
}

void SwipeNavigationModule::count_step_sent(QWheelEvent const& event, bool sent_sideways_only)
{
    // The view sends the page the steps that move it, and the page answers for each that goes sideways only.
    if (event.pixelDelta().x() == 0 || (!sent_sideways_only && event.pixelDelta().y() != 0))
        return;
    m_tracker.step_sent();
}

void SwipeNavigationModule::finish_gesture(SwipeTracker::Outcome outcome)
{
    if (m_settle_timer)
        m_settle_timer->stop();
    auto direction = m_tracker.direction();
    if (outcome == SwipeTracker::Outcome::AwaitingAnswers) {
        // The swipe's last steps are still on their way to the page, and any of them may say it scrolled after all.
        if (m_settle_timer)
            m_settle_timer->start();
        return;
    }
    if (outcome == SwipeTracker::Outcome::Navigate && direction.has_value() && m_gesture_view) {
        m_last_navigation_time_ms = m_last_lift_time_ms;
        navigate(*m_gesture_view, *direction);
    } else if (m_indicator) {
        m_indicator->retreat();
    }
    m_gesture_view = nullptr;
}

bool SwipeNavigationModule::send_step_sideways_only(Ladybird::WebContentView& view, QWheelEvent const& event)
{
    auto pixel_delta = event.pixelDelta();
    auto angle_delta = event.angleDelta();
    if (pixel_delta.y() == 0 && angle_delta.y() == 0)
        return false;
    QWheelEvent sideways(event.position(), event.globalPosition(), QPoint(pixel_delta.x(), 0), QPoint(angle_delta.x(), 0), event.buttons(), event.modifiers(), event.phase(), event.inverted(), event.source(), event.pointingDevice());
    sideways.setTimestamp(event.timestamp());
    m_sending_step = true;
    QCoreApplication::sendEvent(&view, &sideways);
    m_sending_step = false;
    return true;
}

bool SwipeNavigationModule::handle_wheel_event(Ladybird::WebContentView& view, QWheelEvent& event)
{
    if (m_sending_step)
        return false;

    auto time_ms = static_cast<double>(event.timestamp());
    switch (event.phase()) {
    case Qt::ScrollBegin: {
        // NB: The lift of a swipe that is still settling stays as it is, as the momentum after it begins no gesture.
        auto is_settling = m_tracker.state() == SwipeTracker::State::Settling;
        auto has_modifiers = event.modifiers().testAnyFlags(Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
        // Momentum that Qt reports as a scroll of its own, or the tail of the swipe that just navigated, isn't fingers.
        auto follows_navigation = m_last_navigation_time_ms >= 0 && time_ms - m_last_navigation_time_ms < NAVIGATION_TAIL_MS;
        if (has_modifiers || SwipeNavigation::current_scroll_event_is_momentum() || follows_navigation || !SwipeNavigation::system_swipes_between_pages_with_scrolls()) {
            if (!is_settling)
                m_tracker.reset();
            break;
        }
        begin_gesture(view);
        if (!event.pixelDelta().isNull()) {
            m_tracker.move(event.pixelDelta().x(), event.pixelDelta().y(), time_ms);
            count_step_sent(event, false);
        }
        break;
    }
    case Qt::ScrollUpdate: {
        if (&view != m_gesture_view.data())
            break;
        m_tracker.move(event.pixelDelta().x(), event.pixelDelta().y(), time_ms);
        update_indicator();
        if (m_tracker.keeps_steps_sideways()) {
            auto sent_sideways_only = send_step_sideways_only(view, event);
            count_step_sent(event, sent_sideways_only);
            return sent_sideways_only;
        }
        count_step_sent(event, false);
        break;
    }
    case Qt::ScrollEnd: {
        if (&view != m_gesture_view.data())
            break;
        if (m_tracker.state() == SwipeTracker::State::Settling)
            break;
        m_last_lift_time_ms = time_ms;
        finish_gesture(m_tracker.end(time_ms));
        break;
    }
    case Qt::ScrollMomentum:
    case Qt::NoScrollPhase:
        break;
    }
    return false;
}

bool SwipeNavigationModule::handle_native_gesture_event(Ladybird::WebContentView& view, QNativeGestureEvent const& event)
{
    if (event.gestureType() != Qt::SwipeNativeGesture)
        return false;
    // NB: AppKit reports a three-finger swipe only when System Settings says swipes go between pages with three fingers.
    //     Qt gives its way as an angle: 180 degrees for a swipe toward the right (back), 0 toward the left (forward).
    auto angle = event.value();
    if (qFuzzyCompare(angle, 180.0) && view.can_navigate_back()) {
        view.traverse_the_history_by_delta(-1);
        return true;
    }
    if (qFuzzyIsNull(angle) && view.can_navigate_forward()) {
        view.traverse_the_history_by_delta(1);
        return true;
    }
    return false;
}

void SwipeNavigationModule::navigate(Ladybird::WebContentView& view, Direction direction)
{
    if (m_indicator)
        m_indicator->finish();
    view.traverse_the_history_by_delta(direction == Direction::Back ? -1 : 1);
}

void SwipeNavigationModule::update_indicator()
{
    if (!m_gesture_view || !m_tracker.direction().has_value())
        return;
    if (m_tracker.state() == SwipeTracker::State::Ignored) {
        if (m_indicator)
            m_indicator->retreat();
        return;
    }
    if (!m_tracker.is_swiping()) {
        if (m_indicator && m_indicator->isVisible())
            m_indicator->show_swipe(*m_gesture_view, *m_tracker.direction(), 0);
        return;
    }
    if (!m_indicator)
        m_indicator = new SwipeIndicator;
    m_indicator->show_swipe(*m_gesture_view, *m_tracker.direction(), m_tracker.progress());
}

}
