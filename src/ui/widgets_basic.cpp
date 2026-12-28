#include "widgets.hpp"
#include "icons.hpp"
#include "theme.hpp"

#include <linux/input-event-codes.h>
#include <math.h>
#include <string.h>

namespace ui {

namespace {

WidgetPalette g_palette{};

bool pt_in_rect(gfx::Rect r, int32_t x, int32_t y) {
    return !r.empty() && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

/* Draws a crisp vector checkmark inside box (x, y, size, size). */
void draw_checkmark(PaintContext &ctx, int32_t x, int32_t y, int32_t size, gfx::Color c) {
    int32_t x0 = x + size * 22 / 100;
    int32_t y0 = y + size * 52 / 100;
    int32_t x1 = x + size * 43 / 100;
    int32_t y1 = y + size * 73 / 100;
    int32_t x2 = x + size * 78 / 100;
    int32_t y2 = y + size * 29 / 100;
    ctx.draw_line_thick(x0, y0, x1, y1, 2, c);
    ctx.draw_line_thick(x1, y1, x2, y2, 2, c);
}

String mask_password(const String &s) {
    String out;
    size_t pos = 0;
    while (pos < s.size()) {
        out.append("*");
        pos = utf8_next(s.c_str(), s.size(), pos);
    }
    return out;
}

size_t map_byte_to_masked(const String &s, size_t byte_pos) {
    return utf8_codepoint_count(s.c_str(), ui::min(byte_pos, s.size()));
}

} // namespace

const WidgetPalette &active_palette() {
    return g_palette;
}

void set_active_palette(const WidgetPalette &p) {
    g_palette = p;
}

void draw_focus_indicator(PaintContext &ctx, gfx::Rect r, int32_t radius) {
    if (r.empty()) {
        return;
    }
    const WidgetPalette &pal = active_palette();
    gfx::Rect outer{r.x - 2, r.y - 2, r.w + 4, r.h + 4};
    gfx::Rect inner{r.x - 1, r.y - 1, r.w + 2, r.h + 2};
    ctx.stroke_rounded_rect(inner, radius + 1, 1, pal.focus_inner);
    ctx.stroke_rounded_rect(outer, radius + 2, 2, pal.focus_outer);
}

/* ---------------- 1. Label ---------------- */

Label::Label(const char *text, TextStyle style)
    : text_(text ? text : ""), style_(style), align_(gfx::TextAlign::Left), wrap_(false),
      secondary_(false), has_custom_color_(false), custom_color_(gfx::Color::rgb(0, 0, 0)) {}

void Label::set_text(const char *text) {
    if (text_ == (text ? text : "")) {
        return;
    }
    text_ = text ? text : "";
    invalidate_layout();
    invalidate();
}

void Label::set_style(TextStyle style) {
    if (style_ != style) {
        style_ = style;
        invalidate_layout();
        invalidate();
    }
}

void Label::set_align(gfx::TextAlign align) {
    align_ = align;
    invalidate();
}

void Label::set_wrap(bool wrap) {
    if (wrap_ != wrap) {
        wrap_ = wrap;
        invalidate_layout();
    }
}

void Label::set_secondary(bool secondary) {
    secondary_ = secondary;
    invalidate();
}

void Label::set_color(gfx::Color c) {
    has_custom_color_ = true;
    custom_color_ = c;
    invalidate();
}

void Label::clear_custom_color() {
    has_custom_color_ = false;
    invalidate();
}

Size Label::measure(Size available) {
    gfx::TextOptions opts;
    opts.align = align_;
    if (wrap_ && available.w > padding_.horiz()) {
        opts.max_width = available.w - padding_.horiz();
    }
    gfx::TextMetrics m = fonts().measure_style(style_, text_.c_str(), opts);
    int32_t min_h = static_cast<int32_t>(
        static_cast<float>(fonts().style_logical_px(style_)) * fonts().text_scale() * 1.3f + 0.5f);
    Size desired{m.width + padding_.horiz(), ui::max(m.height, min_h) + padding_.vert()};
    measured_size_ = apply_constraints(desired);
    return measured_size_;
}

void Label::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    const gfx::Font *f = fonts().get_style(style_, ctx.scale_120());
    if (!f || text_.empty()) {
        return;
    }
    gfx::Color col = !effectively_enabled()
                         ? pal.text_disabled
                         : (has_custom_color_ ? custom_color_
                                              : (secondary_ ? pal.text_secondary
                                                            : pal.text_primary));
    gfx::Rect cb = content_bounds();
    gfx::TextOptions opts;
    opts.align = align_;
    if (wrap_ || align_ != gfx::TextAlign::Left) {
        opts.max_width = cb.w;
    }
    int32_t line_h_logical = phys_to_logical(f->line_height(), ctx.scale_120());
    int32_t y = wrap_ ? cb.y : cb.y + ui::max(0, (cb.h - line_h_logical) / 2);
    if (ctx.push_clip(cb)) {
        ctx.draw_text(*f, cb.x, y, text_.c_str(), col, opts);
        ctx.pop_clip();
    }
}

/* ---------------- 2. Button ---------------- */

Button::Button(const char *label, ButtonVariant variant)
    : label_(label ? label : ""), variant_(variant), pressed_(false) {
    focusable_ = true;
    padding_ = Insets{6, 14, 6, 14};
}

void Button::set_label(const char *label) {
    label_ = label ? label : "";
    invalidate_layout();
    invalidate();
}

void Button::set_variant(ButtonVariant variant) {
    variant_ = variant;
    invalidate();
}

void Button::set_icon_name(const char *icon_name) {
    icon_name_ = icon_name ? icon_name : "";
    invalidate_layout();
    invalidate();
}

void Button::click() {
    if (!effectively_enabled()) {
        return;
    }
    if (on_click) {
        on_click();
    }
}

Size Button::measure(Size available) {
    (void)available;
    gfx::TextMetrics m = fonts().measure_style(TextStyle::Body, label_.c_str());
    int32_t icon_extra = icon_name_.empty() ? 0 : (label_.empty() ? 16 : 22);
    int32_t w = ui::max(64, m.width + icon_extra + padding_.horiz());
    int32_t h = ui::max(32, m.height + padding_.vert());
    measured_size_ = apply_constraints(Size{w, h});
    return measured_size_;
}

void Button::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    bool en = effectively_enabled();
    gfx::Color bg = pal.ctrl_fill;
    gfx::Color border = pal.ctrl_border;
    gfx::Color fg = pal.text_primary;

