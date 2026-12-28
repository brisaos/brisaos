#include "widgets.hpp"
#include "icons.hpp"
#include "theme.hpp"

#include <linux/input-event-codes.h>

namespace ui {

namespace {

bool pt_in_rect(gfx::Rect r, int32_t x, int32_t y) {
    return !r.empty() && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

void draw_chevron_down(PaintContext &ctx, int32_t cx, int32_t cy, int32_t sz, gfx::Color c) {
    int32_t half = sz / 2;
    ctx.draw_line_aa(cx - half, cy - half / 2, cx, cy + half / 2, c);
    ctx.draw_line_aa(cx, cy + half / 2, cx + half, cy - half / 2, c);
}

void draw_chevron_right(PaintContext &ctx, int32_t cx, int32_t cy, int32_t sz, gfx::Color c) {
    int32_t half = sz / 2;
    ctx.draw_line_aa(cx - half / 2, cy - half, cx + half / 2, cy, c);
    ctx.draw_line_aa(cx + half / 2, cy, cx - half / 2, cy + half, c);
}

} // namespace

/* ---------------- 8. ComboBox ---------------- */

class ComboBox::DropdownOverlay : public Widget {
  public:
    explicit DropdownOverlay(ComboBox *owner)
        : owner_(owner), hovered_idx_(-1), panel_{0, 0, 0, 0} {}

    void set_hovered(int32_t idx) {
        if (hovered_idx_ != idx) {
            hovered_idx_ = idx;
            invalidate();
        }
    }
    int32_t hovered() const { return hovered_idx_; }

    void arrange(gfx::Rect bounds) override {
        bounds_ = bounds;
        layout_dirty_ = false;
        int32_t row_h = 30;
        int32_t pad = 4;
        int32_t w = ui::max(owner_->bounds().w, 120);
        int32_t h = static_cast<int32_t>(owner_->items_.size()) * row_h + pad * 2;
        int32_t x = owner_->bounds().x;
        int32_t y = owner_->bounds().y + owner_->bounds().h + 2;
        if (y + h > bounds.y + bounds.h && owner_->bounds().y - h - 2 >= bounds.y) {
            y = owner_->bounds().y - h - 2;
        }
        if (x + w > bounds.x + bounds.w) {
            x = ui::max(bounds.x, bounds.x + bounds.w - w);
        }
        panel_ = gfx::Rect{x, y, w, h};
    }

    void paint(PaintContext &ctx) override {
        const WidgetPalette &pal = active_palette();
        const ThemeTokens &th = active_theme();
        draw_elevation_shadow(ctx.canvas(), ctx.to_phys_rect(panel_),
                              ctx.to_phys(pal.radius_overlay), 2);
        draw_acrylic_surface(ctx.canvas(), ctx.to_phys_rect(panel_),
                             ctx.to_phys(pal.radius_overlay), th);

        const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
        int32_t row_h = 30;
        int32_t pad = 4;
        int32_t lh = f ? phys_to_logical(f->line_height(), ctx.scale_120()) : 16;

        for (size_t i = 0; i < owner_->items_.size(); i++) {
            int32_t idx = static_cast<int32_t>(i);
            gfx::Rect row{panel_.x + pad, panel_.y + pad + idx * row_h, panel_.w - pad * 2, row_h};
            if (idx == owner_->selected_) {
                ctx.fill_rounded_rect(row, 4, pal.selection_bg);
                ctx.fill_rounded_rect(gfx::Rect{row.x + 2, row.y + 6, 3, row.h - 12}, 2, pal.accent);
            } else if (idx == hovered_idx_) {
                ctx.fill_rounded_rect(row, 4, pal.ctrl_hover);
            }
            if (f) {
                ctx.draw_text(*f, row.x + 12, row.y + ui::max(0, (row.h - lh) / 2),
                              owner_->items_[i].c_str(), pal.text_primary);
            }
        }
    }

    Widget *hit_test(int32_t x, int32_t y) override {
        return pt_in_rect(bounds_, x, y) ? this : nullptr;
    }

