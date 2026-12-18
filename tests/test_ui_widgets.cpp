#include "widgets.hpp"

#include <assert.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

void click_at(ui::WidgetHost &host, int32_t x, int32_t y, uint8_t clicks = 1) {
    ui::PointerEvent mv{};
    mv.kind = ui::PointerEventKind::Motion;
    mv.x = x;
    mv.y = y;
    host.dispatch_pointer(mv);

    ui::PointerEvent dn{};
    dn.kind = ui::PointerEventKind::Down;
    dn.x = x;
    dn.y = y;
    dn.button = ui::MouseButton::Left;
    dn.click_count = clicks;
    host.dispatch_pointer(dn);

    ui::PointerEvent up = dn;
    up.kind = ui::PointerEventKind::Up;
    host.dispatch_pointer(up);
}

void press_key(ui::WidgetHost &host, uint32_t keycode, const char *utf8 = nullptr,
               uint32_t mods = ui::MOD_NONE) {
    ui::KeyEvent ev{};
    ev.kind = ui::KeyEventKind::Down;
    ev.keycode = keycode;
    ev.modifiers = mods;
    if (utf8) {
        size_t n = strlen(utf8);
        if (n >= sizeof(ev.utf8)) n = sizeof(ev.utf8) - 1;
        memcpy(ev.utf8, utf8, n);
        ev.utf8[n] = '\0';
        ev.utf8_len = static_cast<uint8_t>(n);
    }
    host.dispatch_key(ev);
}

uint64_t count_non_bg_pixels(const uint32_t *fb, int32_t w, int32_t h, uint32_t bg_argb) {
    uint64_t n = 0;
    size_t total = static_cast<size_t>(w) * static_cast<size_t>(h);
    for (size_t i = 0; i < total; i++) {
        if (fb[i] != bg_argb) {
            n++;
        }
    }
    return n;
}

void test_basic_controls() {
    ui::WidgetHost host;
    host.set_background(ui::active_palette().window_bg);

    auto *col = new ui::Column();
    col->set_padding(ui::Insets::all(12));
    col->set_gap(8);

    auto *lbl = new ui::Label("Hello BrisaOS", ui::TextStyle::Title);
    auto *btn = new ui::Button("Click Me", ui::ButtonVariant::Accent);
    int clicks = 0;
    btn->on_click = [&]() { clicks++; };

    auto *disabled_btn = new ui::Button("Disabled");
    disabled_btn->set_enabled(false);
    int disabled_clicks = 0;
    disabled_btn->on_click = [&]() { disabled_clicks++; };

    auto *tb = new ui::TextBox("Type here...");
    ui::String submitted;
    tb->on_submit = [&](const ui::String &s) { submitted = s; };

    auto *chk = new ui::CheckBox("Accept terms", ui::CheckState::Indeterminate);
    ui::CheckState last_chk = ui::CheckState::Indeterminate;
    chk->on_change = [&](ui::CheckState st) { last_chk = st; };

    ui::RadioGroup rg;
    int32_t last_radio = -1;
    rg.on_change = [&](int32_t idx) { last_radio = idx; };
    auto *r0 = new ui::RadioButton("Opt A", &rg, true);
    auto *r1 = new ui::RadioButton("Opt B", &rg, false);

    auto *sw = new ui::ToggleSwitch("Dark mode", false);
    bool sw_state = false;
    sw->on_change = [&](bool on) { sw_state = on; };

    auto *slider = new ui::Slider(0.0f, 100.0f, 25.0f);
    slider->set_step(5.0f);
    float last_slider = 25.0f;
    slider->on_change = [&](float v) { last_slider = v; };

    auto *prog = new ui::ProgressBar(0.6f, false);
    auto *sbar = new ui::ScrollBar(ui::Orientation::Horizontal);
    sbar->set_metrics(400, 100, 0);
    int32_t sbar_pos = 0;
    sbar->on_scroll = [&](int32_t p) { sbar_pos = p; };

    col->add_child(lbl);
    col->add_child(btn);
    col->add_child(disabled_btn);
    col->add_child(tb);
    col->add_child(chk);
    col->add_child(r0);
    col->add_child(r1);
    col->add_child(sw);
    col->add_child(slider);
    col->add_child(prog);
    col->add_child(sbar);

    host.set_root(col, true);
    host.layout(360, 600);

    /* Button click & keyboard activation. */
    click_at(host, btn->bounds().x + 10, btn->bounds().y + 10);
    assert(clicks == 1);
    press_key(host, KEY_SPACE);
    assert(clicks == 2);

    click_at(host, disabled_btn->bounds().x + 10, disabled_btn->bounds().y + 10);
    assert(disabled_clicks == 0);

    /* TextBox typing, UTF-8 backspace, submit. */
    click_at(host, tb->bounds().x + 10, tb->bounds().y + 10);
    assert(host.focused() == tb);
    press_key(host, KEY_H, "H");
    press_key(host, KEY_O, "o");
    press_key(host, KEY_N, "\xc3\xb1"); /* ñ */
    assert(tb->text() == "Ho\xc3\xb1");
    press_key(host, KEY_BACKSPACE);
    assert(tb->text() == "Ho");
    press_key(host, KEY_ENTER);
    assert(submitted == "Ho");

    /* CheckBox click transitions Indeterminate -> Checked -> Unchecked. */
    click_at(host, chk->bounds().x + 8, chk->bounds().y + 8);
    assert(chk->checked() && last_chk == ui::CheckState::Checked);
    press_key(host, KEY_SPACE);
    assert(!chk->checked() && last_chk == ui::CheckState::Unchecked);

    /* RadioGroup mutual exclusion & arrow nav. */
    assert(r0->selected() && !r1->selected());
    click_at(host, r1->bounds().x + 8, r1->bounds().y + 8);
    assert(!r0->selected() && r1->selected() && last_radio == 1);
    press_key(host, KEY_UP);
    assert(r0->selected() && !r1->selected() && last_radio == 0);

    /* ToggleSwitch toggle. */
    click_at(host, sw->bounds().x + 10, sw->bounds().y + 10);
    assert(sw->is_on() && sw_state);

    /* Slider keys + pointer click near right end. */
    host.set_focus(slider, true);
    press_key(host, KEY_RIGHT);
    assert(slider->value() == 30.0f && last_slider == 30.0f);
    press_key(host, KEY_END);
    assert(slider->value() == 100.0f);
    press_key(host, KEY_HOME);
    assert(slider->value() == 0.0f);

    /* ScrollBar track page click. */
    click_at(host, sbar->bounds().x + sbar->bounds().w - 5, sbar->bounds().y + 5);
    assert(sbar_pos > 0);

    /* Render everything onto an offscreen canvas and verify pixels are drawn. */
    uint32_t *fb = static_cast<uint32_t *>(calloc(360 * 600, sizeof(uint32_t)));
    assert(fb != nullptr);
    gfx::Canvas canvas(fb, 360, 600);
    host.paint(canvas, canvas.bounds(), 120u);
    assert(count_non_bg_pixels(fb, 360, 600, ui::active_palette().window_bg.to_argb()) > 5000);
    free(fb);
}

