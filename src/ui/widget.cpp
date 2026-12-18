#include "widget.hpp"
#include "a11y.hpp"
#include "app.hpp"

#include <linux/input-event-codes.h>
#include <string.h>

namespace ui {

namespace {

bool rect_contains(gfx::Rect r, int32_t x, int32_t y) {
    return !r.empty() && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

bool is_descendant_of(const Widget *node, const Widget *ancestor) {
    const Widget *cur = node;
    while (cur) {
        if (cur == ancestor) {
            return true;
        }
        cur = cur->parent();
    }
    return false;
}

} // namespace

/* ---------------- PaintContext ---------------- */

PaintContext::PaintContext(gfx::Canvas &canvas, uint32_t scale_120, gfx::Rect dirty_phys)
    : canvas_(canvas), scale_120_(scale_120 > 0 ? scale_120 : 120u), clip_depth_(0) {
    gfx::Rect init_phys = dirty_phys.empty() ? canvas.bounds() : dirty_phys.intersect(canvas.bounds());
    canvas_.set_clip(init_phys);
    int32_t lx0 = phys_to_logical(init_phys.x, scale_120_);
    int32_t ly0 = phys_to_logical(init_phys.y, scale_120_);
    int32_t lx1 = phys_to_logical(init_phys.x + init_phys.w + 1, scale_120_) + 1;
    int32_t ly1 = phys_to_logical(init_phys.y + init_phys.h + 1, scale_120_) + 1;
    clip_logical_ = gfx::Rect{lx0, ly0, ui::max(0, lx1 - lx0), ui::max(0, ly1 - ly0)};
}

gfx::Rect PaintContext::to_phys_rect(gfx::Rect logical) const {
    if (logical.empty()) {
        return gfx::Rect{0, 0, 0, 0};
    }
    int32_t x0 = scale_to_phys(logical.x, scale_120_);
    int32_t y0 = scale_to_phys(logical.y, scale_120_);
    int32_t x1 = scale_to_phys(logical.x + logical.w, scale_120_);
    int32_t y1 = scale_to_phys(logical.y + logical.h, scale_120_);
    return gfx::Rect{x0, y0, ui::max(0, x1 - x0), ui::max(0, y1 - y0)};
}

bool PaintContext::push_clip(gfx::Rect logical_rect) {
    if (clip_depth_ >= MAX_CLIP_DEPTH) {
        return false;
    }
    gfx::Rect next_logical = clip_logical_.intersect(logical_rect);
    if (next_logical.empty()) {
        return false;
    }
    gfx::Rect pr = to_phys_rect(logical_rect);
    gfx::Rect next_phys = canvas_.clip().intersect(pr);
    if (next_phys.empty()) {
        return false;
    }
    phys_clip_stack_[clip_depth_] = canvas_.clip();
    logical_clip_stack_[clip_depth_] = clip_logical_;
    clip_depth_++;

    clip_logical_ = next_logical;
    canvas_.set_clip(next_phys);
    return true;
}

void PaintContext::pop_clip() {
    if (clip_depth_ == 0) {
        return;
    }
    clip_depth_--;
    canvas_.set_clip(phys_clip_stack_[clip_depth_]);
    clip_logical_ = logical_clip_stack_[clip_depth_];
}

void PaintContext::fill_rect(gfx::Rect r, gfx::Color c) {
    canvas_.fill_rect(to_phys_rect(r), c);
}

void PaintContext::stroke_rect(gfx::Rect r, int32_t thickness, gfx::Color c) {
    int32_t t = ui::max(1, to_phys(thickness));
    canvas_.stroke_rect(to_phys_rect(r), t, c);
}

void PaintContext::fill_rounded_rect(gfx::Rect r, int32_t radius, gfx::Color c) {
    canvas_.fill_rounded_rect(to_phys_rect(r), to_phys(radius), c);
}

void PaintContext::stroke_rounded_rect(gfx::Rect r, int32_t radius, int32_t thickness,
                                       gfx::Color c) {
    int32_t t = ui::max(1, to_phys(thickness));
    canvas_.stroke_rounded_rect(to_phys_rect(r), to_phys(radius), t, c);
}

void PaintContext::draw_line_aa(int32_t x0, int32_t y0, int32_t x1, int32_t y1, gfx::Color c) {
    canvas_.draw_line_aa(to_phys(x0), to_phys(y0), to_phys(x1), to_phys(y1), c);
}

void PaintContext::draw_line_thick(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                                   int32_t thickness, gfx::Color c) {
    int32_t t = ui::max(1, to_phys(thickness));
    canvas_.draw_line_thick(to_phys(x0), to_phys(y0), to_phys(x1), to_phys(y1), t, c);
}

void PaintContext::draw_text(const gfx::Font &font, int32_t x, int32_t y, const char *utf8,
                             gfx::Color c, const gfx::TextOptions &opts) {
    if (!utf8 || !font.valid()) {
        return;
    }
    gfx::TextOptions scaled = opts;
    if (scaled.max_width > 0) {
        scaled.max_width = to_phys(scaled.max_width);
    }
    if (scaled.line_height > 0) {
        scaled.line_height = to_phys(scaled.line_height);
    }
    font.draw_text(canvas_, to_phys(x), to_phys(y), utf8, c, scaled);
}

void PaintContext::draw_text_len(const gfx::Font &font, int32_t x, int32_t y, const char *utf8,
                                 size_t len, gfx::Color c, const gfx::TextOptions &opts) {
    if (!utf8 || len == 0 || !font.valid()) {
        return;
    }
    gfx::TextOptions scaled = opts;
    if (scaled.max_width > 0) {
        scaled.max_width = to_phys(scaled.max_width);
    }
    if (scaled.line_height > 0) {
        scaled.line_height = to_phys(scaled.line_height);
    }
    font.draw_text(canvas_, to_phys(x), to_phys(y), utf8, len, c, scaled);
}

void PaintContext::blit_image(int32_t x, int32_t y, const gfx::Image &img) {
    gfx::blit_image(canvas_, to_phys(x), to_phys(y), img);
}

void PaintContext::blit_image_scaled(gfx::Rect dst_logical, const gfx::Image &img) {
    gfx::blit_image_scaled(canvas_, to_phys_rect(dst_logical), img);
}

/* ---------------- Widget ---------------- */

Widget::Widget()
    : parent_(nullptr), host_(nullptr), bounds_{0, 0, 0, 0}, measured_size_{0, 0},
      padding_{0, 0, 0, 0}, margin_{0, 0, 0, 0}, fixed_w_(-1), fixed_h_(-1), min_w_(0), min_h_(0),
      max_w_(INT32_MAX), max_h_(INT32_MAX), flex_(0.0f), align_self_(AlignSelf::Auto),
      grid_row_(-1), grid_col_(-1), grid_row_span_(1), grid_col_span_(1), visible_(true),
      enabled_(true), focusable_(false), focused_(false), focus_visible_(false), hovered_(false),
      layout_dirty_(true) {}

Widget::~Widget() {
    if (host_) {
        host_->notify_widget_destroyed(this);
    }
    clear_children();
}

Widget *Widget::add_child(Widget *child) {
    return insert_child(children_.size(), child);
}

Widget *Widget::insert_child(size_t index, Widget *child) {
    if (!child || child == this) {
        return nullptr;
    }
    if (child->parent_) {
        child->parent_->remove_child(child);
    }
    child->parent_ = this;
    child->set_host_recursive(host_);
    if (!children_.insert(index, child)) {
        child->parent_ = nullptr;
        child->set_host_recursive(nullptr);
        return nullptr;
    }
    invalidate_layout();
    return child;
}

Widget *Widget::remove_child(Widget *child) {
    if (!child) {
        return nullptr;
    }
    for (size_t i = 0; i < children_.size(); i++) {
        if (children_[i] == child) {
            children_.erase(i);
            if (child->host_) {
                child->host_->notify_widget_destroyed(child);
            }
            child->parent_ = nullptr;
            child->set_host_recursive(nullptr);
            invalidate_layout();
            return child;
        }
    }
    return nullptr;
}

void Widget::clear_children() {
    while (!children_.empty()) {
        Widget *c = children_.back();
        children_.pop_back();
        c->parent_ = nullptr;
        delete c;
    }
    invalidate_layout();
}

void Widget::set_host_recursive(WidgetHost *host) {
    if (host_ == host) {
        return;
    }
    host_ = host;
    for (size_t i = 0; i < children_.size(); i++) {
        children_[i]->set_host_recursive(host);
    }
}

gfx::Rect Widget::content_bounds() const {
    int32_t x = bounds_.x + padding_.left;
    int32_t y = bounds_.y + padding_.top;
    int32_t w = ui::max(0, bounds_.w - padding_.horiz());
    int32_t h = ui::max(0, bounds_.h - padding_.vert());
    return gfx::Rect{x, y, w, h};
}

void Widget::set_fixed_size(int32_t w, int32_t h) {
    if (fixed_w_ != w || fixed_h_ != h) {
        fixed_w_ = w;
        fixed_h_ = h;
        invalidate_layout();
    }
}

void Widget::set_fixed_width(int32_t w) {
    if (fixed_w_ != w) {
        fixed_w_ = w;
        invalidate_layout();
    }
}

void Widget::set_fixed_height(int32_t h) {
    if (fixed_h_ != h) {
        fixed_h_ = h;
        invalidate_layout();
    }
}

void Widget::set_min_size(int32_t w, int32_t h) {
    if (min_w_ != w || min_h_ != h) {
        min_w_ = ui::max(0, w);
        min_h_ = ui::max(0, h);
        invalidate_layout();
    }
}

void Widget::set_max_size(int32_t w, int32_t h) {
    if (max_w_ != w || max_h_ != h) {
        max_w_ = w > 0 ? w : INT32_MAX;
        max_h_ = h > 0 ? h : INT32_MAX;
        invalidate_layout();
    }
}

void Widget::set_padding(Insets p) {
    padding_ = p;
    invalidate_layout();
}

void Widget::set_margin(Insets m) {
    margin_ = m;
    invalidate_layout();
}

void Widget::set_flex(float f) {
    flex_ = f > 0.0f ? f : 0.0f;
    invalidate_layout();
}

void Widget::set_align_self(AlignSelf a) {
    align_self_ = a;
    invalidate_layout();
}

void Widget::set_grid_cell(int32_t row, int32_t col, int32_t row_span, int32_t col_span) {
    grid_row_ = row;
    grid_col_ = col;
    grid_row_span_ = row_span > 0 ? row_span : 1;
    grid_col_span_ = col_span > 0 ? col_span : 1;
    invalidate_layout();
}

void Widget::set_visible(bool visible) {
    if (visible_ != visible) {
        visible_ = visible;
        invalidate_layout();
        invalidate();
    }
}

void Widget::set_enabled(bool enabled) {
    if (enabled_ != enabled) {
        enabled_ = enabled;
        invalidate();
    }
}

bool Widget::effectively_enabled() const {
    const Widget *cur = this;
    while (cur) {
        if (!cur->enabled_ || !cur->visible_) {
            return false;
        }
        cur = cur->parent_;
    }
    return true;
}

void Widget::invalidate() {
    if (host_) {
        if (!bounds_.empty()) {
            /* Expand by 2 px so outer focus rings/shadows get cleaned up cleanly. */
            host_->invalidate_rect(
                gfx::Rect{bounds_.x - 2, bounds_.y - 2, bounds_.w + 4, bounds_.h + 4});
        } else {
            host_->invalidate_all();
        }
    }
}

void Widget::invalidate_rect(gfx::Rect logical_rect) {
    if (host_) {
        host_->invalidate_rect(logical_rect);
    }
}

void Widget::invalidate_layout() {
    layout_dirty_ = true;
    Widget *cur = parent_;
    while (cur) {
        cur->layout_dirty_ = true;
        cur = cur->parent_;
    }
    if (host_) {
        host_->mark_layout_dirty();
    }
}

Size Widget::apply_constraints(Size desired) const {
    int32_t w = (fixed_w_ >= 0) ? fixed_w_ : desired.w;
    int32_t h = (fixed_h_ >= 0) ? fixed_h_ : desired.h;
    w = ui::clamp(w, min_w_, max_w_);
    h = ui::clamp(h, min_h_, max_h_);
    return Size{ui::max(0, w), ui::max(0, h)};
}

void Widget::align_axis(Align align, int32_t slot_pos, int32_t slot_size, int32_t child_size,
                        int32_t margin_before, int32_t margin_after, int32_t *out_pos,
                        int32_t *out_size) {
    int32_t avail = ui::max(0, slot_size - margin_before - margin_after);
    if (align == Align::Stretch) {
        *out_pos = slot_pos + margin_before;
        *out_size = avail;
        return;
    }
    int32_t sz = ui::min(child_size, avail);
    if (align == Align::Center) {
        *out_pos = slot_pos + margin_before + (avail - sz) / 2;
    } else if (align == Align::End) {
        *out_pos = slot_pos + slot_size - margin_after - sz;
    } else {
        *out_pos = slot_pos + margin_before;
    }
    *out_size = sz;
}

Size Widget::measure(Size available) {
    int32_t avail_w = ui::max(0, available.w - padding_.horiz());
    int32_t avail_h = ui::max(0, available.h - padding_.vert());
    int32_t max_cw = 0;
    int32_t max_ch = 0;
    for (size_t i = 0; i < children_.size(); i++) {
        Widget *c = children_[i];
        if (!c->visible()) {
            continue;
        }
        Size cs = c->measure(Size{ui::max(0, avail_w - c->margin().horiz()),
                                  ui::max(0, avail_h - c->margin().vert())});
        max_cw = ui::max(max_cw, cs.w + c->margin().horiz());
        max_ch = ui::max(max_ch, cs.h + c->margin().vert());
    }
    measured_size_ = apply_constraints(Size{max_cw + padding_.horiz(), max_ch + padding_.vert()});
    return measured_size_;
}

void Widget::arrange(gfx::Rect bounds) {
    bounds_ = bounds;
    layout_dirty_ = false;
    gfx::Rect cb = content_bounds();
    for (size_t i = 0; i < children_.size(); i++) {
        Widget *c = children_[i];
        if (!c->visible()) {
            continue;
        }
        int32_t cx = cb.x + c->margin().left;
        int32_t cy = cb.y + c->margin().top;
        int32_t cw = ui::max(0, cb.w - c->margin().horiz());
        int32_t ch = ui::max(0, cb.h - c->margin().vert());
        c->arrange(gfx::Rect{cx, cy, cw, ch});
    }
}

void Widget::paint_children(PaintContext &ctx) {
    gfx::Rect clip = ctx.clip_logical();
    for (size_t i = 0; i < children_.size(); i++) {
        Widget *c = children_[i];
        if (!c->visible() || c->bounds().empty()) {
            continue;
        }
        if (c->bounds().intersect(clip).empty()) {
            continue;
        }
        c->paint(ctx);
    }
}

void Widget::paint(PaintContext &ctx) {
    paint_children(ctx);
}

Widget *Widget::hit_test_children(int32_t x, int32_t y) {
    for (size_t i = children_.size(); i > 0; i--) {
        Widget *c = children_[i - 1];
        if (!c->visible()) {
            continue;
        }
        Widget *hit = c->hit_test(x, y);
        if (hit) {
            return hit;
        }
    }
    return nullptr;
}

Widget *Widget::hit_test(int32_t x, int32_t y) {
    if (!visible_ || !rect_contains(bounds_, x, y)) {
        return nullptr;
    }
    Widget *child_hit = hit_test_children(x, y);
    return child_hit ? child_hit : this;
}

bool Widget::on_pointer(const PointerEvent &) {
    return false;
}

bool Widget::on_wheel(const WheelEvent &) {
    return false;
}

bool Widget::on_key(const KeyEvent &) {
    return false;
}

void Widget::on_focus_changed(bool) {}

void Widget::on_hover_changed(bool) {}

void Widget::ensure_child_visible(gfx::Rect) {}

/* ---------------- WidgetHost ---------------- */

WidgetHost::WidgetHost()
    : window_(nullptr), layer_surface_(nullptr), root_(nullptr), owns_root_(false),
      bg_color_(gfx::Color::rgba(0, 0, 0, 0)), width_(0), height_(0), layout_dirty_(true),
      hovered_(nullptr), captured_(nullptr), focused_(nullptr) {
    a11y().register_host(this);
}

WidgetHost::~WidgetHost() {
    a11y().unregister_host(this);
    overlays_.clear();
    if (root_) {
        root_->set_host_recursive(nullptr);
        if (owns_root_) {
            delete root_;
        }
        root_ = nullptr;
    }
}

void WidgetHost::attach_window(Window *win) {
    window_ = win;
    if (win) {
        layer_surface_ = nullptr;
    }
    if (!win) {
        return;
    }
    win->on_paint = [this](gfx::Canvas &canvas, gfx::Rect dirty_phys, uint32_t scale_120) {
        paint(canvas, dirty_phys, scale_120);
    };
    win->on_resize = [this](const ResizeEvent &ev) {
        layout(ev.width, ev.height);
        invalidate_all();
    };
    win->on_pointer = [this](const PointerEvent &ev) { dispatch_pointer(ev); };
    win->on_wheel = [this](const WheelEvent &ev) { dispatch_wheel(ev); };
    win->on_key = [this](const KeyEvent &ev) { dispatch_key(ev); };
}

void WidgetHost::attach_layer_surface(LayerSurface *ls) {
    layer_surface_ = ls;
    if (ls) {
        window_ = nullptr;
    }
    if (!ls) {
        return;
    }
    ls->on_paint = [this](gfx::Canvas &canvas, gfx::Rect dirty_phys, uint32_t scale_120) {
        paint(canvas, dirty_phys, scale_120);
    };
    ls->on_resize = [this](const ResizeEvent &ev) {
        layout(ev.width, ev.height);
        invalidate_all();
    };
    ls->on_pointer = [this](const PointerEvent &ev) { dispatch_pointer(ev); };
    ls->on_wheel = [this](const WheelEvent &ev) { dispatch_wheel(ev); };
    ls->on_key = [this](const KeyEvent &ev) { dispatch_key(ev); };
}

void WidgetHost::set_root(Widget *root, bool take_ownership) {
    if (root_ == root) {
        owns_root_ = take_ownership;
        return;
    }
    hovered_ = nullptr;
    captured_ = nullptr;
    focused_ = nullptr;
    if (root_) {
        root_->set_host_recursive(nullptr);
        if (owns_root_) {
            delete root_;
        }
    }
    root_ = root;
    owns_root_ = take_ownership;
    if (root_) {
        root_->set_host_recursive(this);
    }
    mark_layout_dirty();
    invalidate_all();
}

void WidgetHost::mark_layout_dirty() {
    layout_dirty_ = true;
    invalidate_all();
}

void WidgetHost::invalidate_all() {
    damage_.add_all();
    if (window_) {
        window_->invalidate();
    }
    if (layer_surface_) {
        layer_surface_->invalidate();
    }
    if (on_damage) {
        on_damage(gfx::Rect{0, 0, width_, height_});
    }
}

void WidgetHost::invalidate_rect(gfx::Rect logical_rect) {
    if (logical_rect.empty()) {
        return;
    }
    damage_.add(logical_rect);
    if (window_) {
        window_->invalidate_rect(logical_rect);
    }
    if (layer_surface_) {
        layer_surface_->invalidate_rect(logical_rect);
    }
    if (on_damage) {
        on_damage(logical_rect);
    }
}

void WidgetHost::layout(int32_t width, int32_t height) {
    if (width <= 0 || height <= 0) {
        return;
    }
    if (!layout_dirty_ && width == width_ && height == height_) {
        return;
    }
    width_ = width;
    height_ = height;
    layout_dirty_ = false;
    if (root_) {
        root_->measure(Size{width_, height_});
        root_->arrange(gfx::Rect{0, 0, width_, height_});
    }
    for (size_t i = 0; i < overlays_.size(); i++) {
        Widget *ov = overlays_[i].widget;
        if (ov && ov->visible()) {
            ov->measure(Size{width_, height_});
            if (ov->bounds().empty() || overlays_[i].modal) {
                ov->arrange(gfx::Rect{0, 0, width_, height_});
            }
        }
    }
}

void WidgetHost::paint(gfx::Canvas &canvas, gfx::Rect dirty_phys, uint32_t scale_120) {
    uint32_t sc = scale_120 > 0 ? scale_120 : 120u;
    int32_t logical_w = window_ ? window_->width()
                                : (layer_surface_ ? layer_surface_->width()
                                                  : phys_to_logical(canvas.width(), sc));
    int32_t logical_h = window_ ? window_->height()
                                : (layer_surface_ ? layer_surface_->height()
                                                  : phys_to_logical(canvas.height(), sc));
    layout(logical_w, logical_h);

    PaintContext ctx(canvas, sc, dirty_phys);
    if (bg_color_.a > 0) {
        ctx.fill_rect(gfx::Rect{0, 0, logical_w, logical_h}, bg_color_);
    }
    if (root_ && root_->visible()) {
        root_->paint(ctx);
    }
    for (size_t i = 0; i < overlays_.size(); i++) {
        Widget *ov = overlays_[i].widget;
        if (ov && ov->visible()) {
            ov->paint(ctx);
        }
    }
    damage_.clear();
}

void WidgetHost::update_hover(Widget *next_hover) {
    if (hovered_ == next_hover) {
        return;
    }
    Widget *prev = hovered_;
    hovered_ = next_hover;
    if (prev) {
        prev->hovered_ = false;
        prev->on_hover_changed(false);
    }
    if (next_hover) {
        next_hover->hovered_ = true;
        next_hover->on_hover_changed(true);
    }
}

Widget *WidgetHost::hit_test_tree(int32_t x, int32_t y) {
    for (size_t i = overlays_.size(); i > 0; i--) {
        Widget *ov = overlays_[i - 1].widget;
        if (!ov || !ov->visible()) {
            continue;
        }
        Widget *hit = ov->hit_test(x, y);
        if (hit) {
            return hit;
        }
        if (overlays_[i - 1].modal) {
            return ov;
        }
    }
    return (root_ && root_->visible()) ? root_->hit_test(x, y) : nullptr;
}

bool WidgetHost::dispatch_pointer(const PointerEvent &ev) {
    if (ev.kind == PointerEventKind::Leave) {
        if (!captured_) {
            update_hover(nullptr);
        }
        return false;
    }

    if (captured_) {
        bool handled = captured_->on_pointer(ev);
        if (ev.kind == PointerEventKind::Up) {
            captured_ = nullptr;
            update_hover(hit_test_tree(ev.x, ev.y));
        }
        return handled;
    }

    Widget *target = hit_test_tree(ev.x, ev.y);
    update_hover(target);

    if (ev.kind == PointerEventKind::Down) {
        /* Click-to-focus the nearest focusable ancestor (or clear focus if none). */
        Widget *f = target;
        while (f && (!f->focusable() || !f->effectively_enabled())) {
            f = f->parent();
        }
        set_focus(f, false);
    }

    Widget *cur = target;
    while (cur) {
        if (cur->effectively_enabled() && cur->on_pointer(ev)) {
            if (ev.kind == PointerEventKind::Down) {
                captured_ = cur;
            }
            return true;
        }
        cur = cur->parent();
    }
    return false;
}

bool WidgetHost::dispatch_wheel(const WheelEvent &ev) {
    Widget *cur = hit_test_tree(ev.x, ev.y);
    while (cur) {
        if (cur->effectively_enabled() && cur->on_wheel(ev)) {
            return true;
        }
        cur = cur->parent();
    }
    return false;
}

bool WidgetHost::dispatch_key(const KeyEvent &ev) {
    /* Tab / Shift+Tab moves keyboard focus within the active modal scope or root tree. */
    if (ev.kind == KeyEventKind::Down && ev.keycode == KEY_TAB &&
        (ev.modifiers & (MOD_CTRL | MOD_ALT | MOD_SUPER)) == 0) {
        bool reverse = (ev.modifiers & MOD_SHIFT) != 0;
        if (move_focus_tab(this, reverse) != nullptr) {
            return true;
        }
    }

    /* If a modal overlay is active, trap keyboard dispatch inside the topmost modal overlay. */
    Widget *modal_ov = nullptr;
    for (size_t i = overlays_.size(); i > 0; i--) {
        Widget *ov = overlays_[i - 1].widget;
        if (ov && ov->visible() && overlays_[i - 1].modal) {
            modal_ov = ov;
            break;
        }
    }
    if (modal_ov) {
        if (focused_ && is_descendant_of(focused_, modal_ov)) {
            Widget *cur = focused_;
            while (cur) {
                if (cur->effectively_enabled() && cur->on_key(ev)) {
                    return true;
                }
                if (cur == modal_ov) {
                    return false;
                }
                cur = cur->parent();
            }
        }
        return modal_ov->effectively_enabled() ? modal_ov->on_key(ev) : false;
    }

    /* Route key events to focused widget, bubbling up to ancestors and non-modal overlays. */
    Widget *cur = focused_;
    while (cur) {
        if (cur->effectively_enabled() && cur->on_key(ev)) {
            return true;
        }
        cur = cur->parent();
    }
    for (size_t i = overlays_.size(); i > 0; i--) {
        Widget *ov = overlays_[i - 1].widget;
        if (ov && ov->visible() && ov->effectively_enabled() && ov->on_key(ev)) {
            return true;
        }
    }
    if (root_ && root_->visible() && root_->effectively_enabled() && root_ != focused_) {
        return root_->on_key(ev);
    }
    return false;
}

void WidgetHost::set_focus(Widget *w, bool via_keyboard) {
    if (w && (!w->focusable() || !w->effectively_enabled())) {
        w = nullptr;
    }
    bool show_ring = via_keyboard || a11y().always_show_focus_ring();
    if (focused_ == w) {
        if (focused_ && focused_->focus_visible_ != show_ring) {
            focused_->focus_visible_ = show_ring;
            focused_->invalidate();
        }
        return;
    }
    Widget *prev = focused_;
    focused_ = w;
    if (prev) {
        prev->focused_ = false;
        prev->focus_visible_ = false;
        prev->on_focus_changed(false);
        prev->invalidate();
    }
    if (focused_) {
        focused_->focused_ = true;
        focused_->focus_visible_ = show_ring;
        focused_->on_focus_changed(true);
        focused_->invalidate();
    }
}

void WidgetHost::release_capture() {
    captured_ = nullptr;
}

void WidgetHost::push_overlay(Widget *overlay, bool modal) {
    if (!overlay) {
        return;
    }
    remove_overlay(overlay);
    overlay->set_host_recursive(this);
    overlays_.push_back(OverlayEntry{overlay, modal});
    mark_layout_dirty();
    invalidate_all();
}

void WidgetHost::remove_overlay(Widget *overlay) {
    if (!overlay) {
        return;
    }
    for (size_t i = 0; i < overlays_.size(); i++) {
        if (overlays_[i].widget == overlay) {
            overlays_.erase(i);
            if (is_descendant_of(hovered_, overlay)) hovered_ = nullptr;
            if (is_descendant_of(captured_, overlay)) captured_ = nullptr;
            if (is_descendant_of(focused_, overlay)) focused_ = nullptr;
            invalidate_all();
            break;
        }
    }
}

bool WidgetHost::has_modal_overlay() const {
    for (size_t i = 0; i < overlays_.size(); i++) {
        if (overlays_[i].modal && overlays_[i].widget && overlays_[i].widget->visible()) {
            return true;
        }
    }
    return false;
}

Widget *WidgetHost::focus_scope_root() const {
    for (size_t i = overlays_.size(); i > 0; i--) {
        if (overlays_[i - 1].modal && overlays_[i - 1].widget &&
            overlays_[i - 1].widget->visible()) {
            return overlays_[i - 1].widget;
        }
    }
    return root_;
}

void WidgetHost::notify_widget_destroyed(Widget *w) {
    if (!w) {
        return;
    }
    if (hovered_ && is_descendant_of(hovered_, w)) {
        hovered_->hovered_ = false;
        hovered_ = nullptr;
    }
    if (captured_ && is_descendant_of(captured_, w)) {
        captured_ = nullptr;
    }
    if (focused_ && is_descendant_of(focused_, w)) {
        focused_->focused_ = false;
        focused_->focus_visible_ = false;
        focused_ = nullptr;
    }
    for (size_t i = overlays_.size(); i > 0; i--) {
        if (is_descendant_of(overlays_[i - 1].widget, w)) {
            overlays_.erase(i - 1);
        }
    }
}

} // namespace ui