    bool on_pointer(const PointerEvent &ev) override {
        int32_t row_h = 30;
        int32_t pad = 4;
        if (ev.kind == PointerEventKind::Motion) {
            if (pt_in_rect(panel_, ev.x, ev.y)) {
                int32_t idx = (ev.y - (panel_.y + pad)) / row_h;
                if (idx >= 0 && idx < static_cast<int32_t>(owner_->items_.size())) {
                    set_hovered(idx);
                } else {
                    set_hovered(-1);
                }
            } else {
                set_hovered(-1);
            }
            return true;
        }
        if (ev.kind == PointerEventKind::Down) {
            if (pt_in_rect(panel_, ev.x, ev.y)) {
                int32_t idx = (ev.y - (panel_.y + pad)) / row_h;
                if (idx >= 0 && idx < static_cast<int32_t>(owner_->items_.size())) {
                    owner_->set_selected_index(idx);
                }
            }
            owner_->close_dropdown();
            return true;
        }
        return false;
    }

    bool on_key(const KeyEvent &ev) override {
        if (ev.kind != KeyEventKind::Down) {
            return false;
        }
        int32_t n = static_cast<int32_t>(owner_->items_.size());
        if (ev.keycode == KEY_ESC) {
            owner_->close_dropdown();
            return true;
        }
        if (ev.keycode == KEY_DOWN && n > 0) {
            int32_t cur = hovered_idx_ >= 0 ? hovered_idx_ : owner_->selected_;
            set_hovered((cur + 1) % n);
            return true;
        }
        if (ev.keycode == KEY_UP && n > 0) {
            int32_t cur = hovered_idx_ >= 0 ? hovered_idx_ : owner_->selected_;
            set_hovered((cur - 1 + n) % n);
            return true;
        }
        if (ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER || ev.keycode == KEY_SPACE) {
            if (hovered_idx_ >= 0 && hovered_idx_ < n) {
                owner_->set_selected_index(hovered_idx_);
            }
            owner_->close_dropdown();
            return true;
        }
        return false;
    }

  private:
    ComboBox *owner_;
    int32_t hovered_idx_;
    gfx::Rect panel_;
};

ComboBox::ComboBox() : selected_(-1), open_(false), overlay_(nullptr) {
    focusable_ = true;
    padding_ = Insets{6, 10, 6, 10};
}

ComboBox::~ComboBox() {
    close_dropdown();
    delete overlay_;
    overlay_ = nullptr;
}

void ComboBox::add_item(const char *text) {
    items_.push_back(String(text ? text : ""));
    if (selected_ < 0) {
        selected_ = 0;
    }
    invalidate_layout();
    invalidate();
}

void ComboBox::clear_items() {
    close_dropdown();
    items_.clear();
    selected_ = -1;
    invalidate();
}

void ComboBox::set_selected_index(int32_t index) {
    if (items_.empty()) {
        selected_ = -1;
        return;
    }
    int32_t c = ui::clamp(index, 0, static_cast<int32_t>(items_.size()) - 1);
    if (c != selected_) {
        selected_ = c;
        invalidate();
        if (on_change) {
            on_change(selected_);
        }
    }
}

const char *ComboBox::selected_text() const {
    if (selected_ >= 0 && static_cast<size_t>(selected_) < items_.size()) {
        return items_[static_cast<size_t>(selected_)].c_str();
    }
    return "";
}

void ComboBox::open_dropdown() {
    if (open_ || items_.empty() || !host_) {
        return;
    }
    if (!overlay_) {
        overlay_ = new DropdownOverlay(this);
    }
    overlay_->set_hovered(selected_);
    open_ = true;
    host_->push_overlay(overlay_, true);
    invalidate();
}

void ComboBox::close_dropdown() {
    if (!open_) {
        return;
    }
    open_ = false;
    if (host_ && overlay_) {
        host_->remove_overlay(overlay_);
    }
    invalidate();
}

Size ComboBox::measure(Size available) {
    (void)available;
    int32_t max_w = 100;
    int32_t text_h = 18;
    for (size_t i = 0; i < items_.size(); i++) {
        gfx::TextMetrics m = fonts().measure_style(TextStyle::Body, items_[i].c_str());
        max_w = ui::max(max_w, m.width + 24);
        text_h = ui::max(text_h, m.height);
    }
    measured_size_ =
        apply_constraints(Size{max_w + padding_.horiz(), ui::max(32, text_h + padding_.vert())});
    return measured_size_;
}

void ComboBox::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    bool en = effectively_enabled();
    gfx::Color bg = !en ? pal.ctrl_disabled : (hovered_ || open_ ? pal.ctrl_hover : pal.ctrl_fill);
    ctx.fill_rounded_rect(bounds_, pal.radius_ctrl, bg);
    ctx.stroke_rounded_rect(bounds_, pal.radius_ctrl, pal.border_width,
                            open_ ? pal.accent : (en ? pal.ctrl_border : pal.divider));

