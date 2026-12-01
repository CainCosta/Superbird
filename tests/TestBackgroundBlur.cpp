/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/BackgroundBlur/BackgroundBlurModel.h>

#include <cstdio>
#include <cstdlib>

using namespace Superbird::BackgroundBlur;

#define EXPECT(cond)                                                               \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::fprintf(stderr, "FAIL at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                          \
        }                                                                          \
    } while (0)

static Conditions all_met()
{
    return {
        .module_enabled = true,
        .window_is_translucent = true,
        .compositor_blurs = true,
        .increased_contrast = false,
        .decorations_in_surface = false,
    };
}

static void test_blurs_only_when_everything_allows_it()
{
    EXPECT(should_blur(all_met()));

    auto disabled = all_met();
    disabled.module_enabled = false;
    EXPECT(!should_blur(disabled));

    // X11, or a window without alpha: nothing could show through.
    auto opaque_window = all_met();
    opaque_window.window_is_translucent = false;
    EXPECT(!should_blur(opaque_window));

    // A compositor without the protocol, or one that withdrew its blur: the chrome stays solid.
    auto no_blur = all_met();
    no_blur.compositor_blurs = false;
    EXPECT(!should_blur(no_blur));

    auto high_contrast = all_met();
    high_contrast.increased_contrast = true;
    EXPECT(!should_blur(high_contrast));

    // Qt's own frame in the surface would put the blur in the wrong place.
    auto framed = all_met();
    framed.decorations_in_surface = true;
    EXPECT(!should_blur(framed));

    EXPECT(!should_blur({}));
}

static void test_strengths_get_more_see_through()
{
    auto subtle = chrome_opacity_for_strength(STRENGTH_SUBTLE);
    auto medium = chrome_opacity_for_strength(STRENGTH_MEDIUM);
    auto strong = chrome_opacity_for_strength(STRENGTH_STRONG);
    EXPECT(subtle > medium);
    EXPECT(medium > strong);
    EXPECT(subtle < 255);
    // Text and icons fade with the chrome, so they keep well over half their ink.
    EXPECT(strong >= 128);
}

static void test_unknown_strength_is_the_default()
{
    EXPECT(chrome_opacity_for_strength("bogus"sv) == chrome_opacity_for_strength(DEFAULT_STRENGTH));
    EXPECT(chrome_opacity_for_strength(""sv) == chrome_opacity_for_strength(DEFAULT_STRENGTH));
}

int main()
{
    test_blurs_only_when_everything_allows_it();
    test_strengths_get_more_see_through();
    test_unknown_strength_is_the_default();
    std::puts("TestBackgroundBlur: all tests passed");
    return 0;
}
