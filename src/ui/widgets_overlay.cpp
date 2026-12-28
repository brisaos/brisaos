#include "widgets.hpp"
#include "theme.hpp"

#include <linux/input-event-codes.h>

namespace ui {

namespace {

constexpr int32_t MENU_ITEM_H = 30;
constexpr int32_t MENU_SEP_H = 9;
constexpr int32_t MENU_PAD = 4;

bool pt_in_rect(gfx::Rect r, int32_t x, int32_t y) {
    return !r.empty() && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

} // namespace

/* ---------------- 15. ContextMenu ---------------- */

ContextMenu::ContextMenu()
    : open_host_(nullptr), anchor_x_(0), anchor_y_(0), panel_rect_{0, 0, 0, 0}, hovered_idx_(-1),
      open_(false) {}

ContextMenu::~ContextMenu() {
    close();
}

void ContextMenu::add_item(MenuItem item) {
    items_.push_back(ui::move(item));
    invalidate();
}

void ContextMenu::clear_items() {
    items_.clear();
    hovered_idx_ = -1;
    invalidate();
}

void ContextMenu::show_at(WidgetHost *host, int32_t x, int32_t y) {
    if (!host || items_.empty()) {
        return;
    }
    close();
    open_host_ = host;
    anchor_x_ = x;
    anchor_y_ = y;
    hovered_idx_ = -1;
    open_ = true;
    set_visible(true);
    open_host_->push_overlay(this, true);
}

void ContextMenu::close() {
    if (!open_) {
        return;
    }
    open_ = false;
    hovered_idx_ = -1;
    if (open_host_) {
        WidgetHost *h = open_host_;
        open_host_ = nullptr;
        h->remove_overlay(this);
    }
    if (on_close) {
        on_close();
    }
}

void ContextMenu::trigger_item(int32_t index) {
    if (index < 0 || static_cast<size_t>(index) >= items_.size()) {
        return;
    }
    const MenuItem &it = items_[static_cast<size_t>(index)];
    if (it.separator || !it.enabled) {
        return;
    }
    Callback<void()> cb = it.on_trigger;
    close();
    if (cb) {
        cb();
    }
}

gfx::Rect ContextMenu::compute_panel_rect(int32_t host_w, int32_t host_h) const {
    int32_t w = 156;
    int32_t h = MENU_PAD * 2;
    for (size_t i = 0; i < items_.size(); i++) {
        if (items_[i].separator) {
            h += MENU_SEP_H;
        } else {
            gfx::TextMetrics lm = fonts().measure_style(TextStyle::Body, items_[i].label.c_str());
            int32_t sm_w = items_[i].shortcut.empty()
                               ? 0
                               : fonts().measure_style(TextStyle::Caption, items_[i].shortcut.c_str()).width + 20;
            w = ui::max(w, lm.width + sm_w + 32);
            h += MENU_ITEM_H;
        }
    }
    int32_t x = anchor_x_;
    int32_t y = anchor_y_;
    if (host_w > 0 && x + w > host_w) {
        x = ui::max(0, host_w - w);
    }
    if (host_h > 0 && y + h > host_h) {
        y = ui::max(0, host_h - h);
    }
    return gfx::Rect{x, y, w, h};
}

int32_t ContextMenu::item_at_point(int32_t x, int32_t y) const {
    if (!pt_in_rect(panel_rect_, x, y)) {
        return -1;
    }
    int32_t cy = panel_rect_.y + MENU_PAD;
    for (size_t i = 0; i < items_.size(); i++) {
        int32_t ih = items_[i].separator ? MENU_SEP_H : MENU_ITEM_H;
        if (y >= cy && y < cy + ih) {
            return items_[i].separator ? -1 : static_cast<int32_t>(i);
        }
        cy += ih;
    }
    return -1;
}

void ContextMenu::move_highlight(int32_t delta) {
    if (items_.empty()) {
        return;
    }
    int32_t n = static_cast<int32_t>(items_.size());
    int32_t cur = hovered_idx_;
    for (int32_t step = 0; step < n; step++) {
        cur = (cur < 0) ? (delta > 0 ? 0 : n - 1) : ((cur + delta) % n + n) % n;
        const MenuItem &it = items_[static_cast<size_t>(cur)];
        if (!it.separator && it.enabled) {
            hovered_idx_ = cur;
            invalidate();
            return;
        }
    }
}

Size ContextMenu::measure(Size available) {
    measured_size_ = available;
    return measured_size_;
}

void ContextMenu::arrange(gfx::Rect bounds) {
    bounds_ = bounds;
    layout_dirty_ = false;
    panel_rect_ = compute_panel_rect(bounds.w, bounds.h);
}

void ContextMenu::paint(PaintContext &ctx) {
    if (!open_) {
        return;
    }
    const WidgetPalette &pal = active_palette();
    const ThemeTokens &th = active_theme();
    draw_elevation_shadow(ctx.canvas(), ctx.to_phys_rect(panel_rect_),
                          ctx.to_phys(pal.radius_overlay), 3);
    draw_acrylic_surface(ctx.canvas(), ctx.to_phys_rect(panel_rect_),
                         ctx.to_phys(pal.radius_overlay), th);

    const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
    const gfx::Font *fc = fonts().get_style(TextStyle::Caption, ctx.scale_120());
    int32_t lh = f ? phys_to_logical(f->line_height(), ctx.scale_120()) : 16;
    int32_t clh = fc ? phys_to_logical(fc->line_height(), ctx.scale_120()) : 14;

    int32_t cy = panel_rect_.y + MENU_PAD;
    for (size_t i = 0; i < items_.size(); i++) {
        const MenuItem &it = items_[i];
        if (it.separator) {
            ctx.fill_rect(gfx::Rect{panel_rect_.x + 10, cy + MENU_SEP_H / 2,
                                    panel_rect_.w - 20, 1},
                          pal.divider);
            cy += MENU_SEP_H;
            continue;
        }
        gfx::Rect row{panel_rect_.x + MENU_PAD, cy, panel_rect_.w - MENU_PAD * 2, MENU_ITEM_H};
        if (static_cast<int32_t>(i) == hovered_idx_ && it.enabled) {
            ctx.fill_rounded_rect(row, 4, pal.ctrl_hover);
        }
        if (f) {
            ctx.draw_text(*f, row.x + 12, row.y + ui::max(0, (row.h - lh) / 2), it.label.c_str(),
                          it.enabled ? pal.text_primary : pal.text_disabled);
        }
        if (fc && !it.shortcut.empty()) {
            gfx::TextMetrics sm = fc->measure_text(it.shortcut.c_str());
            int32_t sw = phys_to_logical(sm.width, ctx.scale_120());
            ctx.draw_text(*fc, row.x + row.w - sw - 12, row.y + ui::max(0, (row.h - clh) / 2),
                          it.shortcut.c_str(), pal.text_secondary);
        }
        cy += MENU_ITEM_H;
    }
}

Widget *ContextMenu::hit_test(int32_t x, int32_t y) {
    return (open_ && pt_in_rect(bounds_, x, y)) ? this : nullptr;
}

bool ContextMenu::on_pointer(const PointerEvent &ev) {
    if (!open_) {
        return false;
    }
    if (ev.kind == PointerEventKind::Motion) {
        int32_t idx = item_at_point(ev.x, ev.y);
        if (idx != hovered_idx_) {
            hovered_idx_ = idx;
            invalidate();
        }
        return true;
    }
    if (ev.kind == PointerEventKind::Down) {
        int32_t idx = item_at_point(ev.x, ev.y);
        if (idx >= 0) {
            trigger_item(idx);
        } else {
            close();
        }
        return true;
    }
    return false;
}

bool ContextMenu::on_key(const KeyEvent &ev) {
    if (!open_ || ev.kind != KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_ESC) {
        close();
        return true;
    }
    if (ev.keycode == KEY_DOWN) {
        move_highlight(1);
        return true;
    }
    if (ev.keycode == KEY_UP) {
        move_highlight(-1);
        return true;
    }
    if (ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER || ev.keycode == KEY_SPACE) {
        if (hovered_idx_ >= 0) {
            trigger_item(hovered_idx_);
        }
        return true;
    }
    return false;
}

/* ---------------- 14. MenuBar ---------------- */

MenuBar::MenuBar() : hovered_idx_(-1), open_idx_(-1) {
    focusable_ = true;
}

MenuBar::~MenuBar() {
    close_menu();
    for (size_t i = 0; i < menus_.size(); i++) {
        delete menus_[i].popup;
    }
    menus_.clear();
}

int32_t MenuBar::add_menu(const char *title) {
    auto *pop = new ContextMenu();
    if (!pop) {
        return -1;
    }
    int32_t idx = static_cast<int32_t>(menus_.size());
    pop->on_close = [this, idx]() {
        if (open_idx_ == idx) {
            open_idx_ = -1;
            invalidate();
        }
    };
    menus_.push_back(TopMenu{String(title ? title : ""), pop, gfx::Rect{0, 0, 0, 0}});
    invalidate_layout();
    return idx;
}

void MenuBar::add_menu_item(int32_t menu_index, MenuItem item) {
    if (menu_index < 0 || static_cast<size_t>(menu_index) >= menus_.size()) {
        return;
    }
    menus_[static_cast<size_t>(menu_index)].popup->add_item(ui::move(item));
}

void MenuBar::open_menu(int32_t menu_index) {
    if (!host_ || menu_index < 0 || static_cast<size_t>(menu_index) >= menus_.size()) {
        return;
    }
    if (open_idx_ == menu_index) {
        return;
    }
    close_menu();
    open_idx_ = menu_index;
    TopMenu &tm = menus_[static_cast<size_t>(menu_index)];
    tm.popup->show_at(host_, tm.rect.x, tm.rect.y + tm.rect.h);
    invalidate();
}

void MenuBar::close_menu() {
    if (open_idx_ >= 0 && static_cast<size_t>(open_idx_) < menus_.size()) {
        int32_t prev = open_idx_;
        open_idx_ = -1;
        menus_[static_cast<size_t>(prev)].popup->close();
        invalidate();
    }
}

Size MenuBar::measure(Size available) {
    measured_size_ = apply_constraints(Size{available.w, BAR_HEIGHT});
    return measured_size_;
}

void MenuBar::arrange(gfx::Rect bounds) {
    bounds_ = bounds;
    layout_dirty_ = false;
    int32_t x = bounds.x + 6;
    for (size_t i = 0; i < menus_.size(); i++) {
        gfx::TextMetrics m = fonts().measure_style(TextStyle::Body, menus_[i].title.c_str());
        int32_t w = ui::max(44, m.width + 18);
        menus_[i].rect = gfx::Rect{x, bounds.y + 2, w, bounds.h - 4};
        x += w + 2;
    }
}

void MenuBar::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    ctx.fill_rect(bounds_, pal.window_bg);
    ctx.fill_rect(gfx::Rect{bounds_.x, bounds_.y + bounds_.h - 1, bounds_.w, 1}, pal.divider);

