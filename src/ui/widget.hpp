#ifndef BRISA_UI_WIDGET_HPP
#define BRISA_UI_WIDGET_HPP

#include "base.hpp"
#include "canvas.hpp"
#include "event.hpp"
#include "image.hpp"
#include "text.hpp"

#include <limits.h>
#include <stdint.h>

namespace ui {

class App;
class LayerSurface;
class Widget;
class WidgetHost;
class Window;

struct Size {
    int32_t w = 0;
    int32_t h = 0;
};

struct Point {
    int32_t x = 0;
    int32_t y = 0;
};

struct Insets {
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;
    int32_t left = 0;

    static constexpr Insets all(int32_t v) { return Insets{v, v, v, v}; }
    static constexpr Insets symmetric(int32_t vert, int32_t horiz) {
        return Insets{vert, horiz, vert, horiz};
    }
    constexpr int32_t horiz() const { return left + right; }
    constexpr int32_t vert() const { return top + bottom; }
};

enum class Align : uint8_t {
    Start = 0,
    Center = 1,
    End = 2,
    Stretch = 3,
};

enum class AlignSelf : uint8_t {
    Auto = 0,
    Start = 1,
    Center = 2,
    End = 3,
    Stretch = 4,
};

enum class MainAlign : uint8_t {
    Start = 0,
    Center = 1,
    End = 2,
    SpaceBetween = 3,
};

/* Logical-coordinate painting wrapper over gfx::Canvas with HiDPI scaling and clip stack. */
class PaintContext {
  public:
    static constexpr size_t MAX_CLIP_DEPTH = 32;

    PaintContext(gfx::Canvas &canvas, uint32_t scale_120 = 120u,
                 gfx::Rect dirty_phys = {0, 0, 0, 0});

    gfx::Canvas &canvas() { return canvas_; }
    uint32_t scale_120() const { return scale_120_; }
    gfx::Rect clip_logical() const { return clip_logical_; }

    int32_t to_phys(int32_t logical) const { return scale_to_phys(logical, scale_120_); }
    gfx::Rect to_phys_rect(gfx::Rect logical) const;

    /* Pushes an intersected logical clip rectangle; returns false if clipped empty. */
    bool push_clip(gfx::Rect logical_rect);
    void pop_clip();

    void fill_rect(gfx::Rect r, gfx::Color c);
    void stroke_rect(gfx::Rect r, int32_t thickness, gfx::Color c);
    void fill_rounded_rect(gfx::Rect r, int32_t radius, gfx::Color c);
    void stroke_rounded_rect(gfx::Rect r, int32_t radius, int32_t thickness, gfx::Color c);
    void draw_line_aa(int32_t x0, int32_t y0, int32_t x1, int32_t y1, gfx::Color c);
    void draw_line_thick(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t thickness,
                         gfx::Color c);
    void draw_text(const gfx::Font &font, int32_t x, int32_t y, const char *utf8, gfx::Color c,
                   const gfx::TextOptions &opts = {});
    void draw_text_len(const gfx::Font &font, int32_t x, int32_t y, const char *utf8, size_t len,
                       gfx::Color c, const gfx::TextOptions &opts = {});
    void blit_image(int32_t x, int32_t y, const gfx::Image &img);
    void blit_image_scaled(gfx::Rect dst_logical, const gfx::Image &img);

  private:
    gfx::Canvas &canvas_;
    uint32_t scale_120_;
    gfx::Rect clip_logical_;
    gfx::Rect phys_clip_stack_[MAX_CLIP_DEPTH];
    gfx::Rect logical_clip_stack_[MAX_CLIP_DEPTH];
    size_t clip_depth_;
};

/* Base node of the retained-mode UI widget tree. */
class Widget {
  public:
    Widget();
    virtual ~Widget();

    Widget(const Widget &) = delete;
    Widget &operator=(const Widget &) = delete;

