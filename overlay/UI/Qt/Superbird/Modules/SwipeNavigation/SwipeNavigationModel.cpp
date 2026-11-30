/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/SwipeNavigation/SwipeNavigationModel.h>

#include <cmath>

namespace Superbird::SwipeNavigation {

void SwipeTracker::begin(bool can_go_back, bool can_go_forward)
{
    reset();
    m_can_go_back = can_go_back;
    m_can_go_forward = can_go_forward;
    m_state = can_go_back || can_go_forward ? State::Deciding : State::Ignored;
}

void SwipeTracker::reset()
{
    m_state = State::Idle;
    m_direction.clear();
    m_can_go_back = false;
    m_can_go_forward = false;
    m_page_declined_early = false;
    m_page_used_early = false;
    m_unanswered_steps = 0;
    m_settled_outcome.clear();
    m_total_dx = 0;
    m_total_dy = 0;
    m_recent.clear();
}

void SwipeTracker::move(double content_dx, double content_dy, double time_ms)
{
    if (m_state == State::Idle || m_state == State::Ignored || m_state == State::Settling || m_state == State::Ended)
        return;

    m_total_dx += content_dx;
    // Once the gesture is sideways, its steps reach the page without their drift up or down, which no longer counts.
    if (m_state == State::Deciding)
        m_total_dy += content_dy;

    m_recent.append({ time_ms, content_dx });
    while (!m_recent.is_empty() && m_recent.first().time_ms < time_ms - VELOCITY_WINDOW_MS)
        m_recent.remove(0);

    if (m_state == State::Deciding && std::hypot(m_total_dx, m_total_dy) >= AXIS_LOCK_DISTANCE)
        lock_axis();
}

void SwipeTracker::lock_axis()
{
    if (std::fabs(m_total_dx) < std::fabs(m_total_dy) * HORIZONTAL_DOMINANCE) {
        m_state = State::Ignored;
        return;
    }
    // Content moving right is a scroll toward the page's start, past which lies the page before.
    auto direction = m_total_dx > 0 ? Direction::Back : Direction::Forward;
    if ((direction == Direction::Back && !m_can_go_back) || (direction == Direction::Forward && !m_can_go_forward) || m_page_used_early) {
        m_state = State::Ignored;
        return;
    }
    m_direction = direction;
    m_state = m_page_declined_early ? State::Tracking : State::AwaitingPage;
}

void SwipeTracker::step_sent()
{
    if (m_state != State::Idle && m_state != State::Ended)
        ++m_unanswered_steps;
}

void SwipeTracker::page_answered(bool page_used_step)
{
    if (m_unanswered_steps > 0)
        --m_unanswered_steps;
    switch (m_state) {
    case State::Deciding:
        if (page_used_step)
            m_page_used_early = true;
        else
            m_page_declined_early = true;
        break;
    case State::AwaitingPage:
        m_state = page_used_step ? State::Ignored : State::Tracking;
        break;
    case State::Tracking:
        // The fingers came back far enough that the page scrolls by them.
        if (page_used_step)
            m_state = State::Ignored;
        break;
    case State::Settling:
        if (page_used_step) {
            m_state = State::Ended;
            m_settled_outcome = Outcome::Cancel;
        } else if (m_unanswered_steps == 0) {
            m_state = State::Ended;
            m_settled_outcome = Outcome::Navigate;
        }
        break;
    case State::Idle:
    case State::Ignored:
    case State::Ended:
        break;
    }
}

void SwipeTracker::page_dropped_step()
{
    if (m_unanswered_steps > 0)
        --m_unanswered_steps;
    if (m_state == State::Settling && m_unanswered_steps == 0) {
        m_state = State::Ended;
        m_settled_outcome = Outcome::Navigate;
    }
}

Optional<SwipeTracker::Outcome> SwipeTracker::take_settled_outcome()
{
    auto outcome = m_settled_outcome;
    m_settled_outcome.clear();
    return outcome;
}

SwipeTracker::Outcome SwipeTracker::answers_timed_out()
{
    if (m_state != State::Settling)
        return Outcome::None;
    m_state = State::Ended;
    return Outcome::Cancel;
}

double SwipeTracker::travel() const
{
    if (!m_direction.has_value())
        return 0;
    return *m_direction == Direction::Back ? m_total_dx : -m_total_dx;
}

double SwipeTracker::progress() const
{
    if (m_state != State::Tracking && m_state != State::Settling)
        return 0;
    return std::fmax(0, travel() / COMMIT_DISTANCE);
}

double SwipeTracker::velocity_toward_direction(double time_ms) const
{
    if (!m_direction.has_value())
        return 0;
    double distance = 0;
    for (auto const& sample : m_recent) {
        if (sample.time_ms >= time_ms - VELOCITY_WINDOW_MS)
            distance += sample.content_dx;
    }
    if (*m_direction == Direction::Forward)
        distance = -distance;
    return distance / VELOCITY_WINDOW_MS;
}

SwipeTracker::Outcome SwipeTracker::end(double time_ms)
{
    if (m_state != State::Tracking) {
        if (m_state != State::Idle)
            m_state = State::Ended;
        return Outcome::None;
    }
    auto progress = this->progress();
    auto navigates = progress >= 1 || (progress >= FLICK_MINIMUM_PROGRESS && velocity_toward_direction(time_ms) >= FLICK_VELOCITY);
    if (!navigates) {
        m_state = State::Ended;
        return Outcome::Cancel;
    }
    if (m_unanswered_steps > 0) {
        m_state = State::Settling;
        return Outcome::AwaitingAnswers;
    }
    m_state = State::Ended;
    return Outcome::Navigate;
}

}