    const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
    gfx::Rect cb = content_bounds();
    if (f && selected_ >= 0) {
        int32_t lh = phys_to_logical(f->line_height(), ctx.scale_120());
        gfx::Rect text_clip{cb.x, cb.y, ui::max(0, cb.w - 18), cb.h};
        if (ctx.push_clip(text_clip)) {
            ctx.draw_text(*f, cb.x, cb.y + ui::max(0, (cb.h - lh) / 2), selected_text(),
                          en ? pal.text_primary : pal.text_disabled);
            ctx.pop_clip();
        }
    }
    draw_chevron_down(ctx, bounds_.x + bounds_.w - 14, bounds_.y + bounds_.h / 2, 8,
                      en ? pal.text_secondary : pal.text_disabled);

    if (focus_visible_) {
        draw_focus_indicator(ctx, bounds_, pal.radius_ctrl);
    }
}

bool ComboBox::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        if (open_) {
            close_dropdown();
        } else {
            open_dropdown();
        }
        return true;
    }
    return false;
}

bool ComboBox::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down) {
        return false;
    }
    if (open_ && overlay_) {
        return overlay_->on_key(ev);
    }
    if (ev.keycode == KEY_SPACE || ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER ||
        ((ev.modifiers & MOD_ALT) && ev.keycode == KEY_DOWN)) {
        open_dropdown();
        return true;
    }
    if (ev.keycode == KEY_DOWN && !items_.empty()) {
        set_selected_index(selected_ + 1);
        return true;
    }
    if (ev.keycode == KEY_UP && !items_.empty()) {
        set_selected_index(selected_ - 1);
        return true;
    }
    return false;
}

void ComboBox::on_hover_changed(bool) {
    invalidate();
}

/* ---------------- 9. ListView ---------------- */

ListView::ListView()
    : selected_(-1), hovered_row_(-1), row_height_(32), scroll_y_(0) {
    focusable_ = true;
    padding_ = Insets::all(4);
}

void ListView::add_item(const char *text, const char *icon_name) {
    items_.push_back(Item{String(text ? text : ""), String(icon_name ? icon_name : "")});
    invalidate();
}

void ListView::clear_items() {
    items_.clear();
    selected_ = -1;
    hovered_row_ = -1;
    scroll_y_ = 0;
    invalidate();
}

void ListView::set_row_height(int32_t h) {
    row_height_ = ui::max(20, h);
    invalidate();
}

void ListView::set_selected_index(int32_t index) {
    if (items_.empty()) {
        selected_ = -1;
        return;
    }
    int32_t c = ui::clamp(index, 0, static_cast<int32_t>(items_.size()) - 1);
    if (c != selected_) {
        selected_ = c;
        ensure_visible(selected_);
        invalidate();
        if (on_select) {
            on_select(selected_);
        }
    }
}

void ListView::ensure_visible(int32_t index) {
    gfx::Rect cb = content_bounds();
    if (cb.h <= 0 || index < 0) {
        return;
    }
    int32_t top = index * row_height_;
    int32_t bot = top + row_height_;
    if (top < scroll_y_) {
        scroll_y_ = top;
    } else if (bot > scroll_y_ + cb.h) {
        scroll_y_ = bot - cb.h;
    }
    int32_t max_s = ui::max(0, static_cast<int32_t>(items_.size()) * row_height_ - cb.h);
    scroll_y_ = ui::clamp(scroll_y_, 0, max_s);
}