    if (variant_ == ButtonVariant::Accent) {
        bg = !en ? pal.ctrl_disabled
                 : (pressed_ ? pal.accent_pressed : (hovered_ ? pal.accent_hover : pal.accent));
        border = bg;
        fg = !en ? pal.text_disabled : pal.text_on_accent;
    } else if (variant_ == ButtonVariant::Subtle) {
        bg = !en ? gfx::Color::rgba(0, 0, 0, 0)
                 : (pressed_ ? pal.ctrl_pressed
                             : (hovered_ ? pal.ctrl_hover : gfx::Color::rgba(0, 0, 0, 0)));
        border = gfx::Color::rgba(0, 0, 0, 0);
        fg = !en ? pal.text_disabled : pal.text_primary;
    } else {
        bg = !en ? pal.ctrl_disabled
                 : (pressed_ ? pal.ctrl_pressed : (hovered_ ? pal.ctrl_hover : pal.ctrl_fill));
        border = !en ? pal.divider : pal.ctrl_border;
        fg = !en ? pal.text_disabled : pal.text_primary;
    }

    if (bg.a > 0) {
        ctx.fill_rounded_rect(bounds_, pal.radius_ctrl, bg);
    }
    if (border.a > 0 && pal.border_width > 0) {
        ctx.stroke_rounded_rect(bounds_, pal.radius_ctrl, pal.border_width, border);
    }

    const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
    bool has_icon = !icon_name_.empty();
    int32_t icon_sz = 16;
    int32_t lw = 0;
    int32_t lh = f ? phys_to_logical(f->line_height(), ctx.scale_120()) : 16;
    if (f && !label_.empty()) {
        gfx::TextMetrics pm = f->measure_text(label_.c_str());
        lw = phys_to_logical(pm.width, ctx.scale_120());
    }
    int32_t gap = (has_icon && !label_.empty()) ? 6 : 0;
    int32_t total_w = (has_icon ? icon_sz : 0) + gap + lw;
    int32_t start_x = bounds_.x + ui::max(padding_.left, (bounds_.w - total_w) / 2);

    if (ctx.push_clip(bounds_)) {
        if (has_icon) {
            int32_t iy = bounds_.y + ui::max(0, (bounds_.h - icon_sz) / 2);
            icons().draw(ctx, icon_name_.c_str(), start_x, iy, icon_sz, fg);
            start_x += icon_sz + gap;
        }
        if (f && !label_.empty()) {
            int32_t ty = bounds_.y + ui::max(0, (bounds_.h - lh) / 2);
            ctx.draw_text(*f, start_x, ty, label_.c_str(), fg);
        }
        ctx.pop_clip();
    }

    if (focus_visible_) {
        draw_focus_indicator(ctx, bounds_, pal.radius_ctrl);
    }
}

bool Button::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        pressed_ = true;
        invalidate();
        return true;
    }
    if (ev.kind == PointerEventKind::Up && ev.button == MouseButton::Left) {
        bool was_pressed = pressed_;
        pressed_ = false;
        invalidate();
        if (was_pressed && pt_in_rect(bounds_, ev.x, ev.y)) {
            click();
        }
        return true;
    }
    return false;
}

bool Button::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_SPACE || ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER) {
        click();
        return true;
    }
    return false;
}

void Button::on_hover_changed(bool) {
    invalidate();
}

/* ---------------- 3. TextBox ---------------- */

TextBox::TextBox(const char *placeholder, bool multiline)
    : placeholder_(placeholder ? placeholder : ""), scroll_x_(0), multiline_(multiline),
      password_(false), read_only_(false), selecting_(false) {
    focusable_ = true;
    padding_ = Insets{6, 10, 6, 10};
}

void TextBox::set_text(const char *text) {
    doc_.set_text(text ? text : "", true);
    scroll_x_ = 0;
    ensure_caret_visible();
    invalidate();
}

void TextBox::set_placeholder(const char *placeholder) {
    placeholder_ = placeholder ? placeholder : "";
    invalidate();
}

void TextBox::set_multiline(bool multiline) {
    multiline_ = multiline;
    invalidate_layout();
}

void TextBox::set_password(bool password) {
    password_ = password;
    invalidate();
}

void TextBox::set_read_only(bool read_only) {
    read_only_ = read_only;
    invalidate();
}

void TextBox::set_caret_pos(size_t pos) {
    doc_.set_caret(pos, false);
    ensure_caret_visible();
    invalidate();
}

void TextBox::select_all() {
    doc_.select_all();
    invalidate();
}

bool TextBox::copy() {
    return doc_.copy(!password_);
}

bool TextBox::cut() {
    if (read_only_ || password_) {
        return false;
    }
    if (doc_.cut(true)) {
        notify_changed();
        return true;
    }
    return false;
}

bool TextBox::paste() {
    if (read_only_) {
        return false;
    }
    if (doc_.paste(multiline_)) {
        notify_changed();
        return true;
    }
    return false;
}

bool TextBox::undo() {
    if (read_only_) {
        return false;
    }
    if (doc_.undo()) {
        notify_changed();
        return true;
    }
    return false;
}

bool TextBox::redo() {
    if (read_only_) {
        return false;
    }
    if (doc_.redo()) {
        notify_changed();
        return true;
    }
    return false;
}

void TextBox::ime_set_preedit(const char *utf8, int32_t cursor_begin, int32_t cursor_end) {
    if (read_only_) {
        return;
    }
    doc_.set_preedit(utf8, cursor_begin, cursor_end);
    ensure_caret_visible();
    invalidate();
}

void TextBox::ime_commit_text(const char *utf8) {
    if (read_only_) {
        return;
    }
    if (doc_.commit_ime(utf8)) {
        notify_changed();
    } else {
        invalidate();
    }
}

void TextBox::ime_delete_surrounding(size_t before_bytes, size_t after_bytes) {
    if (read_only_) {
        return;
    }
    if (doc_.delete_surrounding(before_bytes, after_bytes)) {
        notify_changed();
    }
}

void TextBox::ime_surrounding_text(String *out_text, size_t *out_cursor, size_t *out_anchor) const {
    if (password_) {
        if (out_text) out_text->clear();
        if (out_cursor) *out_cursor = 0;
        if (out_anchor) *out_anchor = 0;
        return;
    }
    doc_.surrounding_text(out_text, out_cursor, out_anchor);
}

int32_t TextBox::measure_prefix_logical(const gfx::Font *f, const char *s, size_t len,
                                        uint32_t scale_120) const {
    if (!f || !s || len == 0) {
        return 0;
    }
    gfx::TextMetrics pm = f->measure_text(s, len);
    return phys_to_logical(pm.width, scale_120);
}

