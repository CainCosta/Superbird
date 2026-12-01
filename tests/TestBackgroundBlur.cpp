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

static void test_see_through_maps_to_chrome_opacity()
{
    EXPECT(chrome_opacity_for_see_through("0"sv) == 255);
    EXPECT(chrome_opacity_for_see_through("40"sv) == 153);
    EXPECT(chrome_opacity_for_see_through("60"sv) == 102);
    // More see-through means less opaque.
    EXPECT(chrome_opacity_for_see_through("20"sv) > chrome_opacity_for_see_through("30"sv));
}

static void test_see_through_is_clamped()
{
    EXPECT(chrome_opacity_for_see_through("95"sv) == chrome_opacity_for_see_through("60"sv));
    EXPECT(chrome_opacity_for_see_through("-10"sv) == 255);
}

static void test_unreadable_see_through_is_the_default()
{
    auto default_opacity = chrome_opacity_for_see_through(DEFAULT_SEE_THROUGH_TEXT);
    EXPECT(chrome_opacity_for_see_through("bogus"sv) == default_opacity);
    EXPECT(chrome_opacity_for_see_through(""sv) == default_opacity);
    // The settings used to keep a strength by name.
    EXPECT(chrome_opacity_for_see_through("medium"sv) == default_opacity);
    // Characterization: a sign alone, a fifth digit, spaces and decimals are unreadable; leading zeros are fine.
    EXPECT(chrome_opacity_for_see_through("-"sv) == default_opacity);
    EXPECT(chrome_opacity_for_see_through("10000"sv) == default_opacity);
    EXPECT(chrome_opacity_for_see_through(" 5"sv) == default_opacity);
    EXPECT(chrome_opacity_for_see_through("5.5"sv) == default_opacity);
    EXPECT(chrome_opacity_for_see_through("0020"sv) == chrome_opacity_for_see_through("20"sv));
    EXPECT(chrome_opacity_for_see_through("9999"sv) == chrome_opacity_for_see_through("60"sv));
}

static void test_legacy_strength_carries_over()
{
    EXPECT(see_through_for_legacy_strength("subtle"sv) == "20"sv);
    EXPECT(see_through_for_legacy_strength("medium"sv) == DEFAULT_SEE_THROUGH_TEXT);
    EXPECT(see_through_for_legacy_strength("strong"sv) == "60"sv);
    EXPECT(see_through_for_legacy_strength("bogus"sv) == DEFAULT_SEE_THROUGH_TEXT);
}

int main()
{
    test_blurs_only_when_everything_allows_it();
    test_see_through_maps_to_chrome_opacity();
    test_see_through_is_clamped();
    test_unreadable_see_through_is_the_default();
    test_legacy_strength_carries_over();
    std::puts("TestBackgroundBlur: all tests passed");
    return 0;
}