Size ListView::measure(Size available) {
    (void)available;
    int32_t h = ui::clamp(static_cast<int32_t>(items_.size()) * row_height_ + padding_.vert(), 64,
                          200);
    measured_size_ = apply_constraints(Size{200, h});
    return measured_size_;
}

void ListView::arrange(gfx::Rect bounds) {
    bounds_ = bounds;
    layout_dirty_ = false;
    gfx::Rect cb = content_bounds();
    int32_t max_s = ui::max(0, static_cast<int32_t>(items_.size()) * row_height_ - cb.h);
    scroll_y_ = ui::clamp(scroll_y_, 0, max_s);
}

void ListView::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    ctx.fill_rounded_rect(bounds_, pal.radius_ctrl, pal.surface_bg);
    ctx.stroke_rounded_rect(bounds_, pal.radius_ctrl, pal.border_width, pal.ctrl_border);

    gfx::Rect cb = content_bounds();
    const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
    int32_t lh = f ? phys_to_logical(f->line_height(), ctx.scale_120()) : 16;

    if (ctx.push_clip(cb)) {
        for (size_t i = 0; i < items_.size(); i++) {
            int32_t idx = static_cast<int32_t>(i);
            int32_t ry = cb.y + idx * row_height_ - scroll_y_;
            if (ry + row_height_ <= cb.y || ry >= cb.y + cb.h) {
                continue;
            }
            gfx::Rect row{cb.x, ry, cb.w, row_height_ - 2};
            if (idx == selected_) {
                ctx.fill_rounded_rect(row, 4, pal.selection_bg);
                ctx.fill_rounded_rect(gfx::Rect{row.x + 2, row.y + 6, 3, row.h - 12}, 2, pal.accent);
            } else if (idx == hovered_row_) {
                ctx.fill_rounded_rect(row, 4, pal.ctrl_hover);
            }
            int32_t text_x = row.x + 12;
            gfx::Color fg = effectively_enabled() ? pal.text_primary : pal.text_disabled;
            if (!items_[i].icon.empty()) {
                icons().draw(ctx, items_[i].icon.c_str(), text_x,
                             row.y + ui::max(0, (row.h - 16) / 2), 16, fg);
                text_x += 22;
            }
            if (f) {
                ctx.draw_text(*f, text_x, row.y + ui::max(0, (row.h - lh) / 2),
                              items_[i].text.c_str(), fg);
            }
        }
        ctx.pop_clip();
    }

    if (focus_visible_) {
        draw_focus_indicator(ctx, bounds_, pal.radius_ctrl);
    }
}

bool ListView::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    gfx::Rect cb = content_bounds();
    int32_t idx = (ev.y - cb.y + scroll_y_) / row_height_;
    bool valid = pt_in_rect(cb, ev.x, ev.y) && idx >= 0 && idx < static_cast<int32_t>(items_.size());
    if (ev.kind == PointerEventKind::Motion) {
        int32_t next = valid ? idx : -1;
        if (next != hovered_row_) {
            hovered_row_ = next;
            invalidate();
        }
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left && valid) {
        set_selected_index(idx);
        if (ev.click_count >= 2 && on_activate) {
            on_activate(idx);
        }
        return true;
    }
    return false;
}

bool ListView::on_wheel(const WheelEvent &ev) {
    gfx::Rect cb = content_bounds();
    int32_t max_s = ui::max(0, static_cast<int32_t>(items_.size()) * row_height_ - cb.h);
    if (max_s <= 0 || ev.dy == 0) {
        return false;
    }
    int32_t delta = (ev.dy > 0 ? row_height_ : -row_height_);
    int32_t next = ui::clamp(scroll_y_ + delta, 0, max_s);
    if (next != scroll_y_) {
        scroll_y_ = next;
        invalidate();
        return true;
    }
    return false;
}