gfx::Rect TextBox::ime_cursor_rect() const {
    gfx::Rect cb = content_bounds();
    const gfx::Font *f = fonts().get_style(TextStyle::Body, 120u);
    int32_t lh = f ? f->line_height() : 18;
    int32_t cx = cb.x - scroll_x_;
    int32_t cy = multiline_ ? cb.y : cb.y + ui::max(0, (cb.h - lh) / 2);

    if (multiline_) {
        size_t line = 0, col_b = 0;
        doc_.line_col_from_offset(doc_.caret(), &line, &col_b);
        size_t ls = doc_.line_start(doc_.caret());
        cx = cb.x + measure_prefix_logical(f, doc_.text().c_str() + ls, col_b, 120u);
        cy = cb.y + static_cast<int32_t>(line) * lh;
    } else if (!doc_.empty()) {
        if (password_) {
            String masked = mask_password(doc_.text());
            size_t mc = map_byte_to_masked(doc_.text(), doc_.caret());
            cx += measure_prefix_logical(f, masked.c_str(), mc, 120u);
        } else {
            cx += measure_prefix_logical(f, doc_.text().c_str(), doc_.caret(), 120u);
        }
    }
    return gfx::Rect{cx, cy, 2, ui::max(14, lh)};
}

void TextBox::ensure_caret_visible() {
    if (multiline_) {
        scroll_x_ = 0;
        return;
    }
    gfx::Rect cb = content_bounds();
    if (cb.w <= 8) {
        return;
    }
    const gfx::Font *f = fonts().get_style(TextStyle::Body, 120u);
    int32_t caret_px = 0;
    if (!doc_.empty()) {
        if (password_) {
            String masked = mask_password(doc_.text());
            caret_px = measure_prefix_logical(
                f, masked.c_str(), map_byte_to_masked(doc_.text(), doc_.caret()), 120u);
        } else {
            caret_px = measure_prefix_logical(f, doc_.text().c_str(), doc_.caret(), 120u);
        }
    }
    if (caret_px - scroll_x_ < 0) {
        scroll_x_ = ui::max(0, caret_px - 8);
    } else if (caret_px - scroll_x_ > cb.w - 4) {
        scroll_x_ = caret_px - cb.w + 12;
    }
}

void TextBox::notify_changed() {
    ensure_caret_visible();
    invalidate();
    if (on_change) {
        on_change(doc_.text());
    }
}

size_t TextBox::offset_from_point(int32_t x, int32_t y) const {
    gfx::Rect cb = content_bounds();
    const gfx::Font *f = fonts().get_style(TextStyle::Body, 120u);
    const String &src = doc_.text();
    if (!f || src.empty()) {
        return 0;
    }

    size_t line_begin = 0;
    size_t line_finish = src.size();
    if (multiline_) {
        int32_t lh = ui::max(14, f->line_height());
        int32_t target_line = ui::max(0, (y - cb.y) / lh);
        int32_t cur_line = 0;
        size_t pos = 0;
        while (pos < src.size() && cur_line < target_line) {
            if (src[pos] == '\n') {
                cur_line++;
            }
            pos++;
        }
        line_begin = pos;
        line_finish = doc_.line_end(line_begin);
    }

    int32_t rel_x = x - (cb.x - (multiline_ ? 0 : scroll_x_));
    if (rel_x <= 0) {
        return line_begin;
    }

    String seg = password_ ? mask_password(src.substr(line_begin, line_finish - line_begin))
                           : src.substr(line_begin, line_finish - line_begin);
    int32_t prev_w = 0;
    size_t raw_pos = line_begin;
    size_t seg_pos = 0;
    while (raw_pos < line_finish) {
        size_t next_raw = utf8_next(src.c_str(), line_finish, raw_pos);
        size_t next_seg = utf8_next(seg.c_str(), seg.size(), seg_pos);
        int32_t w = f->measure_text(seg.c_str(), next_seg).width;
        if (rel_x < (prev_w + w) / 2) {
            return raw_pos;
        }
        prev_w = w;
        raw_pos = next_raw;
        seg_pos = next_seg;
    }
    return line_finish;
}

Size TextBox::measure(Size available) {
    (void)available;
    int32_t lh = static_cast<int32_t>(14.0f * fonts().text_scale() * 1.4f + 0.5f);
    int32_t h = multiline_ ? ui::max(72, lh * 3 + padding_.vert()) : ui::max(32, lh + padding_.vert());
    measured_size_ = apply_constraints(Size{200, h});
    return measured_size_;
}

