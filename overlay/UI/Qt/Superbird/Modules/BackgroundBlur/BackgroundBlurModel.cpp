/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/StdLibExtras.h>
#include <UI/Qt/Superbird/Modules/BackgroundBlur/BackgroundBlurModel.h>

namespace Superbird::BackgroundBlur {

u8 chrome_opacity_for_see_through(StringView value)
{
    // NB: Parsed by hand, as a sign and up to four digits, so this stays free of AK's number parsing for its tests.
    auto percent = DEFAULT_SEE_THROUGH;
    auto negative = !value.is_empty() && value[0] == '-';
    auto digits = negative ? value.substring_view(1) : value;
    if (!digits.is_empty() && digits.length() <= 4) {
        auto parsed = 0;
        auto all_digits = true;
        for (auto character : digits) {
            if (character < '0' || character > '9') {
                all_digits = false;
                break;
            }
            parsed = parsed * 10 + (character - '0');
        }
        if (all_digits)
            percent = negative ? -parsed : parsed;
    }
    percent = clamp(percent, MINIMUM_SEE_THROUGH, MAXIMUM_SEE_THROUGH);
    return static_cast<u8>(((100 - percent) * 255 + 50) / 100);
}

StringView see_through_for_legacy_strength(StringView strength)
{
    if (strength == "subtle"sv)
        return "20"sv;
    if (strength == "strong"sv)
        return "60"sv;
    return DEFAULT_SEE_THROUGH_TEXT;
}

bool should_blur(Conditions const& conditions)
{
    return conditions.module_enabled
        && conditions.window_is_translucent
        && conditions.compositor_blurs
        && !conditions.increased_contrast
        && !conditions.decorations_in_surface;
}

}
