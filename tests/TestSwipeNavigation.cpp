/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/SwipeNavigation/SwipeNavigationModel.h>

#include <cstdio>
#include <cstdlib>

using namespace Superbird::SwipeNavigation;
using State = SwipeTracker::State;
using Outcome = SwipeTracker::Outcome;

#define EXPECT(cond)                                                               \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::fprintf(stderr, "FAIL at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                          \
        }                                                                          \
    } while (0)

// Moves the content sideways in steps of `step` points, 16 ms apart, starting at `time`. Returns the time after.
static double slide(SwipeTracker& tracker, double step, int steps, double time = 0, double drift = 0)
{
    for (int i = 0; i < steps; ++i) {
        time += 16;
        tracker.move(step, drift, time);
    }
    return time;
}

static void test_swipe_right_past_the_distance_goes_back()
{
    SwipeTracker tracker;
    tracker.begin(true, false);
    EXPECT(tracker.state() == State::Deciding);
    auto time = slide(tracker, 5, 2);
    EXPECT(tracker.state() == State::AwaitingPage);
    EXPECT(tracker.direction() == Direction::Back);
    EXPECT(tracker.keeps_steps_sideways());
    // Nothing shows until the page says it doesn't scroll by the gesture.
    EXPECT(!tracker.is_swiping());
    tracker.page_answered(false);
    EXPECT(tracker.state() == State::Tracking);
    EXPECT(tracker.is_swiping());
    time = slide(tracker, 10, 12, time);
    EXPECT(tracker.progress() >= 1);
    // The fingers rest a moment, then lift.
    EXPECT(tracker.end(time + 200) == Outcome::Navigate);
    EXPECT(tracker.state() == State::Ended);
    EXPECT(tracker.progress() == 0);
}

static void test_swipe_left_goes_forward()
{
    SwipeTracker tracker;
    tracker.begin(true, true);
    tracker.page_answered(false);
    auto time = slide(tracker, -10, 14);
    EXPECT(tracker.direction() == Direction::Forward);
    EXPECT(tracker.state() == State::Tracking);
    EXPECT(tracker.progress() > 1);
    EXPECT(tracker.end(time + 200) == Outcome::Navigate);
}

static void test_short_slow_swipe_cancels()
{
    SwipeTracker tracker;
    tracker.begin(true, false);
    tracker.page_answered(false);
    auto time = slide(tracker, 2, 20);
    EXPECT(tracker.is_swiping());
    EXPECT(tracker.progress() < FLICK_MINIMUM_PROGRESS);
    EXPECT(tracker.end(time) == Outcome::Cancel);
}

static void test_flick_commits_early()
{
    SwipeTracker tracker;
    tracker.begin(true, false);
    tracker.page_answered(false);
    // Half the distance, quickly: 15 points every 16 ms is about 0.9 points per millisecond.
    auto time = slide(tracker, 15, 4);
    EXPECT(tracker.progress() < 1);
    EXPECT(tracker.progress() >= FLICK_MINIMUM_PROGRESS);
    EXPECT(tracker.end(time + 4) == Outcome::Navigate);

    // The same distance, but the fingers stopped before lifting.
    tracker.begin(true, false);
    tracker.page_answered(false);
    time = slide(tracker, 15, 4);
    EXPECT(tracker.end(time + 300) == Outcome::Cancel);
}

static void test_coming_back_cancels()
{
    SwipeTracker tracker;
    tracker.begin(true, false);
    tracker.page_answered(false);
    auto time = slide(tracker, 10, 14);
    EXPECT(tracker.progress() >= 1);
    time = slide(tracker, -10, 14, time);
    EXPECT(tracker.progress() == 0);
    EXPECT(!tracker.is_swiping());
    EXPECT(tracker.end(time) == Outcome::Cancel);
}

static void test_page_that_scrolls_sideways_keeps_the_gesture()
{
    SwipeTracker tracker;
    tracker.begin(true, true);
    slide(tracker, 5, 3);
    EXPECT(tracker.state() == State::AwaitingPage);
    tracker.page_answered(true);
    EXPECT(tracker.state() == State::Ignored);
    EXPECT(!tracker.keeps_steps_sideways());
    // Even once the page reaches its edge.
    tracker.page_answered(false);
    auto time = slide(tracker, 10, 20);
    EXPECT(tracker.state() == State::Ignored);
    EXPECT(tracker.end(time) == Outcome::None);

    // The page answered before the axis was decided.
    tracker.begin(true, true);
    tracker.page_answered(true);
    slide(tracker, 5, 3);
    EXPECT(tracker.state() == State::Ignored);
}

static void test_page_scrolling_later_stops_the_swipe()
{
    SwipeTracker tracker;
    tracker.begin(true, true);
    tracker.page_answered(false);
    auto time = slide(tracker, 10, 6);
    EXPECT(tracker.is_swiping());
    tracker.page_answered(true);
    EXPECT(!tracker.is_swiping());
    EXPECT(tracker.end(time) == Outcome::None);
}