void TextBox::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    bool en = effectively_enabled();
    gfx::Color bg = !en ? pal.ctrl_disabled : (focused_ ? pal.ctrl_fill : pal.surface_bg);
    gfx::Color border = focused_ ? pal.accent : (hovered_ ? pal.ctrl_border_strong : pal.ctrl_border);

    ctx.fill_rounded_rect(bounds_, pal.radius_ctrl, bg);
    ctx.stroke_rounded_rect(bounds_, pal.radius_ctrl, pal.border_width, border);

    if (focused_) {
        ctx.fill_rect(gfx::Rect{bounds_.x + 2, bounds_.y + bounds_.h - 2,
                                ui::max(0, bounds_.w - 4), 2},
                      pal.accent);
    }

    gfx::Rect cb = content_bounds();
    const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
    if (f && ctx.push_clip(cb)) {
        int32_t lh = ui::max(14, phys_to_logical(f->line_height(), ctx.scale_120()));
        bool has_ime = doc_.ime().active && !doc_.ime().preedit.empty();
        bool showing_placeholder = doc_.empty() && !has_ime;

        if (showing_placeholder) {
            int32_t ty = multiline_ ? cb.y : cb.y + ui::max(0, (cb.h - lh) / 2);
            if (!placeholder_.empty()) {
                ctx.draw_text(*f, cb.x, ty, placeholder_.c_str(),
                              en ? pal.text_secondary : pal.text_disabled);
            }
            if (focused_ && !read_only_) {
                ctx.fill_rect(gfx::Rect{cb.x, ty, 1, lh}, pal.text_primary);
            }
        } else {
            /* Build visual string with active IME preedit spliced at caret. */
            String visual = password_ ? mask_password(doc_.text()) : doc_.text();
            size_t caret_vis =
                password_ ? map_byte_to_masked(doc_.text(), doc_.caret()) : doc_.caret();
            size_t sel_s =
                password_ ? map_byte_to_masked(doc_.text(), doc_.sel_start()) : doc_.sel_start();
            size_t sel_e =
                password_ ? map_byte_to_masked(doc_.text(), doc_.sel_end()) : doc_.sel_end();
            size_t preedit_start = caret_vis;
            size_t preedit_len = 0;
            if (has_ime && !password_) {
                visual.insert(caret_vis, doc_.ime().preedit.c_str(), doc_.ime().preedit.size());
                preedit_len = doc_.ime().preedit.size();
                sel_s = sel_e = caret_vis;
            }

            gfx::Color tc = en ? pal.text_primary : pal.text_disabled;
            int32_t base_x = cb.x - (multiline_ ? 0 : scroll_x_);
            int32_t line_y = multiline_ ? cb.y : cb.y + ui::max(0, (cb.h - lh) / 2);

            size_t pos = 0;
            while (pos <= visual.size()) {
                size_t nl = pos;
                while (nl < visual.size() && visual[nl] != '\n') {
                    nl++;
                }
                size_t line_len = nl - pos;

                /* Draw selection highlight on this line. */
                if (sel_e > sel_s && sel_e > pos && sel_s < nl) {
                    size_t hs = ui::max(sel_s, pos) - pos;
                    size_t he = ui::min(sel_e, nl) - pos;
                    int32_t x0 = base_x + measure_prefix_logical(f, visual.c_str() + pos, hs,
                                                                 ctx.scale_120());
                    int32_t x1 = base_x + measure_prefix_logical(f, visual.c_str() + pos, he,
                                                                 ctx.scale_120());
                    if (x1 > x0) {
                        ctx.fill_rounded_rect(gfx::Rect{x0, line_y, x1 - x0, lh}, 2,
                                              pal.selection_bg);
                    }
                }

                /* Draw line text. */
                if (line_len > 0) {
                    ctx.draw_text_len(*f, base_x, line_y, visual.c_str() + pos, line_len, tc);
                }

                /* Draw IME preedit underline if preedit spans this line. */
                if (preedit_len > 0 && preedit_start >= pos && preedit_start <= nl) {
                    size_t ps = preedit_start - pos;
                    size_t pe = ui::min(preedit_start + preedit_len, nl) - pos;
                    int32_t ux0 = base_x + measure_prefix_logical(f, visual.c_str() + pos, ps,
                                                                  ctx.scale_120());
                    int32_t ux1 = base_x + measure_prefix_logical(f, visual.c_str() + pos, pe,
                                                                  ctx.scale_120());
                    if (ux1 > ux0) {
                        ctx.fill_rect(gfx::Rect{ux0, line_y + lh - 1, ux1 - ux0, 2}, pal.accent);
                    }
                }

                /* Draw caret on this line. */
                size_t draw_caret = caret_vis;
                bool show_caret = focused_ && !read_only_;
                if (has_ime) {
                    if (doc_.ime().cursor_begin < 0) {
                        show_caret = false;
                    } else {
                        draw_caret = preedit_start + static_cast<size_t>(doc_.ime().cursor_begin);
                    }
                }
                if (show_caret && draw_caret >= pos && draw_caret <= nl) {
                    int32_t cx = base_x + measure_prefix_logical(f, visual.c_str() + pos,
                                                                 draw_caret - pos, ctx.scale_120());
                    ctx.fill_rect(gfx::Rect{cx, line_y, 1, lh}, pal.text_primary);
                }

                if (!multiline_ || nl >= visual.size()) {
                    break;
                }
                pos = nl + 1;
                line_y += lh;
            }
        }
        ctx.pop_clip();
    }

    if (focus_visible_) {
        draw_focus_indicator(ctx, bounds_, pal.radius_ctrl);
    }
}

bool TextBox::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        size_t off = offset_from_point(ev.x, ev.y);
        if (ev.click_count == 2) {
            doc_.select_word_at(off);
            selecting_ = false;
        } else if (ev.click_count >= 3) {
            if (multiline_) {
                doc_.select_line_at(off);
            } else {
                doc_.select_all();
            }
            selecting_ = false;
        } else {
            bool extend = (ev.modifiers & MOD_SHIFT) != 0;
            doc_.set_caret(off, extend);
            selecting_ = true;
        }
        ensure_caret_visible();
        invalidate();
        return true;
    }
    if (ev.kind == PointerEventKind::Motion && selecting_) {
        size_t off = offset_from_point(ev.x, ev.y);
        doc_.set_caret(off, true);
        ensure_caret_visible();
        invalidate();
        return true;
    }
    if (ev.kind == PointerEventKind::Up && ev.button == MouseButton::Left && selecting_) {
        selecting_ = false;
        return true;
    }
    return false;
}

bool TextBox::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down) {
        return false;
    }
    bool shift = (ev.modifiers & MOD_SHIFT) != 0;
    bool ctrl = (ev.modifiers & MOD_CTRL) != 0;

    if (ctrl) {
        if (ev.keycode == KEY_A) {
            select_all();
            return true;
        }
        if (ev.keycode == KEY_C) {
            copy();
            return true;
        }
        if (ev.keycode == KEY_X) {
            cut();
            return true;
        }
        if (ev.keycode == KEY_V) {
            paste();
            return true;
        }
        if (ev.keycode == KEY_Z) {
            if (shift) {
                redo();
            } else {
                undo();
            }
            return true;
        }
        if (ev.keycode == KEY_Y) {
            redo();
            return true;
        }
    }

    if (ev.keycode == KEY_LEFT) {
        doc_.move_left(shift, ctrl);
        ensure_caret_visible();
        invalidate();
        return true;
    }
    if (ev.keycode == KEY_RIGHT) {
        doc_.move_right(shift, ctrl);
        ensure_caret_visible();
        invalidate();
        return true;
    }
    if (ev.keycode == KEY_UP && multiline_) {
        doc_.move_up(shift);
        invalidate();
        return true;
    }
    if (ev.keycode == KEY_DOWN && multiline_) {
        doc_.move_down(shift);
        invalidate();
        return true;
    }
    if (ev.keycode == KEY_HOME) {
        doc_.move_home(shift, ctrl);
        ensure_caret_visible();
        invalidate();
        return true;
    }
    if (ev.keycode == KEY_END) {
        doc_.move_end(shift, ctrl);
        ensure_caret_visible();
        invalidate();
        return true;
    }
    if (ev.keycode == KEY_BACKSPACE) {
        if (!read_only_ && doc_.delete_backward(ctrl)) {
            notify_changed();
        }
        return true;
    }
    if (ev.keycode == KEY_DELETE) {
        if (!read_only_ && doc_.delete_forward(ctrl)) {
            notify_changed();
        }
        return true;
    }
    if (ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER) {
        if (multiline_) {
            if (!read_only_ && doc_.insert("\n", 1, false)) {
                notify_changed();
            }
        } else if (on_submit) {
            on_submit(doc_.text());
        }
        return true;
    }
    if (!ctrl && ev.utf8_len > 0) {
        if (!read_only_ && doc_.insert(ev.utf8, ev.utf8_len, true)) {
            notify_changed();
        }
        return true;
    }
    return false;
}