    const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
    int32_t lh = f ? phys_to_logical(f->line_height(), ctx.scale_120()) : 16;

    for (size_t i = 0; i < menus_.size(); i++) {
        int32_t idx = static_cast<int32_t>(i);
        gfx::Rect r = menus_[i].rect;
        if (idx == open_idx_) {
            ctx.fill_rounded_rect(r, 4, pal.ctrl_pressed);
        } else if (idx == hovered_idx_) {
            ctx.fill_rounded_rect(r, 4, pal.ctrl_hover);
        }
        if (f) {
            gfx::TextMetrics pm = f->measure_text(menus_[i].title.c_str());
            int32_t tw = phys_to_logical(pm.width, ctx.scale_120());
            ctx.draw_text(*f, r.x + ui::max(6, (r.w - tw) / 2), r.y + ui::max(0, (r.h - lh) / 2),
                          menus_[i].title.c_str(), pal.text_primary);
        }
    }
    if (focus_visible_) {
        draw_focus_indicator(ctx, bounds_, 2);
    }
}

bool MenuBar::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    int32_t hit = -1;
    for (size_t i = 0; i < menus_.size(); i++) {
        if (pt_in_rect(menus_[i].rect, ev.x, ev.y)) {
            hit = static_cast<int32_t>(i);
            break;
        }
    }
    if (ev.kind == PointerEventKind::Motion) {
        if (hit != hovered_idx_) {
            hovered_idx_ = hit;
            invalidate();
        }
        if (open_idx_ >= 0 && hit >= 0 && hit != open_idx_) {
            open_menu(hit);
        }
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left && hit >= 0) {
        if (open_idx_ == hit) {
            close_menu();
        } else {
            open_menu(hit);
        }
        return true;
    }
    return false;
}

