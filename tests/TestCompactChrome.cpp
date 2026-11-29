/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Modules/CompactChrome/CompactChromeActions.h>
#include <UI/Qt/Superbird/Modules/CompactChrome/CompactChromeModel.h>

#include <cstdio>
#include <cstdlib>

using namespace Superbird::CompactChrome;

#define EXPECT(cond)                                                               \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::fprintf(stderr, "FAIL at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                          \
        }                                                                          \
    } while (0)

// The toolbar's row heads a page column that starts 200 px in, below a 40 px tab strip.
static constexpr Row ROW { .x = 200, .y = 40, .width = 800, .height = 44 };

static RevealModel model_with_row()
{
    RevealModel model;
    model.set_row(ROW);
    return model;
}

static void test_hidden_until_pointer_reaches_top_edge()
{
    auto model = model_with_row();
    EXPECT(!model.is_shown());

    // Over the page, well below its top edge.
    model.pointer_moved(500, 300, false);
    EXPECT(!model.is_shown());
    // Just below the reveal zone.
    model.pointer_moved(500, ROW.y + REVEAL_ZONE_HEIGHT, false);
    EXPECT(!model.is_shown());
    // Beside the page column (over the sidebar), level with its top edge.
    model.pointer_moved(100, ROW.y, false);
    EXPECT(!model.is_shown());

    model.pointer_moved(500, ROW.y + REVEAL_ZONE_HEIGHT - 1, false);
    EXPECT(model.is_shown());
    EXPECT(!model.conceal_is_pending());
}

static void test_above_the_row_reveals()
{
    // Over the tab strip, above the page column.
    auto model = model_with_row();
    model.pointer_moved(500, 10, false);
    EXPECT(model.is_shown());
}

static void test_drag_does_not_reveal()
{
    auto model = model_with_row();
    model.pointer_moved(500, ROW.y, true);
    EXPECT(!model.is_shown());
}

static void test_conceals_after_pointer_leaves()
{
    auto model = model_with_row();
    model.pointer_moved(500, ROW.y, false);
    EXPECT(model.is_shown());

    // Over the toolbar, and a little below it, it stays.
    model.pointer_moved(500, ROW.y + 20, false);
    model.pointer_moved(500, ROW.y + ROW.height + CONCEAL_MARGIN - 1, false);
    model.pointer_moved(ROW.x - CONCEAL_MARGIN, ROW.y + 10, false);
    EXPECT(model.is_shown() && !model.conceal_is_pending());

    // Away from it, it goes once the delay runs out.
    model.pointer_moved(500, 400, false);
    EXPECT(model.is_shown() && model.conceal_is_pending());

    // Coming back in time keeps it.
    model.pointer_moved(500, ROW.y + 10, false);
    EXPECT(!model.conceal_is_pending());
    model.pointer_moved(500, 400, false);
    model.conceal_delay_elapsed(false);
    EXPECT(!model.is_shown() && !model.conceal_is_pending());

    // Once gone, passing over where it was doesn't bring it back; only the top edge does.
    model.pointer_moved(500, ROW.y + 30, false);
    EXPECT(!model.is_shown());
}

static void test_pointer_leaving_window_conceals()
{
    auto model = model_with_row();
    model.pointer_moved(500, ROW.y, false);
    model.pointer_left_window();
    EXPECT(model.conceal_is_pending());
    model.conceal_delay_elapsed(false);
    EXPECT(!model.is_shown());
}

static void test_open_popup_delays_conceal()
{
    auto model = model_with_row();
    model.pointer_moved(500, ROW.y, false);
    model.pointer_moved(500, 400, false);
    model.conceal_delay_elapsed(true);
    EXPECT(model.is_shown() && model.conceal_is_pending());
    model.conceal_delay_elapsed(false);
    EXPECT(!model.is_shown());
}

static void test_focus_holds_toolbar()
{
    auto model = model_with_row();
    model.set_focus_within(true, false);
    EXPECT(model.is_shown() && !model.conceal_is_pending());

    // The pointer wandering over the page doesn't take it away while the address field has focus.
    model.pointer_moved(500, 400, false);
    model.conceal_delay_elapsed(false);
    EXPECT(model.is_shown());

    // Focus going back to the page takes it away at once.
    model.set_focus_within(false, false);
    EXPECT(!model.is_shown());
}