bool ListView::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down || items_.empty()) {
        return false;
    }
    int32_t n = static_cast<int32_t>(items_.size());
    if (ev.keycode == KEY_DOWN) {
        set_selected_index(selected_ < 0 ? 0 : ui::min(n - 1, selected_ + 1));
        return true;
    }
    if (ev.keycode == KEY_UP) {
        set_selected_index(selected_ <= 0 ? 0 : selected_ - 1);
        return true;
    }
    if (ev.keycode == KEY_HOME) {
        set_selected_index(0);
        return true;
    }
    if (ev.keycode == KEY_END) {
        set_selected_index(n - 1);
        return true;
    }
    if ((ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER || ev.keycode == KEY_SPACE) && selected_ >= 0) {
        if (on_activate) {
            on_activate(selected_);
        }
        return true;
    }
    return false;
}

void ListView::on_hover_changed(bool hovered) {
    if (!hovered) {
        hovered_row_ = -1;
        invalidate();
    }
}

/* ---------------- 10. TreeView ---------------- */

TreeNode::~TreeNode() {
    for (size_t i = 0; i < children.size(); i++) {
        delete children[i];
    }
    children.clear();
}

TreeNode *TreeNode::add_child(const char *text, const char *ico, bool exp) {
    TreeNode *n = new TreeNode(text, ico, exp);
    if (!n || !children.push_back(n)) {
        delete n;
        return nullptr;
    }
    return n;
}

TreeView::TreeView()
    : flat_dirty_(true), selected_(nullptr), hovered_idx_(-1), row_height_(28), scroll_y_(0) {
    focusable_ = true;
    padding_ = Insets::all(4);
}

TreeView::~TreeView() {
    clear();
}

TreeNode *TreeView::add_root(const char *label, const char *icon, bool expanded) {
    TreeNode *n = new TreeNode(label, icon, expanded);
    if (!n || !roots_.push_back(n)) {
        delete n;
        return nullptr;
    }
    flat_dirty_ = true;
    invalidate();
    return n;
}

void TreeView::clear() {
    for (size_t i = 0; i < roots_.size(); i++) {
        delete roots_[i];
    }
    roots_.clear();
    flat_.clear();
    flat_dirty_ = true;
    selected_ = nullptr;
    hovered_idx_ = -1;
    scroll_y_ = 0;
    invalidate();
}

void TreeView::flatten_node(TreeNode *n, int32_t depth) const {
    if (!n) {
        return;
    }
    flat_.push_back(FlatRow{n, depth});
    if (n->expanded) {
        for (size_t i = 0; i < n->children.size(); i++) {
            flatten_node(n->children[i], depth + 1);
        }
    }
}

void TreeView::rebuild_flat() const {
    if (!flat_dirty_) {
        return;
    }
    flat_.clear();
    for (size_t i = 0; i < roots_.size(); i++) {
        flatten_node(roots_[i], 0);
    }
    flat_dirty_ = false;
}

size_t TreeView::visible_row_count() const {
    rebuild_flat();
    return flat_.size();
}

void TreeView::select_node(TreeNode *node) {
    if (selected_ != node) {
        selected_ = node;
        invalidate();
        if (on_select) {
            on_select(selected_);
        }
    }
}

void TreeView::set_expanded(TreeNode *node, bool expanded) {
    if (node && node->expanded != expanded) {
        node->expanded = expanded;
        flat_dirty_ = true;
        invalidate();
    }
}

Size TreeView::measure(Size available) {
    (void)available;
    rebuild_flat();
    int32_t h = ui::clamp(static_cast<int32_t>(flat_.size()) * row_height_ + padding_.vert(), 64,
                          220);
    measured_size_ = apply_constraints(Size{200, h});
    return measured_size_;
}

void TreeView::arrange(gfx::Rect bounds) {
    bounds_ = bounds;
    layout_dirty_ = false;
    rebuild_flat();
    gfx::Rect cb = content_bounds();
    int32_t max_s = ui::max(0, static_cast<int32_t>(flat_.size()) * row_height_ - cb.h);
    scroll_y_ = ui::clamp(scroll_y_, 0, max_s);
}