    Widget *parent() const { return parent_; }
    WidgetHost *host() const { return host_; }
    const Vec<Widget *> &children() const { return children_; }

    /* Adds child to the tree (transfers ownership to this parent). */
    Widget *add_child(Widget *child);
    Widget *insert_child(size_t index, Widget *child);

    /* Detaches child without deleting it and returns it (nullptr if not found). */
    Widget *remove_child(Widget *child);

    /* Deletes all children. */
    void clear_children();

    /* Geometry & constraints. */
    gfx::Rect bounds() const { return bounds_; }
    gfx::Rect content_bounds() const;
    Size measured_size() const { return measured_size_; }

    void set_fixed_size(int32_t w, int32_t h);
    void set_fixed_width(int32_t w);
    void set_fixed_height(int32_t h);
    int32_t fixed_width() const { return fixed_w_; }
    int32_t fixed_height() const { return fixed_h_; }

    void set_min_size(int32_t w, int32_t h);
    void set_max_size(int32_t w, int32_t h);
    int32_t min_width() const { return min_w_; }
    int32_t min_height() const { return min_h_; }
    int32_t max_width() const { return max_w_; }
    int32_t max_height() const { return max_h_; }

    void set_padding(Insets p);
    Insets padding() const { return padding_; }
    void set_margin(Insets m);
    Insets margin() const { return margin_; }

    void set_flex(float f);
    float flex() const { return flex_; }

    void set_align_self(AlignSelf a);
    AlignSelf align_self() const { return align_self_; }

    void set_grid_cell(int32_t row, int32_t col, int32_t row_span = 1, int32_t col_span = 1);
    int32_t grid_row() const { return grid_row_; }
    int32_t grid_col() const { return grid_col_; }
    int32_t grid_row_span() const { return grid_row_span_; }
    int32_t grid_col_span() const { return grid_col_span_; }

    /* Visibility, enabled, focus, and accessibility metadata. */
    void set_visible(bool visible);
    bool visible() const { return visible_; }

    void set_enabled(bool enabled);
    bool enabled() const { return enabled_; }
    bool effectively_enabled() const;

    void set_focusable(bool focusable) { focusable_ = focusable; }
    bool focusable() const { return focusable_; }
    bool focused() const { return focused_; }
    bool focus_visible() const { return focus_visible_; }
    bool hovered() const { return hovered_; }

    void set_accessible_name(const char *name) { accessible_name_ = name; }
    const String &accessible_name() const { return accessible_name_; }
    void set_tooltip(const char *tip) { tooltip_ = tip; }
    const String &tooltip() const { return tooltip_; }

    /* Marks this widget's bounds dirty for repaint, or marks layout dirty up to the root. */
    void invalidate();
    void invalidate_rect(gfx::Rect logical_rect);
    void invalidate_layout();

    /* Two-pass layout API. */
    virtual Size measure(Size available);
    virtual void arrange(gfx::Rect bounds);

    /* Painting and hit-testing. */
    virtual void paint(PaintContext &ctx);
    virtual Widget *hit_test(int32_t x, int32_t y);

    /* Input event handlers (return true when consumed). */
    virtual bool on_pointer(const PointerEvent &ev);
    virtual bool on_wheel(const WheelEvent &ev);
    virtual bool on_key(const KeyEvent &ev);
    virtual void on_focus_changed(bool focused);
    virtual void on_hover_changed(bool hovered);
    virtual void ensure_child_visible(gfx::Rect child_rect);

    /* Clamps a desired size to fixed/min/max constraints. */
    Size apply_constraints(Size desired) const;

    /* Helper: computes aligned child coordinate along one axis. */
    static void align_axis(Align align, int32_t slot_pos, int32_t slot_size, int32_t child_size,
                           int32_t margin_before, int32_t margin_after, int32_t *out_pos,
                           int32_t *out_size);

  protected:
    friend class WidgetHost;