bool MenuBar::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down || menus_.empty()) {
        return false;
    }
    int32_t n = static_cast<int32_t>(menus_.size());
    if (ev.keycode == KEY_RIGHT) {
        int32_t next = (hovered_idx_ < 0 ? 0 : (hovered_idx_ + 1) % n);
        hovered_idx_ = next;
        if (open_idx_ >= 0) open_menu(next);
        invalidate();
        return true;
    }
    if (ev.keycode == KEY_LEFT) {
        int32_t next = (hovered_idx_ <= 0 ? n - 1 : hovered_idx_ - 1);
        hovered_idx_ = next;
        if (open_idx_ >= 0) open_menu(next);
        invalidate();
        return true;
    }
    if (ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER || ev.keycode == KEY_SPACE || ev.keycode == KEY_DOWN) {
        open_menu(hovered_idx_ >= 0 ? hovered_idx_ : 0);
        return true;
    }
    return false;
}

/* ---------------- 16. Dialog ---------------- */

Dialog::Dialog(const char *title, const char *message)
    : title_(title ? title : ""), message_(message ? message : ""), primary_label_("OK"),
      secondary_label_("Cancel"), custom_body_(nullptr), primary_btn_(nullptr),
      secondary_btn_(nullptr), open_host_(nullptr), card_rect_{0, 0, 0, 0}, open_(false),
      last_result_(DialogResult::None) {
    primary_btn_ = new Button(primary_label_.c_str(), ButtonVariant::Accent);
    primary_btn_->on_click = [this]() { close(DialogResult::Primary); };
    add_child(primary_btn_);

    secondary_btn_ = new Button(secondary_label_.c_str(), ButtonVariant::Standard);
    secondary_btn_->on_click = [this]() { close(DialogResult::Secondary); };
    add_child(secondary_btn_);
}