void TextBox::on_focus_changed(bool focused) {
    if (!focused) {
        doc_.cancel_preedit();
        selecting_ = false;
    }
    invalidate();
}

void TextBox::on_hover_changed(bool) {
    invalidate();
}

/* ---------------- 4. CheckBox ---------------- */

CheckBox::CheckBox(const char *label, CheckState state)
    : label_(label ? label : ""), state_(state), pressed_(false) {
    focusable_ = true;
}

void CheckBox::set_label(const char *label) {
    label_ = label ? label : "";
    invalidate_layout();
}

void CheckBox::set_state(CheckState state) {
    if (state_ != state) {
        state_ = state;
        invalidate();
        if (on_change) {
            on_change(state_);
        }
    }
}

void CheckBox::toggle() {
    if (!effectively_enabled()) {
        return;
    }
    set_state(state_ == CheckState::Checked ? CheckState::Unchecked : CheckState::Checked);
}

Size CheckBox::measure(Size available) {
    (void)available;
    gfx::TextMetrics m = fonts().measure_style(TextStyle::Body, label_.c_str());
    int32_t w = 20 + (label_.empty() ? 0 : 8 + m.width);
    int32_t h = ui::max(24, m.height + 4);
    measured_size_ = apply_constraints(Size{w + padding_.horiz(), h + padding_.vert()});
    return measured_size_;
}

void CheckBox::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    bool en = effectively_enabled();
    gfx::Rect cb = content_bounds();
    int32_t box_sz = 18;
    gfx::Rect box{cb.x, cb.y + ui::max(0, (cb.h - box_sz) / 2), box_sz, box_sz};

    bool active = (state_ != CheckState::Unchecked);
    gfx::Color bg = active ? (!en ? pal.ctrl_disabled
                                  : (pressed_ ? pal.accent_pressed
                                              : (hovered_ ? pal.accent_hover : pal.accent)))
                           : (!en ? pal.ctrl_disabled
                                  : (pressed_ ? pal.ctrl_pressed
                                              : (hovered_ ? pal.ctrl_hover : pal.ctrl_fill)));
    gfx::Color border = active ? bg : (!en ? pal.divider : pal.ctrl_border_strong);

    ctx.fill_rounded_rect(box, 4, bg);
    ctx.stroke_rounded_rect(box, 4, pal.border_width, border);

    if (state_ == CheckState::Checked) {
        draw_checkmark(ctx, box.x, box.y, box_sz, en ? pal.text_on_accent : pal.text_disabled);
    } else if (state_ == CheckState::Indeterminate) {
        ctx.fill_rect(gfx::Rect{box.x + 4, box.y + box_sz / 2 - 1, box_sz - 8, 2},
                      en ? pal.text_on_accent : pal.text_disabled);
    }

    const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
    if (f && !label_.empty()) {
        int32_t lh = phys_to_logical(f->line_height(), ctx.scale_120());
        int32_t ty = cb.y + ui::max(0, (cb.h - lh) / 2);
        ctx.draw_text(*f, box.x + box_sz + 8, ty, label_.c_str(),
                      en ? pal.text_primary : pal.text_disabled);
    }

    if (focus_visible_) {
        draw_focus_indicator(ctx, bounds_, pal.radius_ctrl);
    }
}

bool CheckBox::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        pressed_ = true;
        invalidate();
        return true;
    }
    if (ev.kind == PointerEventKind::Up && ev.button == MouseButton::Left) {
        bool was = pressed_;
        pressed_ = false;
        invalidate();
        if (was && pt_in_rect(bounds_, ev.x, ev.y)) {
            toggle();
        }
        return true;
    }
    return false;
}

bool CheckBox::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_SPACE || ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER) {
        toggle();
        return true;
    }
    return false;
}

void CheckBox::on_hover_changed(bool) {
    invalidate();
}

/* ---------------- 5. RadioGroup & RadioButton ---------------- */

void RadioGroup::add(RadioButton *btn) {
    if (!btn) {
        return;
    }
    for (size_t i = 0; i < buttons_.size(); i++) {
        if (buttons_[i] == btn) {
            return;
        }
    }
    buttons_.push_back(btn);
}

void RadioGroup::remove(RadioButton *btn) {
    for (size_t i = 0; i < buttons_.size(); i++) {
        if (buttons_[i] == btn) {
            buttons_.erase(i);
            return;
        }
    }
}

void RadioGroup::select(RadioButton *btn) {
    int32_t sel_idx = -1;
    bool changed = false;
    for (size_t i = 0; i < buttons_.size(); i++) {
        bool want = (buttons_[i] == btn);
        if (want) {
            sel_idx = static_cast<int32_t>(i);
        }
        if (buttons_[i]->selected_ != want) {
            buttons_[i]->selected_ = want;
            buttons_[i]->invalidate();
            if (buttons_[i]->on_change) {
                buttons_[i]->on_change(want);
            }
            changed = true;
        }
    }
    if (changed && on_change) {
        on_change(sel_idx);
    }
}

RadioButton *RadioGroup::selected() const {
    for (size_t i = 0; i < buttons_.size(); i++) {
        if (buttons_[i]->selected_) {
            return buttons_[i];
        }
    }
    return nullptr;
}

