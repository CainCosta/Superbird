/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/StringView.h>
#include <AK/Types.h>

namespace Superbird::BackgroundBlur {

inline constexpr StringView SEE_THROUGH_OPTION = "see_through"sv;

// How see-through the chrome is, in percent. Past the maximum, text and icons, which fade with the chrome, get hard to
// read.
inline constexpr int MINIMUM_SEE_THROUGH = 0;
inline constexpr int MAXIMUM_SEE_THROUGH = 60;
inline constexpr int DEFAULT_SEE_THROUGH = 40;
inline constexpr StringView DEFAULT_SEE_THROUGH_TEXT = "40"sv;

// How opaque the chrome stays over the blurred desktop, from 0 to 255, for the slider's value as the settings keep it.
// Anything that isn't a whole number is the default, and numbers out of range are clamped.
u8 chrome_opacity_for_see_through(StringView value);

// Before the slider, the settings kept a strength by name. A strength they still keep, with no slider value next to it,
// carries over as the slider value closest to it. An unknown strength is the default.
inline constexpr StringView LEGACY_STRENGTH_OPTION = "strength"sv;
StringView see_through_for_legacy_strength(StringView strength);

// What decides whether a window's chrome turns see-through.
struct Conditions {
    bool module_enabled { false };
    // The window's surface has an alpha channel, so what it leaves see-through shows the desktop behind it.
    bool window_is_translucent { false };
    // The desktop's compositor said it can blur behind a surface. Without blur, see-through chrome would show the
    // windows behind it sharp, which is hard to read, so the chrome stays opaque.
    bool compositor_blurs { false };
    // With increased contrast, the chrome keeps its solid colors.
    bool increased_contrast { false };
    // Qt draws the window's frame into its surface, so the chrome doesn't start where the surface does.
    bool decorations_in_surface { false };
};

bool should_blur(Conditions const&);

}