static void test_vertical_scroll_is_no_swipe()
{
    SwipeTracker tracker;
    tracker.begin(true, true);
    tracker.move(1, 6, 16);
    tracker.move(1, 6, 32);
    EXPECT(tracker.state() == State::Ignored);
    EXPECT(!tracker.keeps_steps_sideways());
    tracker.page_answered(false);
    EXPECT(tracker.state() == State::Ignored);

    // Diagonal, but not sideways enough.
    tracker.begin(true, true);
    tracker.move(7, 6, 16);
    EXPECT(tracker.state() == State::Ignored);
}

static void test_drift_after_the_axis_is_decided_does_not_count()
{
    SwipeTracker tracker;
    tracker.begin(true, false);
    tracker.page_answered(false);
    auto time = slide(tracker, 10, 1, 0, 1);
    EXPECT(tracker.state() == State::Tracking);
    time = slide(tracker, 10, 12, time, 20);
    EXPECT(tracker.state() == State::Tracking);
    EXPECT(tracker.end(time + 200) == Outcome::Navigate);
}

static void test_no_page_that_way()
{
    SwipeTracker tracker;
    tracker.begin(false, false);
    EXPECT(tracker.state() == State::Ignored);

    // Back only, but the swipe goes forward.
    tracker.begin(true, false);
    tracker.page_answered(false);
    auto time = slide(tracker, -10, 14);
    EXPECT(tracker.state() == State::Ignored);
    EXPECT(tracker.end(time) == Outcome::None);
}

static void test_answers_outside_a_gesture_are_ignored()
{
    SwipeTracker tracker;
    tracker.page_answered(false);
    EXPECT(tracker.state() == State::Idle);
    EXPECT(tracker.end(0) == Outcome::None);
    EXPECT(tracker.state() == State::Idle);

    tracker.begin(true, false);
    tracker.page_answered(false);
    auto time = slide(tracker, 10, 14);
    EXPECT(tracker.end(time) == Outcome::Navigate);
    // A late answer, or more steps, after the fingers lifted.
    tracker.page_answered(true);
    tracker.move(10, 0, time + 16);
    EXPECT(tracker.state() == State::Ended);
}

// Steps that go to the page, each of which it answers for in time.
static double slide_sent(SwipeTracker& tracker, double step, int steps, double time = 0)
{
    for (int i = 0; i < steps; ++i) {
        time += 16;
        tracker.move(step, 0, time);
        tracker.step_sent();
    }
    return time;
}

static void test_lift_waits_for_the_last_answers()
{
    SwipeTracker tracker;
    tracker.begin(true, false);
    auto time = slide_sent(tracker, 10, 14);
    tracker.page_answered(false);
    EXPECT(tracker.state() == State::Tracking);
    // Twelve of the fourteen answers are in when the fingers lift.
    for (int i = 0; i < 11; ++i)
        tracker.page_answered(false);
    EXPECT(tracker.end(time + 200) == Outcome::AwaitingAnswers);
    EXPECT(tracker.state() == State::Settling);
    EXPECT(tracker.is_swiping());
    EXPECT(!tracker.take_settled_outcome().has_value());
    tracker.page_answered(false);
    EXPECT(!tracker.take_settled_outcome().has_value());
    tracker.page_dropped_step();
    EXPECT(tracker.take_settled_outcome() == Outcome::Navigate);
    EXPECT(!tracker.take_settled_outcome().has_value());
    EXPECT(tracker.state() == State::Ended);
}

static void test_late_answer_that_the_page_scrolled_cancels()
{
    SwipeTracker tracker;
    tracker.begin(true, false);
    auto time = slide_sent(tracker, 10, 14);
    tracker.page_answered(false);
    EXPECT(tracker.end(time + 200) == Outcome::AwaitingAnswers);
    tracker.page_answered(true);
    EXPECT(tracker.take_settled_outcome() == Outcome::Cancel);
    EXPECT(tracker.state() == State::Ended);
}

static void test_unanswered_steps_time_out_as_taken()
{
    SwipeTracker tracker;
    tracker.begin(true, false);
    auto time = slide_sent(tracker, 10, 14);
    tracker.page_answered(false);
    EXPECT(tracker.end(time + 200) == Outcome::AwaitingAnswers);
    // A step a scroller took without asking the page gets no answer.
    EXPECT(tracker.answers_timed_out() == Outcome::Cancel);
    EXPECT(tracker.state() == State::Ended);
    EXPECT(tracker.answers_timed_out() == Outcome::None);
    // Nothing settles a gesture that has ended.
    tracker.page_answered(false);
    EXPECT(!tracker.take_settled_outcome().has_value());
}

int main()
{
    test_lift_waits_for_the_last_answers();
    test_late_answer_that_the_page_scrolled_cancels();
    test_unanswered_steps_time_out_as_taken();
    test_swipe_right_past_the_distance_goes_back();
    test_swipe_left_goes_forward();
    test_short_slow_swipe_cancels();
    test_flick_commits_early();
    test_coming_back_cancels();
    test_page_that_scrolls_sideways_keeps_the_gesture();
    test_page_scrolling_later_stops_the_swipe();
    test_vertical_scroll_is_no_swipe();
    test_drift_after_the_axis_is_decided_does_not_count();
    test_no_page_that_way();
    test_answers_outside_a_gesture_are_ignored();
    std::puts("TestSwipeNavigation: all tests passed");
    return 0;
}
