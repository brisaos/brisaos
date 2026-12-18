#include "layout.hpp"
#include "widget.hpp"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

namespace {

class ColorBlock : public ui::Widget {
  public:
    explicit ColorBlock(gfx::Color c, int32_t w = -1, int32_t h = -1)
        : color_(c), click_count_(0) {
        if (w >= 0) set_fixed_width(w);
        if (h >= 0) set_fixed_height(h);
    }

    int click_count() const { return click_count_; }

    void paint(ui::PaintContext &ctx) override { ctx.fill_rect(bounds_, color_); }

    bool on_pointer(const ui::PointerEvent &ev) override {
        if (ev.kind == ui::PointerEventKind::Down) {
            click_count_++;
            invalidate();
            return true;
        }
        return false;
    }

  private:
    gfx::Color color_;
    int click_count_;
};

void test_row_and_column_flex() {
    auto *row = new ui::Row();
    row->set_padding(ui::Insets::all(10));
    row->set_gap(8);
    row->set_cross_align(ui::Align::Center);

    auto *a = new ColorBlock(gfx::Color::rgb(255, 0, 0), 60, 40);
    auto *b = new ColorBlock(gfx::Color::rgb(0, 255, 0), -1, 20);
    b->set_flex(1.0f);
    auto *c = new ColorBlock(gfx::Color::rgb(0, 0, 255), -1, 30);
    c->set_flex(2.0f);
    c->set_align_self(ui::AlignSelf::Stretch);

    row->add_child(a);
    row->add_child(b);
    row->add_child(c);

    /* Available inner width: 400 - 20 = 380; minus 60 fixed - 16 gaps = 304 -> 101 + 203. */
    row->measure(ui::Size{400, 100});
    row->arrange(gfx::Rect{0, 0, 400, 100});

    assert(a->bounds().x == 10 && a->bounds().w == 60 && a->bounds().h == 40);
    assert(a->bounds().y == 30); /* Centered in 80px inner height: 10 + (80-40)/2 = 30 */

    assert(b->bounds().x == 78 && b->bounds().h == 20);
    assert(b->bounds().y == 40); /* 10 + (80-20)/2 */
    assert(b->bounds().w >= 100 && b->bounds().w <= 102);

    assert(c->bounds().y == 10 && c->bounds().h == 80); /* AlignSelf::Stretch */
    assert(b->bounds().w + c->bounds().w == 304);
    assert(c->bounds().x + c->bounds().w == 390);

    delete row;

    /* Column with MainAlign::SpaceBetween. */
    auto *col = new ui::Column();
    col->set_main_align(ui::MainAlign::SpaceBetween);
    col->set_cross_align(ui::Align::End);
    auto *c1 = new ColorBlock(gfx::Color::rgb(10, 10, 10), 50, 20);
    auto *c2 = new ColorBlock(gfx::Color::rgb(20, 20, 20), 80, 20);
    auto *c3 = new ColorBlock(gfx::Color::rgb(30, 30, 30), 40, 20);
    col->add_child(c1);
    col->add_child(c2);
    col->add_child(c3);

    col->measure(ui::Size{200, 200});
    col->arrange(gfx::Rect{0, 0, 200, 200});
    assert(c1->bounds().y == 0 && c1->bounds().x == 150);
    assert(c2->bounds().y == 90 && c2->bounds().x == 120);
    assert(c3->bounds().y == 180 && c3->bounds().x == 160);
    delete col;
}

void test_grid_tracks_and_spans() {
    auto *grid = new ui::Grid();
    grid->set_padding(ui::Insets::all(5));
    grid->set_gap(10, 10);
    grid->add_column(ui::TrackSize::fixed(80));
    grid->add_column(ui::TrackSize::fr(1.0f));
    grid->add_column(ui::TrackSize::fr(2.0f));
    grid->add_row(ui::TrackSize::auto_size());
    grid->add_row(ui::TrackSize::fr(1.0f));

    auto *header = new ColorBlock(gfx::Color::rgb(100, 100, 100), -1, 30);
    header->set_grid_cell(0, 0, 1, 3); /* Spans all 3 columns */
    auto *nav = new ColorBlock(gfx::Color::rgb(50, 50, 50), 80, 40);
    nav->set_grid_cell(1, 0);
    auto *mid = new ColorBlock(gfx::Color::rgb(60, 60, 60));
    mid->set_grid_cell(1, 1);
    auto *right = new ColorBlock(gfx::Color::rgb(70, 70, 70));
    right->set_grid_cell(1, 2);

    grid->add_child(header);
    grid->add_child(nav);
    grid->add_child(mid);
    grid->add_child(right);

    /* Inner size: 410 - 10 = 400 wide, 210 - 10 = 200 tall.
     * Columns: 80 fixed, 20 col gaps -> 300 rem -> 100 (1fr) + 200 (2fr).
     * Rows: row0 auto = 30, 10 row gap -> row1 (1fr) = 160.
     */
    grid->measure(ui::Size{410, 210});
    grid->arrange(gfx::Rect{0, 0, 410, 210});

    assert(header->bounds().x == 5 && header->bounds().y == 5);
    assert(header->bounds().w == 400 && header->bounds().h == 30);

    assert(nav->bounds().x == 5 && nav->bounds().y == 45);
    assert(nav->bounds().w == 80 && nav->bounds().h == 160);

    assert(mid->bounds().x == 95 && mid->bounds().y == 45);
    assert(mid->bounds().w == 100 && mid->bounds().h == 160);

    assert(right->bounds().x == 205 && right->bounds().y == 45);
    assert(right->bounds().w == 200 && right->bounds().h == 160);

    delete grid;
}

void test_box_padding_alignment() {
    auto *box = new ui::Box();
    box->set_padding(ui::Insets{10, 20, 10, 20});
    box->set_content_align(ui::Align::Center, ui::Align::End);
    box->set_background(gfx::Color::rgb(24, 24, 24));
    box->set_border(gfx::Color::rgb(200, 200, 200), 1);
    box->set_corner_radius(6);

    auto *inner = new ColorBlock(gfx::Color::rgb(240, 80, 40), 50, 30);
    inner->set_margin(ui::Insets{0, 0, 5, 0});
    box->add_child(inner);

    box->measure(ui::Size{200, 120});
    box->arrange(gfx::Rect{0, 0, 200, 120});

    /* Content rect: x=20, y=10, w=160, h=100.
     * Inner centered X: 20 + (160 - 50) / 2 = 75.
     * Inner end Y with bottom margin 5: 10 + 100 - 5 - 30 = 75.
     */
    assert(inner->bounds().x == 75 && inner->bounds().y == 75);
    assert(inner->bounds().w == 50 && inner->bounds().h == 30);
    delete box;
}

void test_scrollview_clip_wheel_and_hit_test() {
    ui::WidgetHost host;
    host.set_background(gfx::Color::rgb(10, 10, 10));

    auto *sv = new ui::ScrollView();
    sv->set_scroll_enabled(false, true);

    auto *col = new ui::Column();
    col->set_cross_align(ui::Align::Stretch);
    ColorBlock *items[10];
    for (int i = 0; i < 10; i++) {
        gfx::Color c = (i % 2 == 0) ? gfx::Color::rgb(40, 120, 220) : gfx::Color::rgb(220, 120, 40);
        items[i] = new ColorBlock(c, -1, 40);
        col->add_child(items[i]);
    }
    sv->add_child(col);
    host.set_root(sv, true);

    /* Viewport 200x100, content 400px tall -> max_scroll_y == 300. */
    host.layout(200, 100);
    assert(sv->content_height() == 400);
    assert(sv->viewport_height() == 100);
    assert(sv->max_scroll_y() == 300);
    assert(items[0]->bounds().y == 0);
    assert(items[3]->bounds().y == 120);

    /* Hit-test inside viewport hits items[0]; below viewport returns nullptr. */
    assert(sv->hit_test(50, 20) == items[0]);
    assert(sv->hit_test(50, 120) == nullptr);

    /* Wheel scroll down moves content up and clamps properly. */
    ui::WheelEvent wev{};
    wev.x = 50;
    wev.y = 50;
    wev.dy = 24; /* 2 steps -> +72 px */
    assert(host.dispatch_wheel(wev));
    assert(sv->scroll_y() == 72);
    assert(items[0]->bounds().y == -72);
    assert(items[2]->bounds().y == 8);
    assert(sv->hit_test(50, 20) == items[2]);

    /* Clicking item 2 via WidgetHost triggers its on_pointer and records damage. */
    host.clear_damage();
    ui::PointerEvent down{};
    down.kind = ui::PointerEventKind::Down;
    down.x = 50;
    down.y = 20;
    down.button = ui::MouseButton::Left;
    assert(host.dispatch_pointer(down));
    assert(items[2]->click_count() == 1);
    assert(!host.damage().empty());

    /* Release capture so subsequent events work normally. */
    ui::PointerEvent up = down;
    up.kind = ui::PointerEventKind::Up;
    host.dispatch_pointer(up);

    /* scroll_into_view brings item 9 into viewport cleanly. */
    sv->scroll_into_view(items[9]->bounds());
    assert(sv->scroll_y() == 300);
    assert(items[9]->bounds().y == 60);

    /* Render at 200% HiDPI scale into 400x200 offscreen canvas and verify pixels + clipping. */
    uint32_t *fb = static_cast<uint32_t *>(calloc(400 * 200, sizeof(uint32_t)));
    assert(fb != nullptr);
    gfx::Canvas canvas(fb, 400, 200);
    host.paint(canvas, canvas.bounds(), 240u);

    /* At scroll_y=300: y=60..100 logical (y=120..200 physical) is items[9] (odd -> orange). */
    assert(canvas.get_pixel(100, 150) == gfx::Color::rgb(220, 120, 40).to_argb());
    /* At scroll_y=300: y=20..60 logical (y=40..120 physical) is items[8] (even -> blue). */
    assert(canvas.get_pixel(100, 80) == gfx::Color::rgb(40, 120, 220).to_argb());
    free(fb);
}

void test_remove_child_clears_host_refs() {
    ui::WidgetHost host;
    auto *root = new ui::Column();

    /* 1. Removing a direct child that is hovered, captured, and focused clears all host refs. */
    auto *direct = new ColorBlock(gfx::Color::rgb(200, 50, 50), 100, 40);
    direct->set_focusable(true);
    auto *sibling = new ColorBlock(gfx::Color::rgb(50, 200, 50), 100, 40);
    sibling->set_focusable(true);
    root->add_child(direct);
    root->add_child(sibling);
    host.set_root(root, true);
    host.layout(200, 200);

    ui::PointerEvent down{};
    down.kind = ui::PointerEventKind::Down;
    down.button = ui::MouseButton::Left;
    down.x = direct->bounds().x + 10;
    down.y = direct->bounds().y + 10;
    assert(host.dispatch_pointer(down));
    assert(host.hovered() == direct && direct->hovered());
    assert(host.captured() == direct);
    assert(host.focused() == direct && direct->focused());

    assert(root->remove_child(direct) == direct);
    assert(host.hovered() == nullptr);
    assert(host.captured() == nullptr);
    assert(host.focused() == nullptr);
    assert(!direct->hovered() && !direct->focused() && !direct->focus_visible());
    assert(direct->host() == nullptr && direct->parent() == nullptr);
    delete direct;

    /* Subsequent pointer/key dispatch must not touch freed memory. */
    ui::PointerEvent up = down;
    up.kind = ui::PointerEventKind::Up;
    host.dispatch_pointer(up);
    ui::KeyEvent ke{};
    ke.kind = ui::KeyEventKind::Down;
    ke.keycode = 28;
    host.dispatch_key(ke);

    /* 2. Removing a container clears host refs held by a nested descendant, leaving siblings intact. */
    auto *box = new ui::Box();
    auto *nested = new ColorBlock(gfx::Color::rgb(50, 50, 200), 100, 40);
    nested->set_focusable(true);
    box->add_child(nested);
    root->add_child(box);
    host.layout(200, 200);

    down.x = nested->bounds().x + 10;
    down.y = nested->bounds().y + 10;
    assert(host.dispatch_pointer(down));
    assert(host.hovered() == nested && host.captured() == nested && host.focused() == nested);

    assert(root->remove_child(box) == box);
    assert(host.hovered() == nullptr && host.captured() == nullptr && host.focused() == nullptr);
    assert(!nested->hovered() && !nested->focused() && nested->host() == nullptr);
    delete box;

    /* 3. Removing an unrelated child preserves hover/capture/focus on the active sibling. */
    auto *extra = new ColorBlock(gfx::Color::rgb(80, 80, 80), 100, 40);
    root->add_child(extra);
    host.layout(200, 200);

    down.x = sibling->bounds().x + 10;
    down.y = sibling->bounds().y + 10;
    assert(host.dispatch_pointer(down));
    assert(host.hovered() == sibling && host.captured() == sibling && host.focused() == sibling);

    assert(root->remove_child(extra) == extra);
    delete extra;
    assert(host.hovered() == sibling && host.captured() == sibling && host.focused() == sibling);
}

} // namespace

int main() {
    test_row_and_column_flex();
    test_grid_tracks_and_spans();
    test_box_padding_alignment();
    test_scrollview_clip_wheel_and_hit_test();
    test_remove_child_clears_host_refs();
    printf("[PASS] test_ui_layout\n");
    return 0;
}
