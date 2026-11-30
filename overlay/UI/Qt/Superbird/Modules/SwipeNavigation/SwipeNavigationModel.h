/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/Types.h>
#include <AK/Vector.h>

namespace Superbird::SwipeNavigation {

enum class Direction : u8 {
    Back,
    Forward,
};

// How far the fingers travel sideways, in the scroll's points, to go back or forward on letting go.
inline constexpr double COMMIT_DISTANCE = 120;
// How far the fingers travel before the gesture counts as sideways or not.
inline constexpr double AXIS_LOCK_DISTANCE = 8;
// A gesture is sideways when it went this many times farther sideways than up or down by then.
inline constexpr double HORIZONTAL_DOMINANCE = 1.5;
// A quick flick goes back or forward from this much of the distance, if the fingers are still moving this fast (points
// per millisecond) as they lift.
inline constexpr double FLICK_MINIMUM_PROGRESS = 0.35;
inline constexpr double FLICK_VELOCITY = 0.6;
// How far back the fingers' speed is measured from, in milliseconds.
inline constexpr double VELOCITY_WINDOW_MS = 80;

// Follows a two-finger scroll gesture on a touchpad, and decides whether it is a swipe that goes back or forward.
// Pure, so it is unit-tested on its own; the module feeds it the gesture's scroll steps and the page's answers.
//
// A gesture is a swipe when it starts out sideways, there is a page to go to that way, and the page does not scroll by
// it (it has nothing to scroll sideways there, or is at its edge already). The page's answers come in a moment after
// the steps, so until the first answer the gesture waits. Once the page scrolls by any of it, or prevents it, the
// gesture is not a swipe, even if it later goes past the page's edge, as in Safari and Chrome.
//
// The fingers' travel is counted in the direction the page would scroll: content moving right (toward the page's start)
// goes back, content moving left goes forward. That's fingers to the right for back with natural scrolling.
class SwipeTracker {
public:
    enum class State : u8 {
        Idle,
        // The fingers haven't gone far enough to tell the gesture's axis.
        Deciding,
        // Sideways, and the page has yet to say whether it scrolls by it.
        AwaitingPage,
        // A swipe: progress follows the fingers until they lift.
        Tracking,
        // Not a swipe (the gesture was up or down, the page used it, or there's no page to go to), or a swipe that has
        // ended. Nothing more happens until the next gesture.
        Ignored,
        // The fingers lifted far or fast enough to navigate, but the page has yet to answer for some of the steps, any
        // of which may say it scrolled after all.
        Settling,
        Ended,
    };

    enum class Outcome : u8 {
        // The gesture was no swipe.
        None,
        // Go back or forward.
        Navigate,
        // A swipe that didn't go far or fast enough.
        Cancel,
        // Navigate once the page has answered for every step without using one (see settled_outcome()).
        AwaitingAnswers,
    };

    // Fingers touched down. Navigation happens only toward a page that's there.
    void begin(bool can_go_back, bool can_go_forward);
    // The fingers moved the content by this much, right and down positive (Qt's pixel delta), at this time.
    void move(double content_dx, double content_dy, double time_ms);
    // A sideways-only step of this gesture went to the page, which will answer for it.
    void step_sent();
    // The page's answer for a sideways-only step of this gesture: whether it scrolled by it, or prevented it.
    void page_answered(bool page_used_step);
    // The page dropped a sideways-only step (it was between documents, say), which says nothing about its edge.
    void page_dropped_step();
    // How a gesture that ended awaiting answers came out, once it has: Navigate when the last answer said the page
    // used none of it, Cancel when one said it did. Empty until then, and once taken.
    Optional<Outcome> take_settled_outcome();
    // The page never answered for some steps while the gesture was settling. A step it doesn't answer for is one that
    // a scroller took without asking the page, so the swipe doesn't go.
    Outcome answers_timed_out();
    // The fingers lifted.
    Outcome end(double time_ms);
    // Forget the gesture, as if it never started.
    void reset();

    State state() const { return m_state; }
    Optional<Direction> direction() const { return m_direction; }
    // How far along the swipe is: 0 at the start, 1 or more where letting go navigates. 0 if it's no swipe.
    double progress() const;
    // Whether the indicator shows: a swipe is going, and has gone some way.
    bool is_swiping() const { return (m_state == State::Tracking || m_state == State::Settling) && progress() > 0; }
    // While a sideways gesture may be a swipe, its steps go to the page sideways only, so that a bit of the fingers'
    // drift up or down does not scroll the page and count as the page using the gesture.
    bool keeps_steps_sideways() const { return m_state == State::AwaitingPage || m_state == State::Tracking; }
    // The fingers' speed toward the swipe's direction as of this time, in points per millisecond.
    double velocity_toward_direction(double time_ms) const;

private:
    void lock_axis();
    double travel() const;

    struct Sample {
        double time_ms { 0 };
        double content_dx { 0 };
    };

    State m_state { State::Idle };
    Optional<Direction> m_direction;
    bool m_can_go_back { false };
    bool m_can_go_forward { false };
    // The page answered before the axis was decided.
    bool m_page_declined_early { false };
    bool m_page_used_early { false };
    int m_unanswered_steps { 0 };
    Optional<Outcome> m_settled_outcome;
    double m_total_dx { 0 };
    double m_total_dy { 0 };
    Vector<Sample, 8> m_recent;
};

}