Dialog::~Dialog() {
    close(DialogResult::None);
}

void Dialog::set_title(const char *title) {
    title_ = title ? title : "";
    invalidate();
}

void Dialog::set_message(const char *message) {
    message_ = message ? message : "";
    invalidate_layout();
}

void Dialog::set_buttons(const char *primary_label, const char *secondary_label) {
    primary_label_ = primary_label ? primary_label : "";
    secondary_label_ = secondary_label ? secondary_label : "";
    primary_btn_->set_label(primary_label_.c_str());
    primary_btn_->set_visible(!primary_label_.empty());
    secondary_btn_->set_label(secondary_label_.c_str());
    secondary_btn_->set_visible(!secondary_label_.empty());
    invalidate_layout();
}

void Dialog::set_content(Widget *custom_body) {
    if (custom_body_) {
        remove_child(custom_body_);
        delete custom_body_;
    }
    custom_body_ = custom_body;
    if (custom_body_) {
        add_child(custom_body_);
    }
    invalidate_layout();
}

void Dialog::show(WidgetHost *host) {
    if (!host || open_) {
        return;
    }
    open_host_ = host;
    open_ = true;
    last_result_ = DialogResult::None;
    set_visible(true);
    open_host_->push_overlay(this, true);
    if (primary_btn_ && primary_btn_->visible()) {
        open_host_->set_focus(primary_btn_, true);
    }
}

void Dialog::close(DialogResult result) {
    if (!open_) {
        return;
    }
    open_ = false;
    last_result_ = result;
    if (open_host_) {
        WidgetHost *h = open_host_;
        open_host_ = nullptr;
        h->remove_overlay(this);
    }
    if (result != DialogResult::None && on_result) {
        on_result(result);
    }
}

Size Dialog::measure(Size available) {
    measured_size_ = available;
    return measured_size_;
}