static void test_focus_leaving_with_pointer_near_keeps_toolbar()
{
    auto model = model_with_row();
    model.set_focus_within(true, false);
    model.pointer_moved(500, ROW.y + 20, false);
    model.set_focus_within(false, false);
    EXPECT(model.is_shown() && !model.conceal_is_pending());
    model.pointer_moved(500, 400, false);
    model.conceal_delay_elapsed(false);
    EXPECT(!model.is_shown());
}

static void test_focus_leaving_for_popup_keeps_toolbar()
{
    auto model = model_with_row();
    model.set_focus_within(true, false);
    model.set_focus_within(false, true);
    EXPECT(model.is_shown() && model.conceal_is_pending());
    model.conceal_delay_elapsed(true);
    EXPECT(model.is_shown());
    model.conceal_delay_elapsed(false);
    EXPECT(!model.is_shown());
}

static void test_hover_reveal_off()
{
    auto model = model_with_row();
    model.set_hover_reveals(false);
    model.pointer_moved(500, ROW.y, false);
    EXPECT(!model.is_shown());
    model.set_focus_within(true, false);
    EXPECT(model.is_shown());
    model.pointer_moved(500, ROW.y + 10, false);
    model.set_focus_within(false, false);
    EXPECT(!model.is_shown());

    // Switching it off while the pointer holds the toolbar lets it go.
    model.set_hover_reveals(true);
    model.pointer_moved(500, ROW.y, false);
    EXPECT(model.is_shown());
    model.set_hover_reveals(false);
    EXPECT(!model.is_shown());
}

static void test_empty_row_shows_nothing()
{
    auto model = model_with_row();
    model.pointer_moved(500, ROW.y, false);
    model.set_focus_within(true, false);
    EXPECT(model.is_shown());

    // Full screen, or the toolbar moved into the sidebar.
    model.set_row({});
    EXPECT(!model.is_shown() && !model.conceal_is_pending());
    model.pointer_moved(500, 0, false);
    model.set_focus_within(true, false);
    EXPECT(!model.is_shown());
    EXPECT(!model.reveal_zone_contains(500, 0));

    // Back in a row, it starts out of sight.
    model.set_row(ROW);
    EXPECT(!model.is_shown());
}

namespace {

struct FakeHandler final : public Superbird::CompactChromeCommandHandler {
    virtual bool can_toggle() const override { return true; }
    virtual void toggle() override { ++toggles; }
    int toggles { 0 };
};

}

static void test_toggle_action()
{
    using namespace Superbird;
    ModuleRegistry registry;
    EXPECT(registry.register_module({ .id = COMPACT_CHROME_MODULE_ID, .name = "Compact Chrome"sv, .description = ""sv, .enabled_by_default = false }));
    FakeHandler handler;
    register_compact_chrome_actions(registry, handler);

    // Off by default, so the command isn't offered.
    EXPECT(registry.matching_actions().is_empty());
    EXPECT(registry.set_enabled(COMPACT_CHROME_MODULE_ID, true));
    auto actions = registry.matching_actions("toolbar"sv);
    EXPECT(actions.size() == 1);
    EXPECT(actions[0]->id == COMPACT_CHROME_TOGGLE_ACTION_ID);
    actions[0]->trigger();
    EXPECT(handler.toggles == 1);
}

int main()
{
    test_hidden_until_pointer_reaches_top_edge();
    test_above_the_row_reveals();
    test_drag_does_not_reveal();
    test_conceals_after_pointer_leaves();
    test_pointer_leaving_window_conceals();
    test_open_popup_delays_conceal();
    test_focus_holds_toolbar();
    test_focus_leaving_with_pointer_near_keeps_toolbar();
    test_focus_leaving_for_popup_keeps_toolbar();
    test_hover_reveal_off();
    test_empty_row_shows_nothing();
    test_toggle_action();
    std::printf("All Compact Chrome unit tests passed!\n");
    return 0;
}