int32_t RadioGroup::selected_index() const {
    for (size_t i = 0; i < buttons_.size(); i++) {
        if (buttons_[i]->selected_) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

void RadioGroup::select_offset(int32_t delta) {
    if (buttons_.empty()) {
        return;
    }
    int32_t cur = selected_index();
    int32_t n = static_cast<int32_t>(buttons_.size());
    int32_t next = (cur < 0) ? 0 : ((cur + delta) % n + n) % n;
    for (int32_t step = 0; step < n; step++) {
        RadioButton *cand = buttons_[static_cast<size_t>(next)];
        if (cand->effectively_enabled()) {
            select(cand);
            if (cand->host()) {
                cand->host()->set_focus(cand, true);
            }
            return;
        }
        next = ((next + (delta >= 0 ? 1 : -1)) % n + n) % n;
    }
}

RadioButton::RadioButton(const char *label, RadioGroup *group, bool selected)
    : label_(label ? label : ""), group_(nullptr), selected_(selected), pressed_(false) {
    focusable_ = true;
    if (group) {
        set_group(group);
        if (selected) {
            group_->select(this);
        }
    }
}

RadioButton::~RadioButton() {
    if (group_) {
        group_->remove(this);
        group_ = nullptr;
    }
}

void RadioButton::set_label(const char *label) {
    label_ = label ? label : "";
    invalidate_layout();
}

void RadioButton::set_group(RadioGroup *group) {
    if (group_ == group) {
        return;
    }
    if (group_) {
        group_->remove(this);
    }
    group_ = group;
    if (group_) {
        group_->add(this);
    }
}

void RadioButton::set_selected(bool selected) {
    if (group_ && selected) {
        group_->select(this);
        return;
    }
    if (selected_ != selected) {
        selected_ = selected;
        invalidate();
        if (on_change) {
            on_change(selected_);
        }
    }
}

Size RadioButton::measure(Size available) {
    (void)available;
    gfx::TextMetrics m = fonts().measure_style(TextStyle::Body, label_.c_str());
    int32_t w = 20 + (label_.empty() ? 0 : 8 + m.width);
    int32_t h = ui::max(24, m.height + 4);
    measured_size_ = apply_constraints(Size{w + padding_.horiz(), h + padding_.vert()});
    return measured_size_;
}

void RadioButton::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    bool en = effectively_enabled();
    gfx::Rect cb = content_bounds();
    int32_t sz = 18;
    gfx::Rect ring{cb.x, cb.y + ui::max(0, (cb.h - sz) / 2), sz, sz};

    if (selected_) {
        gfx::Color acc = !en ? pal.ctrl_disabled
                             : (pressed_ ? pal.accent_pressed
                                         : (hovered_ ? pal.accent_hover : pal.accent));
        ctx.fill_rounded_rect(ring, sz / 2, acc);
        gfx::Rect dot{ring.x + 5, ring.y + 5, sz - 10, sz - 10};
        ctx.fill_rounded_rect(dot, dot.w / 2, en ? pal.text_on_accent : pal.text_disabled);
    } else {
        gfx::Color bg = !en ? pal.ctrl_disabled
                            : (pressed_ ? pal.ctrl_pressed
                                        : (hovered_ ? pal.ctrl_hover : pal.ctrl_fill));
        ctx.fill_rounded_rect(ring, sz / 2, bg);
        ctx.stroke_rounded_rect(ring, sz / 2, pal.border_width,
                                en ? pal.ctrl_border_strong : pal.divider);
    }

    const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
    if (f && !label_.empty()) {
        int32_t lh = phys_to_logical(f->line_height(), ctx.scale_120());
        int32_t ty = cb.y + ui::max(0, (cb.h - lh) / 2);
        ctx.draw_text(*f, ring.x + sz + 8, ty, label_.c_str(),
                      en ? pal.text_primary : pal.text_disabled);
    }

    if (focus_visible_) {
        draw_focus_indicator(ctx, bounds_, pal.radius_ctrl);
    }
}

bool RadioButton::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        pressed_ = true;
        invalidate();
        return true;
    }
    if (ev.kind == PointerEventKind::Up && ev.button == MouseButton::Left) {
        bool was = pressed_;
        pressed_ = false;
        invalidate();
        if (was && pt_in_rect(bounds_, ev.x, ev.y)) {
            set_selected(true);
        }
        return true;
    }
    return false;
}

bool RadioButton::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_SPACE || ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER) {
        set_selected(true);
        return true;
    }
    if (group_ && (ev.keycode == KEY_DOWN || ev.keycode == KEY_RIGHT)) {
        group_->select_offset(1);
        return true;
    }
    if (group_ && (ev.keycode == KEY_UP || ev.keycode == KEY_LEFT)) {
        group_->select_offset(-1);
        return true;
    }
    return false;
}

void RadioButton::on_hover_changed(bool) {
    invalidate();
}

/* ---------------- 6. ToggleSwitch ---------------- */

ToggleSwitch::ToggleSwitch(const char *label, bool on)
    : label_(label ? label : ""), on_(on), pressed_(false), thumb_t_(on ? 1.0f : 0.0f) {
    focusable_ = true;
}

void ToggleSwitch::set_label(const char *label) {
    label_ = label ? label : "";
    invalidate_layout();
}

void ToggleSwitch::set_on(bool on) {
    if (on_ != on) {
        on_ = on;
        thumb_t_ = on_ ? 1.0f : 0.0f;
        invalidate();
        if (on_change) {
            on_change(on_);
        }
    }
}

void ToggleSwitch::toggle() {
    if (!effectively_enabled()) {
        return;
    }
    set_on(!on_);
}

void ToggleSwitch::set_thumb_progress(float t) {
    thumb_t_ = ui::clamp(t, 0.0f, 1.0f);
    invalidate();
}

Size ToggleSwitch::measure(Size available) {
    (void)available;
    gfx::TextMetrics m = fonts().measure_style(TextStyle::Body, label_.c_str());
    int32_t w = 40 + (label_.empty() ? 0 : 10 + m.width);
    int32_t h = ui::max(24, m.height + 4);
    measured_size_ = apply_constraints(Size{w + padding_.horiz(), h + padding_.vert()});
    return measured_size_;
}

void ToggleSwitch::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    bool en = effectively_enabled();
    gfx::Rect cb = content_bounds();
    int32_t pw = 40;
    int32_t ph = 20;
    gfx::Rect pill{cb.x, cb.y + ui::max(0, (cb.h - ph) / 2), pw, ph};

    if (on_) {
        gfx::Color acc = !en ? pal.ctrl_disabled
                             : (pressed_ ? pal.accent_pressed
                                         : (hovered_ ? pal.accent_hover : pal.accent));
        ctx.fill_rounded_rect(pill, ph / 2, acc);
    } else {
        gfx::Color bg = !en ? pal.ctrl_disabled
                            : (pressed_ ? pal.ctrl_pressed
                                        : (hovered_ ? pal.ctrl_hover : pal.ctrl_fill));
        ctx.fill_rounded_rect(pill, ph / 2, bg);
        ctx.stroke_rounded_rect(pill, ph / 2, pal.border_width,
                                en ? pal.ctrl_border_strong : pal.divider);
    }

    int32_t thumb_sz = hovered_ ? 14 : 12;
    int32_t x_off = pill.x + (ph - thumb_sz) / 2;
    int32_t x_on = pill.x + pw - thumb_sz - (ph - thumb_sz) / 2;
    int32_t tx = x_off + static_cast<int32_t>(static_cast<float>(x_on - x_off) * thumb_t_ + 0.5f);
    int32_t ty = pill.y + (ph - thumb_sz) / 2;
    gfx::Color thumb_col =
        on_ ? (en ? pal.text_on_accent : pal.text_disabled)
            : (en ? pal.text_secondary : pal.text_disabled);
    ctx.fill_rounded_rect(gfx::Rect{tx, ty, thumb_sz, thumb_sz}, thumb_sz / 2, thumb_col);

    const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
    if (f && !label_.empty()) {
        int32_t lh = phys_to_logical(f->line_height(), ctx.scale_120());
        int32_t text_y = cb.y + ui::max(0, (cb.h - lh) / 2);
        ctx.draw_text(*f, pill.x + pw + 10, text_y, label_.c_str(),
                      en ? pal.text_primary : pal.text_disabled);
    }

    if (focus_visible_) {
        draw_focus_indicator(ctx, bounds_, pal.radius_ctrl);
    }
}

