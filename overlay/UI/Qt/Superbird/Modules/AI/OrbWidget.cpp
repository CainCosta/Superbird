/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/OrbWidget.h>

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace Superbird {

namespace {

constexpr float PI = 3.14159265f;
constexpr float RADIUS = 0.8f;   // The sphere's radius, where 1 reaches the widget's edge less a margin.
constexpr float TILT = 0.35f;    // Viewing angle from above, in radians.
constexpr float EASE = 0.1f;     // How far each dot moves toward its target per frame.
constexpr int FRAME_MS = 16;

struct Point {
    float x, y, z;
};

// Evenly spread points on a unit sphere (a Fibonacci lattice).
Point sphere_point(int index, int count)
{
    auto k = static_cast<float>(index) + 0.5f;
    auto polar = std::acos(1.0f - 2.0f * k / static_cast<float>(count));
    auto azimuth = PI * (1.0f + std::sqrt(5.0f)) * k;
    return { std::cos(azimuth) * std::sin(polar), std::cos(polar), std::sin(azimuth) * std::sin(polar) };
}

float rotation_speed(OrbState state)
{
    switch (state) {
    case OrbState::Idle:
        return 0.28f;
    case OrbState::Reading:
        return 0.15f;
    case OrbState::Reasoning:
        return 0.2f;
    case OrbState::Working:
        return 0.35f;
    case OrbState::Speaking:
        return 0.45f;
    }
    return 0.28f;
}

}

OrbWidget::OrbWidget(int diameter, QWidget* parent)
    : QWidget(parent)
    , m_diameter(diameter)
{
    setFixedSize(diameter, diameter);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_TransparentForMouseEvents);

    for (int i = 0; i < DOT_COUNT; ++i) {
        auto point = sphere_point(i, DOT_COUNT);
        m_positions[i * 3] = point.x * RADIUS;
        m_positions[i * 3 + 1] = point.y * RADIUS;
        m_positions[i * 3 + 2] = point.z * RADIUS;
        m_brightness[i] = 0.8f;
    }

    m_timer.setInterval(FRAME_MS);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, [this] { tick(); });
}

void OrbWidget::set_state(OrbState state)
{
    m_state = state;
}

void OrbWidget::set_colors(QColor near, QColor far, bool additive)
{
    m_near = near;
    m_far = far;
    m_additive = additive;
    update();
}

void OrbWidget::showEvent(QShowEvent*)
{
    m_clock.start();
    m_last_tick_ms = 0;
    m_timer.start();
}

void OrbWidget::hideEvent(QHideEvent*)
{
    m_timer.stop();
}

void OrbWidget::tick()
{
    auto now = m_clock.elapsed();
    auto delta = std::min(static_cast<float>(now - m_last_tick_ms) / 1000.0f, 0.05f);
    m_last_tick_ms = now;
    m_time += delta;
    m_rotation += delta * rotation_speed(m_state);

    for (int i = 0; i < DOT_COUNT; ++i) {
        auto goal = target(i, m_time);
        m_positions[i * 3] += (goal.x - m_positions[i * 3]) * EASE;
        m_positions[i * 3 + 1] += (goal.y - m_positions[i * 3 + 1]) * EASE;
        m_positions[i * 3 + 2] += (goal.z - m_positions[i * 3 + 2]) * EASE;
        m_brightness[i] += (goal.brightness - m_brightness[i]) * 0.15f;
    }
    update();
}

