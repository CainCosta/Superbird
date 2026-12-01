/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/BackgroundBlur/BackgroundBlurModel.h>

namespace Superbird::BackgroundBlur {

u8 chrome_opacity_for_strength(StringView strength)
{
    if (strength == STRENGTH_SUBTLE)
        return 185;
    if (strength == STRENGTH_STRONG)
        return 130;
    return 150;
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