void TreeView::paint(PaintContext &ctx) {
    rebuild_flat();
    const WidgetPalette &pal = active_palette();
    ctx.fill_rounded_rect(bounds_, pal.radius_ctrl, pal.surface_bg);
    ctx.stroke_rounded_rect(bounds_, pal.radius_ctrl, pal.border_width, pal.ctrl_border);

    gfx::Rect cb = content_bounds();
    const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
    int32_t lh = f ? phys_to_logical(f->line_height(), ctx.scale_120()) : 16;

    if (ctx.push_clip(cb)) {
        for (size_t i = 0; i < flat_.size(); i++) {
            int32_t idx = static_cast<int32_t>(i);
            int32_t ry = cb.y + idx * row_height_ - scroll_y_;
            if (ry + row_height_ <= cb.y || ry >= cb.y + cb.h) {
                continue;
            }
            const FlatRow &fr = flat_[i];
            gfx::Rect row{cb.x, ry, cb.w, row_height_ - 2};
            if (fr.node == selected_) {
                ctx.fill_rounded_rect(row, 4, pal.selection_bg);
                ctx.fill_rounded_rect(gfx::Rect{row.x + 2, row.y + 5, 3, row.h - 10}, 2, pal.accent);
            } else if (idx == hovered_idx_) {
                ctx.fill_rounded_rect(row, 4, pal.ctrl_hover);
            }
            int32_t indent = 10 + fr.depth * 16;
            if (!fr.node->children.empty()) {
                int32_t cx = row.x + indent + 4;
                int32_t cy = row.y + row.h / 2;
                if (fr.node->expanded) {
                    draw_chevron_down(ctx, cx, cy, 6, pal.text_secondary);
                } else {
                    draw_chevron_right(ctx, cx, cy, 6, pal.text_secondary);
                }
            }
            int32_t label_x = row.x + indent + 16;
            if (!fr.node->icon.empty()) {
                icons().draw(ctx, fr.node->icon.c_str(), label_x,
                             row.y + ui::max(0, (row.h - 16) / 2), 16, pal.text_secondary);
                label_x += 20;
            }
            if (f) {
                ctx.draw_text(*f, label_x, row.y + ui::max(0, (row.h - lh) / 2),
                              fr.node->label.c_str(), pal.text_primary);
            }
        }
        ctx.pop_clip();
    }

    if (focus_visible_) {
        draw_focus_indicator(ctx, bounds_, pal.radius_ctrl);
    }
}

bool TreeView::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    rebuild_flat();
    gfx::Rect cb = content_bounds();
    int32_t idx = (ev.y - cb.y + scroll_y_) / row_height_;
    bool valid = pt_in_rect(cb, ev.x, ev.y) && idx >= 0 && idx < static_cast<int32_t>(flat_.size());
    if (ev.kind == PointerEventKind::Motion) {
        int32_t next = valid ? idx : -1;
        if (next != hovered_idx_) {
            hovered_idx_ = next;
            invalidate();
        }
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left && valid) {
        const FlatRow &fr = flat_[static_cast<size_t>(idx)];
        int32_t chev_right = cb.x + 10 + fr.depth * 16 + 14;
        if (!fr.node->children.empty() && (ev.x <= chev_right || ev.click_count >= 2)) {
            set_expanded(fr.node, !fr.node->expanded);
        }
        select_node(fr.node);
        return true;
    }
    return false;
}

bool TreeView::on_wheel(const WheelEvent &ev) {
    rebuild_flat();
    gfx::Rect cb = content_bounds();
    int32_t max_s = ui::max(0, static_cast<int32_t>(flat_.size()) * row_height_ - cb.h);
    if (max_s <= 0 || ev.dy == 0) {
        return false;
    }
    int32_t next = ui::clamp(scroll_y_ + (ev.dy > 0 ? row_height_ : -row_height_), 0, max_s);
    if (next != scroll_y_) {
        scroll_y_ = next;
        invalidate();
        return true;
    }
    return false;
}

