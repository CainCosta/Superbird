/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/StringView.h>
#include <AK/Types.h>

namespace Superbird::BackgroundBlur {

inline constexpr StringView STRENGTH_OPTION = "strength"sv;

inline constexpr StringView STRENGTH_SUBTLE = "subtle"sv;
inline constexpr StringView STRENGTH_MEDIUM = "medium"sv;
inline constexpr StringView STRENGTH_STRONG = "strong"sv;
inline constexpr StringView DEFAULT_STRENGTH = STRENGTH_MEDIUM;

// How opaque the chrome stays over the blurred desktop, from 0 to 255, for a strength the settings name. Text and icons
// fade with the chrome behind them, so even the strongest setting keeps them readable. An unknown strength is medium.
u8 chrome_opacity_for_strength(StringView strength);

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