bool ToggleSwitch::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        pressed_ = true;
        invalidate();
        return true;
    }
    if (ev.kind == PointerEventKind::Up && ev.button == MouseButton::Left) {
        bool was = pressed_;
        pressed_ = false;
        invalidate();
        if (was && pt_in_rect(bounds_, ev.x, ev.y)) {
            toggle();
        }
        return true;
    }
    return false;
}

bool ToggleSwitch::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_SPACE || ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER) {
        toggle();
        return true;
    }
    return false;
}

void ToggleSwitch::on_hover_changed(bool) {
    invalidate();
}

/* ---------------- 7. Slider ---------------- */

Slider::Slider(float min_val, float max_val, float value, Orientation orient)
    : min_(min_val), max_(max_val > min_val ? max_val : min_val + 1.0f),
      value_(ui::clamp(value, min_, max_)), step_(1.0f), orient_(orient), dragging_(false) {
    focusable_ = true;
}

void Slider::set_range(float min_val, float max_val) {
    min_ = min_val;
    max_ = max_val > min_val ? max_val : min_val + 1.0f;
    value_ = ui::clamp(value_, min_, max_);
    invalidate();
}

void Slider::set_value(float v) {
    float clamped = ui::clamp(v, min_, max_);
    if (fabsf(clamped - value_) > 1e-5f) {
        value_ = clamped;
        invalidate();
        if (on_change) {
            on_change(value_);
        }
    }
}

void Slider::set_from_pointer(int32_t x, int32_t y) {
    gfx::Rect cb = content_bounds();
    int32_t r = 9;
    float frac = 0.0f;
    if (orient_ == Orientation::Horizontal) {
        int32_t span = ui::max(1, cb.w - r * 2);
        frac = static_cast<float>(x - (cb.x + r)) / static_cast<float>(span);
    } else {
        int32_t span = ui::max(1, cb.h - r * 2);
        frac = 1.0f - static_cast<float>(y - (cb.y + r)) / static_cast<float>(span);
    }
    frac = ui::clamp(frac, 0.0f, 1.0f);
    float raw = min_ + frac * (max_ - min_);
    if (step_ > 0.0f) {
        raw = min_ + floorf((raw - min_) / step_ + 0.5f) * step_;
    }
    set_value(raw);
}

Size Slider::measure(Size available) {
    (void)available;
    Size desired = (orient_ == Orientation::Horizontal) ? Size{180, 24} : Size{24, 140};
    measured_size_ = apply_constraints(
        Size{desired.w + padding_.horiz(), desired.h + padding_.vert()});
    return measured_size_;
}

void Slider::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    bool en = effectively_enabled();
    gfx::Rect cb = content_bounds();
    float frac = (value_ - min_) / (max_ - min_);
    frac = ui::clamp(frac, 0.0f, 1.0f);

    int32_t thumb_r = 9;
    gfx::Color track_bg = en ? pal.ctrl_border : pal.divider;
    gfx::Color fill_col = en ? pal.accent : pal.text_disabled;

    int32_t tx = 0;
    int32_t ty = 0;
    if (orient_ == Orientation::Horizontal) {
        int32_t cy = cb.y + cb.h / 2;
        int32_t x0 = cb.x + thumb_r;
        int32_t span = ui::max(1, cb.w - thumb_r * 2);
        tx = x0 + static_cast<int32_t>(frac * static_cast<float>(span) + 0.5f);
        ty = cy;
        ctx.fill_rounded_rect(gfx::Rect{x0, cy - 2, span, 4}, 2, track_bg);
        ctx.fill_rounded_rect(gfx::Rect{x0, cy - 2, ui::max(0, tx - x0), 4}, 2, fill_col);
    } else {
        int32_t cx = cb.x + cb.w / 2;
        int32_t y0 = cb.y + thumb_r;
        int32_t span = ui::max(1, cb.h - thumb_r * 2);
        tx = cx;
        ty = y0 + static_cast<int32_t>((1.0f - frac) * static_cast<float>(span) + 0.5f);
        ctx.fill_rounded_rect(gfx::Rect{cx - 2, y0, 4, span}, 2, track_bg);
        ctx.fill_rounded_rect(gfx::Rect{cx - 2, ty, 4, ui::max(0, y0 + span - ty)}, 2, fill_col);
    }

    /* Windows 11 double-circle thumb (outer ring + accent center dot). */
    gfx::Rect outer{tx - thumb_r, ty - thumb_r, thumb_r * 2, thumb_r * 2};
    ctx.fill_rounded_rect(outer, thumb_r, pal.ctrl_fill);
    ctx.stroke_rounded_rect(outer, thumb_r, pal.border_width,
                            en ? pal.ctrl_border_strong : pal.divider);
    int32_t inner_r = dragging_ ? 4 : (hovered_ ? 6 : 5);
    ctx.fill_rounded_rect(gfx::Rect{tx - inner_r, ty - inner_r, inner_r * 2, inner_r * 2}, inner_r,
                          fill_col);

    if (focus_visible_) {
        draw_focus_indicator(ctx, bounds_, pal.radius_ctrl);
    }
}

bool Slider::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        dragging_ = true;
        set_from_pointer(ev.x, ev.y);
        return true;
    }
    if (ev.kind == PointerEventKind::Motion && dragging_) {
        set_from_pointer(ev.x, ev.y);
        return true;
    }
    if (ev.kind == PointerEventKind::Up && ev.button == MouseButton::Left && dragging_) {
        dragging_ = false;
        invalidate();
        return true;
    }
    return false;
}

bool Slider::on_wheel(const WheelEvent &ev) {
    if (!effectively_enabled() || ev.dy == 0) {
        return false;
    }
    float dir = (ev.dy < 0) ? 1.0f : -1.0f;
    set_value(value_ + dir * step_);
    return true;
}

bool Slider::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down) {
        return false;
    }
    float big = ui::max(step_, (max_ - min_) * 0.1f);
    if (ev.keycode == KEY_RIGHT || ev.keycode == KEY_UP) {
        set_value(value_ + step_);
        return true;
    }
    if (ev.keycode == KEY_LEFT || ev.keycode == KEY_DOWN) {
        set_value(value_ - step_);
        return true;
    }
    if (ev.keycode == KEY_PAGEUP) {
        set_value(value_ + big);
        return true;
    }
    if (ev.keycode == KEY_PAGEDOWN) {
        set_value(value_ - big);
        return true;
    }
    if (ev.keycode == KEY_HOME) {
        set_value(min_);
        return true;
    }
    if (ev.keycode == KEY_END) {
        set_value(max_);
        return true;
    }
    return false;
}