bool TreeView::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down) {
        return false;
    }
    rebuild_flat();
    if (flat_.empty()) {
        return false;
    }
    int32_t cur = -1;
    for (size_t i = 0; i < flat_.size(); i++) {
        if (flat_[i].node == selected_) {
            cur = static_cast<int32_t>(i);
            break;
        }
    }
    if (ev.keycode == KEY_DOWN) {
        int32_t next = (cur < 0) ? 0 : ui::min(static_cast<int32_t>(flat_.size()) - 1, cur + 1);
        select_node(flat_[static_cast<size_t>(next)].node);
        return true;
    }
    if (ev.keycode == KEY_UP) {
        int32_t next = (cur <= 0) ? 0 : cur - 1;
        select_node(flat_[static_cast<size_t>(next)].node);
        return true;
    }
    if (ev.keycode == KEY_RIGHT && cur >= 0) {
        TreeNode *n = flat_[static_cast<size_t>(cur)].node;
        if (!n->children.empty() && !n->expanded) {
            set_expanded(n, true);
        }
        return true;
    }
    if (ev.keycode == KEY_LEFT && cur >= 0) {
        TreeNode *n = flat_[static_cast<size_t>(cur)].node;
        if (!n->children.empty() && n->expanded) {
            set_expanded(n, false);
        }
        return true;
    }
    return false;
}

/* ---------------- 11. TabView ---------------- */

TabView::TabView() : active_(-1), hovered_tab_(-1) {
    focusable_ = true;
}

int32_t TabView::add_tab(const char *title, Widget *content) {
    if (!content) {
        return -1;
    }
    add_child(content);
    int32_t idx = static_cast<int32_t>(tabs_.size());
    tabs_.push_back(TabEntry{String(title ? title : ""), content, gfx::Rect{0, 0, 0, 0}});
    if (active_ < 0) {
        active_ = 0;
        content->set_visible(true);
    } else {
        content->set_visible(false);
    }
    invalidate_layout();
    return idx;
}

void TabView::set_active_tab(int32_t index) {
    if (tabs_.empty()) {
        return;
    }
    int32_t c = ui::clamp(index, 0, static_cast<int32_t>(tabs_.size()) - 1);
    if (c == active_) {
        return;
    }
    active_ = c;
    for (size_t i = 0; i < tabs_.size(); i++) {
        tabs_[i].content->set_visible(static_cast<int32_t>(i) == active_);
    }
    invalidate_layout();
    invalidate();
    if (on_change) {
        on_change(active_);
    }
}

Size TabView::measure(Size available) {
    int32_t inner_w = ui::max(0, available.w - padding_.horiz());
    int32_t inner_h = ui::max(0, available.h - padding_.vert() - TAB_BAR_HEIGHT);
    int32_t cw = 120;
    int32_t ch = 40;
    if (active_ >= 0 && static_cast<size_t>(active_) < tabs_.size()) {
        Size s = tabs_[static_cast<size_t>(active_)].content->measure(Size{inner_w, inner_h});
        cw = ui::max(cw, s.w);
        ch = ui::max(ch, s.h);
    }
    measured_size_ = apply_constraints(
        Size{cw + padding_.horiz(), ch + TAB_BAR_HEIGHT + padding_.vert()});
    return measured_size_;
}

void TabView::arrange(gfx::Rect bounds) {
    bounds_ = bounds;
    layout_dirty_ = false;
    gfx::Rect cb = content_bounds();

    int32_t tx = cb.x;
    for (size_t i = 0; i < tabs_.size(); i++) {
        gfx::TextMetrics m = fonts().measure_style(TextStyle::Body, tabs_[i].title.c_str());
        int32_t tw = ui::max(72, m.width + 24);
        tabs_[i].header_rect = gfx::Rect{tx, cb.y, tw, TAB_BAR_HEIGHT};
        tx += tw + 2;
    }

    gfx::Rect page_rect{cb.x, cb.y + TAB_BAR_HEIGHT, cb.w, ui::max(0, cb.h - TAB_BAR_HEIGHT)};
    if (active_ >= 0 && static_cast<size_t>(active_) < tabs_.size()) {
        tabs_[static_cast<size_t>(active_)].content->measure(Size{page_rect.w, page_rect.h});
        tabs_[static_cast<size_t>(active_)].content->arrange(page_rect);
    }
}

