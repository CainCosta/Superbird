/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <QColor>
#include <QElapsedTimer>
#include <QTimer>
#include <QWidget>

#include <array>

namespace Superbird {

// What the agent is doing, as the orb shows it.
enum class OrbState {
    Idle,      // A slow turning sphere that blinks now and then.
    Reading,   // A band of light sweeps around the sphere while the agent reads the page.
    Reasoning, // The sphere splits in two and the halves circle each other.
    Working,   // The dots form three spinning rings while a tool runs.
    Speaking,  // The sphere ripples while the answer streams in.
};

// The AI pane's orb: a tilted sphere of dots that changes shape with the agent's state. The dots ease from one shape to
// the next, so a state change never jumps. It takes its colors from the caller, which passes the interface accent so
// the orb follows the color theme and the appearance. It only animates while it is visible.
class OrbWidget final : public QWidget {
public:
    explicit OrbWidget(int diameter, QWidget* parent = nullptr);

    void set_state(OrbState);
    OrbState state() const { return m_state; }

    // The dots run from `near` at the bottom to `far` at the top. Additive blending makes the dots glow, which suits
    // a dark surface; on a light surface they are painted plainly.
    void set_colors(QColor near, QColor far, bool additive);

    QSize sizeHint() const override { return { m_diameter, m_diameter }; }

private:
    static constexpr int DOT_COUNT = 380;

    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
    void paintEvent(QPaintEvent*) override;

    void tick();

    struct Target {
        float x, y, z, brightness;
    };
    Target target(int index, float time) const;

    int m_diameter { 0 };
    OrbState m_state { OrbState::Idle };
    QColor m_near;
    QColor m_far;
    bool m_additive { false };

    QTimer m_timer;
    QElapsedTimer m_clock;
    qint64 m_last_tick_ms { 0 };
    float m_time { 0 };
    float m_rotation { 0 };

    std::array<float, DOT_COUNT * 3> m_positions {};
    std::array<float, DOT_COUNT> m_brightness {};
};

}