void Dialog::arrange(gfx::Rect bounds) {
    bounds_ = bounds;
    layout_dirty_ = false;

    int32_t card_w = ui::clamp(bounds.w - 48, 280, 420);
    int32_t body_h = 44;
    if (custom_body_ && custom_body_->visible()) {
        Size bs = custom_body_->measure(Size{card_w - 40, bounds.h - 160});
        body_h = ui::max(32, bs.h);
    } else if (!message_.empty()) {
        gfx::TextOptions opts;
        opts.max_width = card_w - 40;
        body_h = ui::max(28, fonts().measure_style(TextStyle::Body, message_.c_str(), opts).height);
    }
    int32_t card_h = 20 + 28 + 12 + body_h + 20 + 56;
    card_rect_ = gfx::Rect{bounds.x + (bounds.w - card_w) / 2, bounds.y + (bounds.h - card_h) / 2,
                           card_w, card_h};

    if (custom_body_ && custom_body_->visible()) {
        custom_body_->arrange(gfx::Rect{card_rect_.x + 20, card_rect_.y + 60, card_w - 40, body_h});
    }

    int32_t btn_y = card_rect_.y + card_rect_.h - 44;
    int32_t rx = card_rect_.x + card_rect_.w - 20;
    if (secondary_btn_ && secondary_btn_->visible()) {
        Size s = secondary_btn_->measure(Size{140, 32});
        rx -= s.w;
        secondary_btn_->arrange(gfx::Rect{rx, btn_y, s.w, s.h});
        rx -= 8;
    }
    if (primary_btn_ && primary_btn_->visible()) {
        Size s = primary_btn_->measure(Size{140, 32});
        rx -= s.w;
        primary_btn_->arrange(gfx::Rect{rx, btn_y, s.w, s.h});
    }
}

void Dialog::paint(PaintContext &ctx) {
    if (!open_) {
        return;
    }
    const WidgetPalette &pal = active_palette();
    ctx.fill_rect(bounds_, pal.scrim);

    /* Elevated card with footer band. */
    draw_elevation_shadow(ctx.canvas(), ctx.to_phys_rect(card_rect_),
                          ctx.to_phys(pal.radius_overlay), 4);
    ctx.fill_rounded_rect(card_rect_, pal.radius_overlay, pal.surface_bg);
    ctx.stroke_rounded_rect(card_rect_, pal.radius_overlay, pal.border_width, pal.ctrl_border);

    gfx::Rect footer{card_rect_.x + 1, card_rect_.y + card_rect_.h - 56, card_rect_.w - 2, 55};
    ctx.fill_rect(gfx::Rect{footer.x, footer.y, footer.w, 1}, pal.divider);
    ctx.fill_rounded_rect(gfx::Rect{footer.x, footer.y + 1, footer.w, footer.h - 1},
                          pal.radius_overlay - 1, pal.window_bg);

    const gfx::Font *ft = fonts().get_style(TextStyle::Subtitle, ctx.scale_120());
    if (ft && !title_.empty()) {
        ctx.draw_text(*ft, card_rect_.x + 20, card_rect_.y + 18, title_.c_str(), pal.text_primary);
    }

    if (!custom_body_ && !message_.empty()) {
        const gfx::Font *fb = fonts().get_style(TextStyle::Body, ctx.scale_120());
        if (fb) {
            gfx::TextOptions opts;
            opts.max_width = card_rect_.w - 40;
            ctx.draw_text(*fb, card_rect_.x + 20, card_rect_.y + 56, message_.c_str(),
                          pal.text_secondary, opts);
        }
    }

    paint_children(ctx);
}

Widget *Dialog::hit_test(int32_t x, int32_t y) {
    if (!open_ || !pt_in_rect(bounds_, x, y)) {
        return nullptr;
    }
    Widget *child_hit = hit_test_children(x, y);
    return child_hit ? child_hit : this;
}

bool Dialog::on_pointer(const PointerEvent &ev) {
    if (!open_) {
        return false;
    }
    if (ev.kind == PointerEventKind::Down && !pt_in_rect(card_rect_, ev.x, ev.y)) {
        close(DialogResult::Cancel);
        return true;
    }
    return true;
}

bool Dialog::on_key(const KeyEvent &ev) {
    if (!open_ || ev.kind != KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_ESC) {
        close(DialogResult::Cancel);
        return true;
    }
    if (ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER) {
        close(DialogResult::Primary);
        return true;
    }
    return false;
}

} // namespace ui