void TabView::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    gfx::Rect cb = content_bounds();
    const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
    int32_t lh = f ? phys_to_logical(f->line_height(), ctx.scale_120()) : 16;

    /* Divider under tab strip. */
    ctx.fill_rect(gfx::Rect{cb.x, cb.y + TAB_BAR_HEIGHT - 1, cb.w, 1}, pal.divider);

    for (size_t i = 0; i < tabs_.size(); i++) {
        int32_t idx = static_cast<int32_t>(i);
        gfx::Rect hr = tabs_[i].header_rect;
        bool is_active = (idx == active_);
        if (is_active) {
            ctx.fill_rounded_rect(gfx::Rect{hr.x, hr.y + 2, hr.w, hr.h - 2}, 4, pal.surface_bg);
            ctx.fill_rounded_rect(gfx::Rect{hr.x + 12, hr.y + hr.h - 3, hr.w - 24, 3}, 1,
                                  pal.accent);
        } else if (idx == hovered_tab_) {
            ctx.fill_rounded_rect(gfx::Rect{hr.x, hr.y + 4, hr.w, hr.h - 6}, 4, pal.ctrl_hover);
        }
        if (f) {
            gfx::TextMetrics pm = f->measure_text(tabs_[i].title.c_str());
            int32_t tw = phys_to_logical(pm.width, ctx.scale_120());
            ctx.draw_text(*f, hr.x + ui::max(8, (hr.w - tw) / 2),
                          hr.y + ui::max(0, (hr.h - lh) / 2), tabs_[i].title.c_str(),
                          is_active ? pal.text_primary : pal.text_secondary);
        }
    }

    if (active_ >= 0 && static_cast<size_t>(active_) < tabs_.size()) {
        tabs_[static_cast<size_t>(active_)].content->paint(ctx);
    }

    if (focus_visible_) {
        draw_focus_indicator(ctx, gfx::Rect{cb.x, cb.y, cb.w, TAB_BAR_HEIGHT}, pal.radius_ctrl);
    }
}

Widget *TabView::hit_test(int32_t x, int32_t y) {
    if (!visible_ || !pt_in_rect(bounds_, x, y)) {
        return nullptr;
    }
    for (size_t i = 0; i < tabs_.size(); i++) {
        if (pt_in_rect(tabs_[i].header_rect, x, y)) {
            return this;
        }
    }
    if (active_ >= 0 && static_cast<size_t>(active_) < tabs_.size()) {
        Widget *hit = tabs_[static_cast<size_t>(active_)].content->hit_test(x, y);
        if (hit) {
            return hit;
        }
    }
    return this;
}

bool TabView::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    if (ev.kind == PointerEventKind::Motion) {
        int32_t next = -1;
        for (size_t i = 0; i < tabs_.size(); i++) {
            if (pt_in_rect(tabs_[i].header_rect, ev.x, ev.y)) {
                next = static_cast<int32_t>(i);
                break;
            }
        }
        if (next != hovered_tab_) {
            hovered_tab_ = next;
            invalidate();
        }
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        for (size_t i = 0; i < tabs_.size(); i++) {
            if (pt_in_rect(tabs_[i].header_rect, ev.x, ev.y)) {
                set_active_tab(static_cast<int32_t>(i));
                return true;
            }
        }
    }
    return false;
}

bool TabView::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down || tabs_.empty()) {
        return false;
    }
    int32_t n = static_cast<int32_t>(tabs_.size());
    if (ev.keycode == KEY_RIGHT || ((ev.modifiers & MOD_CTRL) && !(ev.modifiers & MOD_SHIFT) && ev.keycode == KEY_TAB)) {
        set_active_tab((active_ + 1) % n);
        return true;
    }
    if (ev.keycode == KEY_LEFT || ((ev.modifiers & MOD_CTRL) && (ev.modifiers & MOD_SHIFT) && ev.keycode == KEY_TAB)) {
        set_active_tab((active_ - 1 + n) % n);
        return true;
    }
    return false;
}

} // namespace ui