OrbWidget::Target OrbWidget::target(int index, float time) const
{
    switch (m_state) {
    case OrbState::Reasoning: {
        // Two small spheres, each turning on itself, circling a shared center.
        auto half = index % 2;
        auto side = half ? 1.0f : -1.0f;
        auto point = sphere_point(index / 2, DOT_COUNT / 2);
        auto orbit = time * 1.8f;
        auto spin = time * 2.4f * side;
        constexpr float r = 0.4f;
        constexpr float offset = 0.44f;
        auto lx = point.x * r;
        auto lz = point.z * r;
        return {
            side * offset * std::cos(orbit) + lx * std::cos(spin) - lz * std::sin(spin),
            point.y * r + std::sin(orbit * 2 + static_cast<float>(half) * 3) * 0.07f,
            side * offset * std::sin(orbit) + lx * std::sin(spin) + lz * std::cos(spin),
            0.95f,
        };
    }
    case OrbState::Working: {
        // Three rings at right angles, spinning, the whole set wobbling.
        auto ring = index % 3;
        auto slot = index / 3;
        auto angle = 2 * PI * static_cast<float>(slot) / (DOT_COUNT / 3.0f) + time * 1.6f * (ring == 1 ? -1.0f : 1.0f);
        auto x = std::cos(angle) * 0.82f;
        auto y = std::sin(angle) * 0.82f;
        auto z = 0.0f;
        if (ring == 1) {
            z = y;
            y = 0;
        } else if (ring == 2) {
            z = x;
            x = 0;
        }
        auto wobble = std::sin(time * 0.9f) * 0.6f;
        return { x, y * std::cos(wobble) - z * std::sin(wobble), y * std::sin(wobble) + z * std::cos(wobble), 0.95f };
    }
    case OrbState::Idle: {
        auto point = sphere_point(index, DOT_COUNT);
        auto radius = RADIUS * (1 + 0.035f * std::sin(time * 1.3f));
        // A blink every five seconds: the sphere squeezes flat for a moment.
        auto phase = std::fmod(time, 5.0f) - 4.75f;
        auto blink = std::max(0.0f, 1 - std::abs(phase) / 0.14f);
        return { point.x * radius, point.y * radius * (1 - 0.82f * blink), point.z * radius, 0.7f };
    }
    case OrbState::Speaking: {
        auto point = sphere_point(index, DOT_COUNT);
        auto level = 0.45f + 0.55f * std::abs(std::sin(time * 3.1f) * std::sin(time * 1.9f + 1));
        auto radius = RADIUS * (1 + 0.13f * level * std::sin(point.y * 6 - time * 9));
        return { point.x * radius, point.y * radius, point.z * radius, 0.95f };
    }
    case OrbState::Reading: {
        // A bright band of longitude sweeping around.
        auto point = sphere_point(index, DOT_COUNT);
        auto longitude = std::atan2(point.z, point.x);
        auto distance = std::fmod(longitude - time * 2.4f, 2 * PI);
        distance = std::fmod(distance + 3 * PI, 2 * PI) - PI;
        auto brightness = 0.28f + 1.25f * std::exp(-distance * distance / 0.18f);
        return { point.x * RADIUS, point.y * RADIUS, point.z * RADIUS, brightness };
    }
    }
    return { 0, 0, 0, 0 };
}

void OrbWidget::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setCompositionMode(m_additive ? QPainter::CompositionMode_Plus : QPainter::CompositionMode_SourceOver);

    auto half = static_cast<float>(m_diameter) / 2;
    auto scale = static_cast<float>(m_diameter) * 0.42f;
    auto dot = static_cast<float>(m_diameter) / 95.0f;
    auto cos_r = std::cos(m_rotation);
    auto sin_r = std::sin(m_rotation);
    auto cos_t = std::cos(TILT);
    auto sin_t = std::sin(TILT);

    for (int i = 0; i < DOT_COUNT; ++i) {
        auto x0 = m_positions[i * 3];
        auto y0 = m_positions[i * 3 + 1];
        auto z0 = m_positions[i * 3 + 2];

        // Turn around the vertical axis, then tilt toward the viewer.
        auto x = x0 * cos_r - z0 * sin_r;
        auto z1 = x0 * sin_r + z0 * cos_r;
        auto y = y0 * cos_t - z1 * sin_t;
        auto z = y0 * sin_t + z1 * cos_t;

        auto perspective = 2.6f / (2.6f - z);
        auto depth = (z + 1) / 2;
        auto brightness = m_brightness[i];
        auto radius = dot * (0.35f + 0.85f * depth) * perspective * (0.7f + 0.45f * std::min(brightness, 1.4f));

        auto mix = std::clamp((y0 + 1) / 2, 0.0f, 1.0f);
        QColor color = QColor::fromRgbF(
            m_near.redF() + (m_far.redF() - m_near.redF()) * mix,
            m_near.greenF() + (m_far.greenF() - m_near.greenF()) * mix,
            m_near.blueF() + (m_far.blueF() - m_near.blueF()) * mix,
            std::min(1.0f, (0.12f + 0.88f * depth) * brightness));

        painter.setBrush(color);
        painter.drawEllipse(QPointF(half + x * perspective * scale, half - y * perspective * scale), radius, radius);
    }
}

}