    void set_host_recursive(WidgetHost *host);
    void paint_children(PaintContext &ctx);
    Widget *hit_test_children(int32_t x, int32_t y);

    Widget *parent_;
    WidgetHost *host_;
    Vec<Widget *> children_;

    gfx::Rect bounds_;
    Size measured_size_;
    Insets padding_;
    Insets margin_;
    int32_t fixed_w_;
    int32_t fixed_h_;
    int32_t min_w_;
    int32_t min_h_;
    int32_t max_w_;
    int32_t max_h_;
    float flex_;
    AlignSelf align_self_;
    int32_t grid_row_;
    int32_t grid_col_;
    int32_t grid_row_span_;
    int32_t grid_col_span_;

    bool visible_;
    bool enabled_;
    bool focusable_;
    bool focused_;
    bool focus_visible_;
    bool hovered_;
    bool layout_dirty_;

    String accessible_name_;
    String tooltip_;
};

/* Hosts a retained widget tree: runs incremental layout, damage routing, focus, and input. */
class WidgetHost {
  public:
    WidgetHost();
    ~WidgetHost();

    WidgetHost(const WidgetHost &) = delete;
    WidgetHost &operator=(const WidgetHost &) = delete;

    /* Attaches this host to a Wayland Window or LayerSurface so invalidations schedule repaints. */
    void attach_window(Window *win);
    Window *window() const { return window_; }
    void attach_layer_surface(LayerSurface *ls);
    LayerSurface *layer_surface() const { return layer_surface_; }

    void set_root(Widget *root, bool take_ownership = true);
    Widget *root() const { return root_; }

    /* Optional background color filled before painting the root widget (default transparent). */
    void set_background(gfx::Color c) { bg_color_ = c; }
    gfx::Color background() const { return bg_color_; }

    /* Runs layout if dirty or if viewport dimensions changed. */
    void layout(int32_t width, int32_t height);
    bool layout_dirty() const { return layout_dirty_; }
    void mark_layout_dirty();

    /* Damage notification called by Widgets. */
    void invalidate_all();
    void invalidate_rect(gfx::Rect logical_rect);
    const DamageTracker &damage() const { return damage_; }
    void clear_damage() { damage_.clear(); }

    /* Renders the widget tree into canvas clipped to dirty_phys. */
    void paint(gfx::Canvas &canvas, gfx::Rect dirty_phys, uint32_t scale_120 = 120u);

    /* Input dispatch into the widget tree. */
    bool dispatch_pointer(const PointerEvent &ev);
    bool dispatch_wheel(const WheelEvent &ev);
    bool dispatch_key(const KeyEvent &ev);

    /* Focus and capture state. */
    void set_focus(Widget *w, bool via_keyboard = false);
    Widget *focused() const { return focused_; }
    Widget *hovered() const { return hovered_; }
    Widget *captured() const { return captured_; }
    void release_capture();

    /* Overlay stack (in-window menus, dropdowns, tooltips, modal dialogs). */
    void push_overlay(Widget *overlay, bool modal = false);
    void remove_overlay(Widget *overlay);
    bool has_modal_overlay() const;
    Widget *focus_scope_root() const;

    /* Called when a widget subtree is detached or destroyed to clear dangling references. */
    void notify_widget_destroyed(Widget *w);

    Callback<void(gfx::Rect)> on_damage;

  private:
    struct OverlayEntry {
        Widget *widget;
        bool modal;
    };

    void update_hover(Widget *next_hover);
    Widget *hit_test_tree(int32_t x, int32_t y);

    Window *window_;
    LayerSurface *layer_surface_;
    Widget *root_;
    bool owns_root_;
    gfx::Color bg_color_;
    int32_t width_;
    int32_t height_;
    bool layout_dirty_;
    DamageTracker damage_;

    Widget *hovered_;
    Widget *captured_;
    Widget *focused_;
    Vec<OverlayEntry> overlays_;
};

} // namespace ui

#endif