void test_views_and_overlays() {
    ui::WidgetHost host;
    host.set_background(ui::active_palette().window_bg);

    auto *root = new ui::Column();
    root->set_cross_align(ui::Align::Stretch);

    /* 14. MenuBar */
    auto *menubar = new ui::MenuBar();
    int32_t m_file = menubar->add_menu("File");
    int new_triggered = 0;
    menubar->add_menu_item(m_file, ui::MenuItem::action("New", [&]() { new_triggered++; }, "Ctrl+N"));
    menubar->add_menu_item(m_file, ui::MenuItem::sep());
    menubar->add_menu_item(m_file, ui::MenuItem::action("Disabled", []() {}, "", false));

    auto *body = new ui::Column();
    body->set_padding(ui::Insets::all(10));
    body->set_gap(8);
    body->set_flex(1.0f);

    /* 8. ComboBox */
    auto *combo = new ui::ComboBox();
    combo->add_item("English");
    combo->add_item("Spanish");
    combo->add_item("French");
    int32_t combo_sel = 0;
    combo->on_change = [&](int32_t i) { combo_sel = i; };

    /* 9. ListView */
    auto *list = new ui::ListView();
    list->set_fixed_height(96);
    for (int i = 0; i < 6; i++) {
        list->add_item(ui::String::format("Row %d", i).c_str());
    }
    int32_t activated_row = -1;
    list->on_activate = [&](int32_t idx) { activated_row = idx; };

    /* 10. TreeView */
    auto *tree = new ui::TreeView();
    tree->set_fixed_height(96);
    ui::TreeNode *docs = tree->add_root("Documents", "folder", false);
    docs->add_child("Readme.md", "file");
    docs->add_child("Notes.txt", "file");
    tree->add_root("Pictures", "folder", false);

    /* 11. TabView */
    auto *tabs = new ui::TabView();
    tabs->set_fixed_height(90);
    auto *page0 = new ui::Label("Page Zero");
    auto *page1 = new ui::Label("Page One");
    tabs->add_tab("General", page0);
    tabs->add_tab("Advanced", page1);

    body->add_child(combo);
    body->add_child(list);
    body->add_child(tree);
    body->add_child(tabs);

    root->add_child(menubar);
    root->add_child(body);
    host.set_root(root, true);
    host.layout(400, 480);

    /* ComboBox dropdown open + keyboard selection. */
    click_at(host, combo->bounds().x + 15, combo->bounds().y + 15);
    assert(combo->is_open());
    press_key(host, KEY_DOWN);
    press_key(host, KEY_ENTER);
    assert(!combo->is_open() && combo->selected_index() == 1 && combo_sel == 1);

    /* ListView keyboard nav & activate. */
    host.set_focus(list, true);
    press_key(host, KEY_DOWN);
    press_key(host, KEY_DOWN);
    assert(list->selected_index() == 1);
    press_key(host, KEY_ENTER);
    assert(activated_row == 1);

    /* TreeView expand/collapse via Right/Left arrows. */
    assert(tree->visible_row_count() == 2);
    host.set_focus(tree, true);
    press_key(host, KEY_DOWN);
    assert(tree->selected_node() == docs);
    press_key(host, KEY_RIGHT);
    assert(docs->expanded && tree->visible_row_count() == 4);
    press_key(host, KEY_LEFT);
    assert(!docs->expanded && tree->visible_row_count() == 2);

    /* TabView click & keyboard switching. */
    assert(tabs->active_tab() == 0 && page0->visible() && !page1->visible());
    host.set_focus(tabs, true);
    press_key(host, KEY_RIGHT);
    assert(tabs->active_tab() == 1 && !page0->visible() && page1->visible());

    /* MenuBar open + trigger "New" via keyboard. */
    click_at(host, menubar->bounds().x + 18, menubar->bounds().y + 12);
    assert(menubar->open_menu_index() == 0);
    press_key(host, KEY_DOWN);
    press_key(host, KEY_ENTER);
    assert(new_triggered == 1 && menubar->open_menu_index() == -1);

    /* 15. ContextMenu show_at + Esc dismiss. */
    ui::ContextMenu ctx_menu;
    int ctx_hits = 0;
    ctx_menu.add_item(ui::MenuItem::action("Copy", [&]() { ctx_hits++; }, "Ctrl+C"));
    ctx_menu.show_at(&host, 50, 50);
    assert(ctx_menu.is_open());
    press_key(host, KEY_DOWN);
    press_key(host, KEY_ENTER);
    assert(!ctx_menu.is_open() && ctx_hits == 1);

    /* 16. Dialog modal overlay + Enter confirms Primary + Esc cancels. */
    ui::Dialog dlg("Confirm Action", "Save changes to document?");
    ui::DialogResult dlg_res = ui::DialogResult::None;
    dlg.on_result = [&](ui::DialogResult r) { dlg_res = r; };
    dlg.show(&host);
    host.layout(400, 480);
    assert(dlg.is_open() && host.has_modal_overlay());

    /* Paint while Dialog is open to verify scrim + card rendering. */
    uint32_t *fb = static_cast<uint32_t *>(calloc(400 * 480, sizeof(uint32_t)));
    assert(fb != nullptr);
    gfx::Canvas canvas(fb, 400, 480);
    host.paint(canvas, canvas.bounds(), 120u);
    assert(count_non_bg_pixels(fb, 400, 480, 0) > 10000);
    free(fb);

    press_key(host, KEY_ESC);
    assert(!dlg.is_open() && dlg_res == ui::DialogResult::Cancel);

    dlg.show(&host);
    host.layout(400, 480);
    press_key(host, KEY_ENTER);
    assert(!dlg.is_open() && dlg_res == ui::DialogResult::Primary);

    /* Replacing Dialog custom body (remove_child + delete) clears host hover/capture/focus. */
    auto *body1 = new ui::Button("Replace me");
    dlg.set_content(body1);
    dlg.show(&host);
    host.layout(400, 480);
    ui::PointerEvent dlg_down{};
    dlg_down.kind = ui::PointerEventKind::Down;
    dlg_down.button = ui::MouseButton::Left;
    dlg_down.x = body1->bounds().x + body1->bounds().w / 2;
    dlg_down.y = body1->bounds().y + body1->bounds().h / 2;
    assert(host.dispatch_pointer(dlg_down));
    assert(host.hovered() == body1 && host.captured() == body1 && host.focused() == body1);

    auto *body2 = new ui::Button("Replacement");
    dlg.set_content(body2);
    assert(host.hovered() == nullptr && host.captured() == nullptr && host.focused() == nullptr);
    ui::PointerEvent dlg_up = dlg_down;
    dlg_up.kind = ui::PointerEventKind::Up;
    host.dispatch_pointer(dlg_up);
    press_key(host, KEY_ESC);
    assert(!dlg.is_open());
}

} // namespace

int main() {
    test_basic_controls();
    test_views_and_overlays();
    printf("[PASS] test_ui_widgets\n");
    return 0;
}