void Slider::on_hover_changed(bool) {
    invalidate();
}

/* ---------------- 12. ProgressBar ---------------- */

ProgressBar::ProgressBar(float value, bool indeterminate)
    : value_(ui::clamp(value, 0.0f, 1.0f)), indeterminate_(indeterminate), pulse_phase_(0.0f) {}

void ProgressBar::set_value(float v) {
    float c = ui::clamp(v, 0.0f, 1.0f);
    if (fabsf(c - value_) > 1e-5f) {
        value_ = c;
        invalidate();
    }
}

void ProgressBar::set_indeterminate(bool ind) {
    if (indeterminate_ != ind) {
        indeterminate_ = ind;
        invalidate();
    }
}

void ProgressBar::set_pulse_phase(float phase) {
    pulse_phase_ = phase - floorf(phase);
    invalidate();
}

Size ProgressBar::measure(Size available) {
    (void)available;
    measured_size_ = apply_constraints(Size{180 + padding_.horiz(), 8 + padding_.vert()});
    return measured_size_;
}

void ProgressBar::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    gfx::Rect cb = content_bounds();
    int32_t bar_h = ui::clamp(cb.h, 4, 6);
    int32_t y = cb.y + (cb.h - bar_h) / 2;
    gfx::Rect track{cb.x, y, cb.w, bar_h};
    ctx.fill_rounded_rect(track, bar_h / 2, pal.divider);

    if (indeterminate_) {
        int32_t seg_w = ui::max(24, cb.w / 3);
        int32_t travel = cb.w + seg_w;
        int32_t sx = cb.x - seg_w + static_cast<int32_t>(pulse_phase_ * static_cast<float>(travel));
        gfx::Rect seg = gfx::Rect{sx, y, seg_w, bar_h}.intersect(track);
        if (!seg.empty()) {
            ctx.fill_rounded_rect(seg, bar_h / 2, pal.accent);
        }
    } else if (value_ > 0.0f) {
        int32_t fw = static_cast<int32_t>(static_cast<float>(cb.w) * value_ + 0.5f);
        if (fw > 0) {
            ctx.fill_rounded_rect(gfx::Rect{cb.x, y, ui::min(fw, cb.w), bar_h}, bar_h / 2,
                                  pal.accent);
        }
    }
}

/* ---------------- 13. ScrollBar ---------------- */

ScrollBar::ScrollBar(Orientation orient)
    : orient_(orient), content_(100), viewport_(100), pos_(0), dragging_(false),
      drag_start_mouse_(0), drag_start_pos_(0) {}

void ScrollBar::set_metrics(int32_t content_size, int32_t viewport_size, int32_t scroll_pos) {
    content_ = ui::max(1, content_size);
    viewport_ = ui::max(1, viewport_size);
    pos_ = ui::clamp(scroll_pos, 0, max_pos());
    invalidate();
}

Size ScrollBar::measure(Size available) {
    (void)available;
    Size d = (orient_ == Orientation::Vertical) ? Size{12, 100} : Size{100, 12};
    measured_size_ = apply_constraints(d);
    return measured_size_;
}

gfx::Rect ScrollBar::thumb_rect() const {
    gfx::Rect cb = content_bounds();
    if (cb.empty() || content_ <= 0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    if (orient_ == Orientation::Vertical) {
        int32_t th = ui::clamp(
            static_cast<int32_t>((static_cast<int64_t>(cb.h) * viewport_) / content_), 20, cb.h);
        int32_t travel = ui::max(1, cb.h - th);
        int32_t ty = cb.y + (max_pos() > 0 ? static_cast<int32_t>((static_cast<int64_t>(pos_) * travel) / max_pos()) : 0);
        return gfx::Rect{cb.x + 2, ty, ui::max(4, cb.w - 4), th};
    }
    int32_t tw = ui::clamp(
        static_cast<int32_t>((static_cast<int64_t>(cb.w) * viewport_) / content_), 20, cb.w);
    int32_t travel = ui::max(1, cb.w - tw);
    int32_t tx = cb.x + (max_pos() > 0 ? static_cast<int32_t>((static_cast<int64_t>(pos_) * travel) / max_pos()) : 0);
    return gfx::Rect{tx, cb.y + 2, tw, ui::max(4, cb.h - 4)};
}

void ScrollBar::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    ctx.fill_rounded_rect(bounds_, 4, pal.ctrl_hover);
    gfx::Rect tr = thumb_rect();
    if (!tr.empty()) {
        gfx::Color tc = dragging_ ? pal.text_primary
                                  : (hovered_ ? pal.text_secondary : pal.ctrl_border_strong);
        int32_t rad = ui::min(tr.w, tr.h) / 2;
        ctx.fill_rounded_rect(tr, rad, tc);
    }
}

bool ScrollBar::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled() || max_pos() <= 0) {
        return false;
    }
    gfx::Rect tr = thumb_rect();
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        if (pt_in_rect(tr, ev.x, ev.y)) {
            dragging_ = true;
            drag_start_mouse_ = (orient_ == Orientation::Vertical) ? ev.y : ev.x;
            drag_start_pos_ = pos_;
            invalidate();
            return true;
        }
        int32_t page = ui::max(16, viewport_ - 16);
        bool before = (orient_ == Orientation::Vertical) ? (ev.y < tr.y) : (ev.x < tr.x);
        int32_t next = ui::clamp(pos_ + (before ? -page : page), 0, max_pos());
        if (next != pos_) {
            pos_ = next;
            invalidate();
            if (on_scroll) on_scroll(pos_);
        }
        return true;
    }
    if (ev.kind == PointerEventKind::Motion && dragging_) {
        gfx::Rect cb = content_bounds();
        int32_t travel =
            (orient_ == Orientation::Vertical) ? ui::max(1, cb.h - tr.h) : ui::max(1, cb.w - tr.w);
        int32_t delta = ((orient_ == Orientation::Vertical) ? ev.y : ev.x) - drag_start_mouse_;
        int32_t next = ui::clamp(
            drag_start_pos_ +
                static_cast<int32_t>((static_cast<int64_t>(delta) * max_pos()) / travel),
            0, max_pos());
        if (next != pos_) {
            pos_ = next;
            invalidate();
            if (on_scroll) on_scroll(pos_);
        }
        return true;
    }
    if (ev.kind == PointerEventKind::Up && ev.button == MouseButton::Left && dragging_) {
        dragging_ = false;
        invalidate();
        return true;
    }
    return false;
}

void ScrollBar::on_hover_changed(bool) {
    invalidate();
}

} // namespace ui
