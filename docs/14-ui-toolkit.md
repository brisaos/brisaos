# UI Toolkit (`libui.a`)

This document describes BrisaOS's native C++17 retained-mode UI toolkit (roadmap Phase 9, milestone `v0.10`). Per [ADR 0017](decisions/0017-ui-toolkit.md), the toolkit lives in `src/ui/` (namespace `ui`), builds as a static library `build/libui.a` with `-std=c++17 -fno-exceptions -fno-rtti -nostdinc++` (zero `libstdc++`, zero new external dependencies), and powers all native apps and the upcoming Phase 10 desktop shell with a consistent Windows 11-inspired look.

---

## Overview

| Component | Installed as / Output | Source | Purpose |
| :--- | :--- | :--- | :--- |
| Freestanding core | `build/libui.a` | [`src/ui/base.hpp`](../src/ui/base.hpp), [`base.cpp`](../src/ui/base.cpp) | Heap operators, `__cxa_pure_virtual`, `Vec<T>`, `String`, `Callback<R(Args...)>`, `DamageTracker`, HiDPI coordinate scaling, `monotonic_ms()` |
| Input & resize events | `build/libui.a` | [`src/ui/event.hpp`](../src/ui/event.hpp) | Normalized `PointerEvent`, `WheelEvent`, `KeyEvent`, `ResizeEvent`, mouse buttons, modifier bitmasks |
| Event loop | `build/libui.a` | [`src/ui/loop.hpp`](../src/ui/loop.hpp), [`loop.cpp`](../src/ui/loop.cpp) | `poll()` + `timerfd` + `eventfd` single-threaded loop sleeping at ~0% idle CPU |
| Wayland client & surfaces | `build/libui.a` | [`src/ui/app.hpp`](../src/ui/app.hpp), [`app.cpp`](../src/ui/app.cpp) | `App`, `Window`, `Popup`, double-buffered `ShmSurface` with stale-damage tracking, SSD (`zxdg_decoration_manager_v1`), HiDPI (`wp_viewporter` + `wp_fractional_scale_v1`), `libxkbcommon` keymap + key repeat |
| Widget base & host | `build/libui.a` | [`src/ui/widget.hpp`](../src/ui/widget.hpp), [`widget.cpp`](../src/ui/widget.cpp) | `PaintContext` (HiDPI wrapper + clip stack), `Widget` retained node, `WidgetHost` (incremental layout, damage routing, hover/capture/focus, overlays) |
| Layout containers | `build/libui.a` | [`src/ui/layout.hpp`](../src/ui/layout.hpp), [`layout.cpp`](../src/ui/layout.cpp) | `Box`, `FlexBox` (`Row`, `Column`), `Grid` (fixed/auto/fr tracks + spans), `ScrollView` |
| Typography cache | `build/libui.a` | [`src/ui/font_manager.hpp`](../src/ui/font_manager.hpp), [`font_manager.cpp`](../src/ui/font_manager.cpp) | LRU FreeType/HarfBuzz cache for Inter (`Regular`, `SemiBold`) & Cascadia Mono across `TextStyle` (`Caption`, `Body`, `Subtitle`, `Title`) and HiDPI/text scaling |
| Core widgets (16) | `build/libui.a` | [`src/ui/widgets.hpp`](../src/ui/widgets.hpp), [`widgets_basic.cpp`](../src/ui/widgets_basic.cpp), [`widgets_views.cpp`](../src/ui/widgets_views.cpp), [`widgets_overlay.cpp`](../src/ui/widgets_overlay.cpp) | All 16 native controls, list/tree/tab views, menus, and modal dialogs |
| Text editing & IME | `build/libui.a` | [`src/ui/text_edit.hpp`](../src/ui/text_edit.hpp), [`text_edit.cpp`](../src/ui/text_edit.cpp) | UTF-8 boundary/word navigation, `TextDocument` (selection, multi-line, coalesced undo/redo), pluggable `Clipboard`, `zwp_text_input_v3`-ready `ImeState`/`ImeClient` |
| Theme engine | `build/libui.a` | [`src/ui/theme.hpp`](../src/ui/theme.hpp), [`theme.cpp`](../src/ui/theme.cpp) | Windows 11 design tokens (Light, Dark, High Contrast), custom accent derivation with WCAG luminance/contrast, deterministic software Mica, Acrylic, and elevation shadows |
| Icon registry & set | `/usr/share/icons/*.png` | [`src/ui/icons.hpp`](../src/ui/icons.hpp), [`icons.cpp`](../src/ui/icons.cpp), [`share/icons/`](../share/icons/) | 42 original MIT-licensed PNG icons (35 monochrome tintable 80×80 UI glyphs + full-color 128×128 BrisaOS logo & app icons), area-resampled via `libpng` with HiDPI LRU caching |
| Animations | `build/libui.a` | [`src/ui/animation.hpp`](../src/ui/animation.hpp), [`animation.cpp`](../src/ui/animation.cpp) | Cubic-bezier solver, Fluent easing curves, scalar/color/rect lerp, Open/Close/Minimize/Restore transitions, demand-driven `Animator` |
| Accessibility | `build/libui.a` | [`src/ui/a11y.hpp`](../src/ui/a11y.hpp), [`a11y.cpp`](../src/ui/a11y.cpp) | Depth-first Tab / Shift+Tab navigation, modal focus trapping, scroll-into-view, focus rings, High Contrast toggle, text scaling, reduced motion |
| Localization | `/usr/share/locale/*.lang` | [`src/ui/i18n.hpp`](../src/ui/i18n.hpp), [`i18n.cpp`](../src/ui/i18n.cpp), [`share/locale/`](../share/locale/) | UTF-8 `key = value` catalogs shipping English (`en`) and Spanish (`es`), POSIX locale detection, English fallback, `{0}/{1}/{2}` formatting, plurals |
| Widget gallery | `/bin/ui-gallery` | [`src/ui/ui_gallery.cpp`](../src/ui/ui_gallery.cpp) | Native demo app showcasing all 16 widgets, themes, icons, and languages; drives the QEMU screenshot regression suite |

### Measured Footprint

- Static toolkit archive `build/libui.a`: **~583 KiB**.
- Static native app `/bin/ui-gallery` (linking `libui.a`, `gfx::Canvas`/`Font`/`Image`, `libwayland-client`, `libxkbcommon`, FreeType, HarfBuzz, PlutoSVG/PlutoVG, libpng, libjpeg, zlib, and static `musl` with `-Wl,--gc-sections`): **~2.3 MiB** unstripped.
- Total `build/initramfs.cpio.gz` including kernel modules, Mesa GBM/GLES2, fonts, icons, locales, `compositor`, `havoc`, and `ui-gallery`: **~13 MiB**.

---

## Freestanding C++17 Runtime & Containers (`base.hpp`)

All BrisaOS C++ builds pass `-std=c++17 -fno-exceptions -fno-rtti -nostdinc++` with no `libstdc++` ([ADR 0017](decisions/0017-ui-toolkit.md)). [`src/ui/base.hpp`](../src/ui/base.hpp) and [`src/ui/base.cpp`](../src/ui/base.cpp) supply the minimal runtime needed by widgets and apps:

- **Heap & virtual dispatch:** global `operator new` / `operator delete` (and sized/array variants) delegating to `malloc` / `free`, placement `operator new`, and `__cxa_pure_virtual`. Avoid function-local `static` variables with non-trivial constructors (no `__cxa_guard_acquire`); process-wide singletons (`fonts()`, `clipboard()`, `icons()`, `a11y()`, `i18n()`) are lazily heap-allocated on first access.
- **`ui::Vec<T>`:** growable array supporting both trivial and non-trivial movable/copyable types (`push_back`, `insert`, `erase`, `pop_back`, `reserve`, `clear`, range-for iterators).
- **`ui::String`:** null-terminated UTF-8 byte string (`append`, `insert`, `erase`, `substr`, `find`, `clear`, `c_str`, `size`, equality comparisons).
- **`ui::Callback<R(Args...)>`:** type-erased callable with 32-byte inline small-buffer storage (zero heap allocation for typical lambda captures) and automatic heap fallback for larger closures.
- **`ui::DamageTracker`:** tracks up to 32 dirty logical rectangles (`add`, `add_all`, `rects`, `bounds`, `clear`), collapsing to a conservative bounding union on overflow so changed pixels are never dropped.
- **HiDPI math:** `scale_to_phys(logical, scale_120)` and `phys_to_logical(phys, scale_120)` convert between logical coordinates and physical pixels using Wayland fractional scale units (`120` = 100%, `150` = 125%, `180` = 150%, `240` = 200%).

---

## Event Loop & Wayland Integration (`loop.hpp`, `app.hpp`)

### `ui::EventLoop`

[`src/ui/loop.hpp`](../src/ui/loop.hpp) implements a single-threaded loop built directly on Linux `poll()`, `timerfd_create(CLOCK_MONOTONIC)`, and `eventfd()`:

- **Timers:** `add_timer(delay_ms, interval_ms, cb)` creates a non-blocking `timerfd` for one-shot (`interval_ms == 0`) or repeating timers; `cancel_timer(id)` closes the descriptor safely even from inside a timer callback.
- **File descriptors:** `add_fd(fd, events, cb)`, `update_fd(id, events)`, and `remove_fd(id)` watch arbitrary descriptors (sockets, pipes, signalfd).
- **Idle callbacks & external fds:** `post_idle(cb)` schedules work on the next iteration via `eventfd`; `set_external_fd()` integrates Wayland's `wl_display_prepare_read()` / `wl_display_read_events()` protocol cleanly.
- **~0% idle CPU:** when no timers are armed and no Wayland events or damage are pending, `poll()` blocks indefinitely with timeout `-1` (`tests/test_ui_core.cpp` verifies idle sleep wakes zero times).

### `ui::App`, `ui::Window`, and `ui::Popup`

[`src/ui/app.hpp`](../src/ui/app.hpp) connects to the Wayland compositor over `$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY` (`wayland-0`):

- **Globals bound:** `wl_compositor`, `wl_shm`, `wl_seat` (pointer + keyboard), `wl_output`, `xdg_wm_base`, `zxdg_decoration_manager_v1`, `wp_viewporter`, and `wp_fractional_scale_manager_v1`.
- **Keyboard handling:** receives the compositor's XKB v1 keymap `memfd` via `wl_keyboard.keymap`, compiles it with `libxkbcommon` (`xkb_keymap_new_from_string` + `xkb_state`), decodes keysyms and UTF-8 strings (`KeyEvent::keysym`, `KeyEvent::utf8`), tracks modifier masks (`MOD_SHIFT`, `MOD_CTRL`, `MOD_ALT`, `MOD_SUPER`, `MOD_CAPS`), and drives client-side key repeat using `wl_keyboard.repeat_info` on an `EventLoop` timer.
- **Double-buffered `ui::ShmSurface`:** allocates two `memfd`-backed `wl_shm_pool` slots per window/popup, tracks per-slot `stale_damage` so only damaged rectangles are repainted onto the free slot (matching the compositor's buffer-age-2 strategy), sets `wl_surface_set_opaque_region` for opaque `WL_SHM_FORMAT_XRGB8888` windows, premultiplies damaged regions for transparent `WL_SHM_FORMAT_ARGB8888` surfaces, configures `wp_viewport` destination sizes for HiDPI buffers, and throttles commits via `wl_surface.frame` callbacks.
- **Windows & popups:** `App::create_window(WindowOptions)` requests server-side decorations by default (`client_side_decorations = false`, per [ADR 0014](decisions/0014-window-decorations.md)) and exposes `set_title`, `set_min_size`, `set_max_size`, `set_maximized`, `set_fullscreen`, `set_minimized`, `start_interactive_move`, `start_interactive_resize`, `invalidate`, `invalidate_rect`, and callbacks (`on_paint`, `on_pointer`, `on_wheel`, `on_key`, `on_resize`, `on_focus`, `on_close`, `on_frame`). `App::create_popup(PopupOptions)` creates `xdg_popup` surfaces positioned with `xdg_positioner` anchor/gravity/flip/slide rules.

---

## Retained Widget Tree & Layout System (`widget.hpp`, `layout.hpp`)

### `ui::PaintContext`, `ui::Widget`, and `ui::WidgetHost`

- **`ui::PaintContext`:** wraps `gfx::Canvas` in logical coordinates (`fill_rect`, `stroke_rect`, `fill_rounded_rect`, `stroke_rounded_rect`, `draw_line_aa`, `draw_line_thick`, `draw_text`, `blit_image`, `blit_image_scaled`) while automatically scaling geometry to physical pixels (`scale_120`) and maintaining a 32-level intersected logical clip stack (`push_clip` / `pop_clip`).
- **`ui::Widget`:** owns its child widgets (`add_child`, `insert_child`, `remove_child`, `clear_children`; detaching a child notifies its `WidgetHost` so hover, capture, focus, and overlay references into the removed subtree are cleared), layout properties (`padding`, `margin`, `fixed`/`min`/`max` size, `flex`, `align_self`, `grid_row`/`col`/`span`), state (`visible`, `enabled`, `focusable`, `focused`, `focus_visible`, `hovered`), accessibility metadata (`accessible_name`, `tooltip`), and virtual hooks (`measure`, `arrange`, `paint`, `hit_test`, `on_pointer`, `on_wheel`, `on_key`, `on_focus_changed`, `on_hover_changed`, `ensure_child_visible`).
- **`ui::WidgetHost`:** attaches to a `ui::Window` via `attach_window(win)`, runs incremental two-pass layout (`measure` → `arrange`) only when dirty or resized, routes widget `invalidate()` calls to `Window::invalidate_rect()`, dispatches pointer/hover/capture/wheel/keyboard events, manages an in-window overlay stack (`push_overlay` / `remove_overlay` with modal input & focus trapping), and auto-registers with `ui::a11y()` so accessibility changes trigger relayout and repaint.

### Layout Containers (`layout.hpp`)

- **`ui::Box`:** single/stacked styled container with optional background color, rounded border, corner radius, padding, and horizontal/vertical `Align` (`Start`, `Center`, `End`, `Stretch`).
- **`ui::FlexBox` (`ui::Row`, `ui::Column`):** 1D flex container supporting `gap`, `MainAlign` (`Start`, `Center`, `End`, `SpaceBetween`), `Align` cross-axis alignment, per-child `AlignSelf`, and proportional space distribution via `Widget::set_flex(weight)`.
- **`ui::Grid`:** 2D CSS-like grid supporting `TrackSize::fixed(px)`, `TrackSize::auto_size()`, and `TrackSize::fr(weight)` columns/rows, `row_gap` / `col_gap`, cell alignment, auto-placement, and multi-cell spanning (`set_grid_cell(row, col, row_span, col_span)`).
- **`ui::ScrollView`:** clipped viewport supporting vertical/horizontal scrolling (`set_scroll_enabled`), mouse wheel input, draggable overlay scrollbars, and `scroll_into_view(rect)` (also invoked automatically during keyboard Tab navigation).

---

## Core Widgets (`widgets.hpp`)

All 16 native widgets paint using `active_palette()` / `active_theme()` and support HiDPI scaling, keyboard interaction, and focus rings:

| # | Widget | Key features |
| :-: | :--- | :--- |
| 1 | `Label` | Single- or multi-line wrapped UTF-8 text (`TextStyle::Caption`/`Body`/`Subtitle`/`Title`), alignment, primary/secondary/custom color |
| 2 | `Button` | `Standard`, `Accent` (primary), and `Subtle` variants; optional Fluent SVG icon (`set_icon_name`); Space/Enter activation; disabled state |
| 3 | `TextBox` | Single- or multi-line UTF-8 editor with selection, horizontal scroll, password masking, read-only mode, clipboard, undo/redo, and `ImeClient` |
| 4 | `CheckBox` | `Unchecked`, `Checked`, and `Indeterminate` states with vector checkmark/dash and Space activation |
| 5 | `RadioButton` / `RadioGroup` | Mutually exclusive radio circles with arrow-key group navigation (`select_offset`) |
| 6 | `ToggleSwitch` | Windows 11 pill toggle with `set_thumb_progress(t)` hook for animated transitions |
| 7 | `Slider` | Horizontal or vertical range slider (`min`, `max`, `step`), pointer drag, wheel, and Left/Right/Home/End keys |
| 8 | `ComboBox` | Dropdown option selector opening an Acrylic `DropdownOverlay` with arrow/Enter/Esc keyboard navigation |
| 9 | `ListView` | Scrollable single-select list with optional per-row SVG icons, Windows 11 left accent pill indicator, wheel, and keyboard navigation |
| 10 | `TreeView` | Expandable hierarchical `TreeNode` tree with indentation, expand/collapse chevrons, icons, and Up/Down/Left/Right navigation |
| 11 | `TabView` | Windows 11 tab strip with active bottom accent indicator and switchable owned content pages |
| 12 | `ProgressBar` | Determinate (`0..1`) and indeterminate pulsing progress bar |
| 13 | `ScrollBar` | Standalone interactive horizontal or vertical scrollbar (`set_metrics`, thumb drag, track click) |
| 14 | `MenuBar` | Top horizontal bar managing dropdown `ContextMenu` panels with hover-switch and keyboard navigation |
| 15 | `ContextMenu` | Acrylic floating menu overlay supporting actions, shortcut hints, disabled items, separators, and edge-clamped placement |
| 16 | `Dialog` | Modal centered overlay with backdrop scrim, elevation shadow, Acrylic card, title/message or custom body widget, primary/secondary buttons, and Esc/Enter shortcuts |

---

## Text Input, Clipboard, Undo & IME Design (`text_edit.hpp`)

[`src/ui/text_edit.hpp`](../src/ui/text_edit.hpp) cleanly separates text buffer semantics from widget painting:

- **UTF-8 utilities:** `utf8_prev`, `utf8_next`, `utf8_clamp_boundary`, `utf8_word_left`, `utf8_word_right`, and `utf8_codepoint_count` keep caret and selection offsets strictly on codepoint boundaries across ASCII, Latin accented characters, CJK, and 4-byte emoji.
- **`ui::TextDocument`:** manages caret/anchor selection, double-click word selection (`select_word_at`), triple-click line selection (`select_line_at`), multi-line Up/Down navigation preserving column, and a 128-entry undo/redo history (`MAX_UNDO`) that coalesces consecutive typing or backspacing within a time window while breaking coalescing at whitespace/newlines.
- **Shortcuts in `ui::TextBox`:** `Ctrl+A` (select all), `Ctrl+C` / `Ctrl+X` / `Ctrl+V` (clipboard; Copy/Cut blocked in password mode), `Ctrl+Z` / `Ctrl+Y` / `Ctrl+Shift+Z` (undo/redo), `Shift+Arrows`/`Home`/`End` (extend selection), `Ctrl+Left`/`Right` (word jump), and `Ctrl+Backspace`/`Delete` (word erase).
- **Pluggable `ui::Clipboard`:** process-wide UTF-8 storage via `ui::clipboard()` with `set_provider(getter, setter)` ready for Wayland `wl_data_device_manager` clipboard sharing in Phase 12 (`12.6`).
- **IME-ready `ui::ImeClient`:** `TextBox` implements `ime_set_preedit`, `ime_commit_text`, `ime_delete_surrounding`, `ime_surrounding_text` (capped to 4000 bytes), and `ime_cursor_rect()`, matching `zwp_text_input_v3` semantics and rendering active preedit text with an underline and cursor offset so Wayland IME support can plug directly in without widget rewrites.

---

## Theme Engine & Original Icon Set (`theme.hpp`, `icons.hpp`)

### Design Tokens & Materials (`theme.hpp`)

[`src/ui/theme.hpp`](../src/ui/theme.hpp) depends **only** on `gfx::Canvas` (`canvas.hpp`), allowing the compositor and Phase 10 desktop shell to share identical design tokens (including `titlebar_*` chrome tokens) without pulling in the widget tree:

- **Modes:** `ThemeMode::Light`, `ThemeMode::Dark`, and `ThemeMode::HighContrast` (WCAG AAA ≥ 7:1 contrast on pure black with 2 px borders and high-luminance cyan/yellow indicators).
- **Accent derivation:** `make_theme(mode, accent)` derives `accent_hover`, `accent_pressed`, `accent_subtle`, `selection_bg`, and automatically selects dark or light `text_on_accent` using WCAG 2.1 `relative_luminance()` and `contrast_ratio()`.
- **Deterministic software materials:**
  - `draw_mica_backdrop(canvas, rect, tokens)`: subtle ambient accent-bloom frosted window backdrop (clips cleanly to dirty rects for seamless partial repaints).
  - `draw_acrylic_surface(canvas, rect, radius, tokens)`: translucent layered surface with deterministic low-amplitude grain texture and specular highlight border for flyouts, menus, and dialogs.
  - `draw_elevation_shadow(canvas, rect, radius, elevation)`: layered rounded drop shadow for elevated surfaces.
- **Global synchronization:** `ui::set_theme(mode)` / `ui::set_accent_color(accent)` update `active_theme()` and keep `active_palette()` synchronized automatically.

### Original PNG Icon Set & BrisaOS Logo (`icons.hpp`, `share/icons/`)

BrisaOS ships **42 original PNG icons** under [`share/icons/`](../share/icons/) (installed into `/usr/share/icons/` with [`share/icons/LICENSE.txt`](../share/icons/LICENSE.txt), MIT license, never copied from Microsoft Windows):

- **35 monochrome UI glyphs (`80×80` white-on-transparent PNG masks, runtime-tinted to the active theme color):** `home`, `settings`, `search`, `folder`, `file`, `check`, `close`, `plus`, `minus`, `chevron-down`, `chevron-right`, `copy`, `cut`, `paste`, `undo`, `redo`, `sun`, `moon`, `info`, `warning`, `globe`, `accessibility`, `menu`, `star`, `terminal`, `apps`, `volume`, `volume-mute`, `network`, `battery`, `bell`, `power`, `lock`, `desktop`, `user`.
- **7 full-color PNG icons (`128×128` RGBA, preserving original colors across themes):** `brisa-logo` (BrisaOS breeze-wave OS emblem, also aliased as `start`), `app-explorer`, `app-terminal`, `app-settings`, `app-editor`, `app-gallery`, and `app-gfxdemo`.

`ui::icons().draw(ctx, name, x, y, logical_size, tint)` loads `/usr/share/icons/<name>.png` (falling back to `share/icons/`, `$BRISA_OS_DIR/share/icons/`, and `../../os/share/icons/` for host tests/previews), detects whether the PNG is a pure-white monochrome mask or a full-color icon (`is_color_icon()`), resamples it to physical HiDPI size with a premultiplied-alpha area-averaging box filter (or bilinear when upscaling), and caches up to 64 entries in an LRU table. Full-color icons ignore the RGB channels of `tint` and share cache slots across tint colors.

---

## Animations & Transitions (`animation.hpp`)

[`src/ui/animation.hpp`](../src/ui/animation.hpp) provides easing curves and a demand-driven animator:

- **Easing curves (`ui::Ease`):** `Linear`, `EaseInCubic`, `EaseOutCubic`, `EaseInOutCubic`, `EaseOutQuint`, plus Windows 11 Fluent curves `FluentDecelerate` (`0.0, 0.0, 0.0, 1.0`), `FluentAccelerate` (`0.7, 0.0, 1.0, 0.5`), and `FluentStandard` (`0.8, 0.0, 0.2, 1.0`) evaluated by `cubic_bezier()`.
- **Interpolation & transitions:** `lerp_f`, `lerp_color`, `lerp_rect`, and `sample_transition(TransitionKind, eased_p)` returning `{opacity, scale, offset_y}` for `Open`, `Close`, `Minimize`, and `Restore` transitions (reusable by both overlays and the compositor).
- **`ui::Animator`:** attaches to an `EventLoop` (`attach_loop`) and runs a ~60 Hz (`16 ms`) `timerfd` **only while at least one animation track is active**, automatically disarming the timer the instant the last track completes to preserve ~0% idle CPU. When `reduced_motion()` is enabled (or synced from `ui::a11y()`), finite animations jump immediately to their target value on `start()`.

---

## Accessibility (`a11y.hpp`)

[`src/ui/a11y.hpp`](../src/ui/a11y.hpp) implements keyboard-first accessibility (screen reader AT-SPI/D-Bus integration is deferred to Phase 12 per [ADR 0017](decisions/0017-ui-toolkit.md)):

- **Keyboard navigation:** `collect_focusables(root, out)` gathers all visible, effectively enabled, focusable widgets in depth-first order. `WidgetHost::dispatch_key()` intercepts `Tab` / `Shift+Tab` and calls `move_focus_tab(host, reverse)`, cycling cleanly within the active focus scope (trapped inside modal overlays like `Dialog` or `ContextMenu`), revealing dual-ring focus indicators (`focus_visible = true`), and calling `ensure_child_visible()` on ancestor `ScrollView`s so focused controls automatically scroll into view.
- **`ui::A11yManager` (`ui::a11y()`):**
  - `set_high_contrast(bool)`: toggles `ThemeMode::HighContrast` while remembering the previous Light/Dark mode so turning High Contrast off restores it cleanly.
  - `set_text_scale(float)`: scales all `FontManager` text styles globally (clamped to `[0.75, 2.50]`) and triggers relayout across every registered `WidgetHost`.
  - `set_reduced_motion(bool)` and `set_always_show_focus_ring(bool)`: configure motion reduction and persistent keyboard focus indicators across active hosts.

---

## Localization (`i18n.hpp`, `share/locale/`)

[`src/ui/i18n.hpp`](../src/ui/i18n.hpp) provides lightweight UTF-8 localization shipping English and Spanish:

- **Catalog format:** line-oriented UTF-8 `.lang` files (`#` comments, `key = value`, `\n`/`\t`/`\\` escape sequences) under [`share/locale/en.lang`](../share/locale/en.lang) and [`share/locale/es.lang`](../share/locale/es.lang), installed into `/usr/share/locale/`. Both catalogs are verified for 100% key parity by `tests/test_ui_i18n.cpp`.
- **Detection & fallback:** `I18nManager::detect_system_locale()` inspects `LC_ALL`, `LC_MESSAGES`, and `LANG`, normalizing POSIX tags (e.g. `es_AR.UTF-8` → `es`, `en_US` → `en`). Applications can register app-specific `.lang` overlay directories via `ui::i18n().add_catalog_dir(dir)` (merged atop the core catalog for each loaded language). Lookups follow `active catalog → English catalog → raw key`, never returning `nullptr`.
- **Formatting & plurals:**
  - `ui::tr("menu.file")` returns the localized `const char *`.
  - `ui::tr_fmt("status.selected", item, view)` substitutes positional `{0}`, `{1}`, `{2}` placeholders in any order (allowing natural word order differences between English `"Selected {0} in {1}"` and Spanish `"En {1} se seleccionó {0}"`).
  - `ui::tr_plural("items.one", "items.other", count)` selects singular (`count == 1`) or plural and substitutes `{0}`.

---

## Minimal Native App Example

```cpp
#include "app.hpp"
#include "i18n.hpp"
#include "layout.hpp"
#include "theme.hpp"
#include "widgets.hpp"

int main() {
    ui::set_theme(ui::ThemeMode::Light);

    ui::App app;
    if (!app.connect()) {
        return 1;
    }

    ui::WindowOptions opts;
    opts.title = "Hello BrisaOS";
    opts.app_id = "org.brisa.hello";
    opts.width = 420;
    opts.height = 240;

    ui::Window *win = app.create_window(opts);
    if (!win) {
        return 1;
    }

    ui::WidgetHost host;
    host.attach_window(win);
    host.set_background(ui::active_theme().window_bg);

    auto *col = new ui::Column();
    col->set_padding(ui::Insets::all(16));
    col->set_gap(10);
    col->add_child(new ui::Label("Hello from libui!", ui::TextStyle::Title));

    auto *btn = new ui::Button(ui::tr("common.close"), ui::ButtonVariant::Accent);
    btn->set_icon_name("close");
    btn->on_click = [&app]() { app.quit(0); };
    col->add_child(btn);

    host.set_root(col, true);
    win->on_close = [&app]() { app.quit(0); };

    int rc = app.run();
    host.attach_window(nullptr);
    app.destroy_window(win);
    return rc;
}
```

---

## Widget Gallery & Testing (`/bin/ui-gallery`)

### Running the Gallery

Inside BrisaOS (with `/bin/compositor` running):

```bash
ui-gallery [--theme light|dark|hc] [--lang en|es] [--accent RRGGBB] \
           [--text-scale F] [--width W] [--height H] [--maximized] \
           [--show-dialog] [--no-anim] [-v]
```

The gallery displays all 16 widgets across three Fluent cards on a live Mica backdrop, allows live switching between Light, Dark, and High Contrast themes and English/Spanish catalogs, and exits cleanly on `Alt+F4`, `Ctrl+Q`, `File -> Exit`, or `SIGINT`/`SIGTERM`.

### Automated Verification

- **Host C++ unit tests (`make unit-test`):**
  - [`tests/test_ui_core.cpp`](../tests/test_ui_core.cpp) — containers, `EventLoop` timers/fd watches/idle CPU, real `ui::App`/`Window`/`Popup` Wayland roundtrip against `comp::Compositor` + `HeadlessOutput`.
  - [`tests/test_ui_layout.cpp`](../tests/test_ui_layout.cpp) — `Box`, `Row`/`Column` flex, `Grid` spans/tracks, `ScrollView`, damage tracking, and HiDPI painting.
  - [`tests/test_ui_widgets.cpp`](../tests/test_ui_widgets.cpp) — all 16 widgets, interaction, rendering, and modal overlay input trapping.
  - [`tests/test_ui_text_input.cpp`](../tests/test_ui_text_input.cpp) — UTF-8 boundaries, selection, clipboard, password guard, coalesced undo/redo, and `ImeClient`.
  - [`tests/test_ui_theme.cpp`](../tests/test_ui_theme.cpp) — Light/Dark/High Contrast WCAG contrast ratios, custom accent derivation, Mica/Acrylic/shadows, and all 24 SVG icons.
  - [`tests/test_ui_animation.cpp`](../tests/test_ui_animation.cpp) — cubic-bezier accuracy, Fluent curves, lerp, transitions, `Animator` idle timer disarm, and reduced motion.
  - [`tests/test_ui_a11y.cpp`](../tests/test_ui_a11y.cpp) — Tab/Shift+Tab cycle, modal focus trap, `ScrollView` scroll-into-view, High Contrast restore, and text scaling.
  - [`tests/test_ui_i18n.cpp`](../tests/test_ui_i18n.cpp) — `en`/`es` key parity, UTF-8 accents, `{0}/{1}` reordering, plurals, fallback, and POSIX locale detection.
- **Headless QEMU screenshot regression tests (`make screenshot-test` / `scripts/test-ui-gallery.sh`):** boots BrisaOS with `virtio-gpu`, runs `/bin/compositor` in software mode at both `800x600@100%` and `1600x1200@200%` HiDPI scale, launches `/bin/ui-gallery`, captures QEMU `screendump`s, and compares them against five committed lossless PNG references under `tests/screenshots/`:
  - `ui_gallery_light_100.png` (Light, 100%)
  - `ui_gallery_dark_100.png` (Dark, 100%)
  - `ui_gallery_light_200.png` (Light, 200% HiDPI)
  - `ui_gallery_dark_200.png` (Dark, 200% HiDPI)
  - `ui_gallery_hc_es_dialog.png` (High Contrast + Spanish + modal Dialog, 100%)

To refresh reference PNGs after intentional visual changes, run `make update-screenshots` and inspect every updated image before committing.

---

## Running Apps Directly on the Host (No QEMU)

Because `ui::App` clients are static `musl` x86_64 Linux Wayland (`xdg-shell` + `wl_shm`) binaries with local repository fallbacks for fonts (`build/fonts/`), icons (`share/icons/`), and locales (`share/locale/`), any BrisaOS Wayland application can be compiled incrementally and launched directly as a native window on a Linux Wayland desktop or Windows 11 via WSLg without rebuilding the initramfs or booting QEMU:

```bash
make list-apps                              # list built-in and discovered apps
make build-app APP=explorer                 # incrementally rebuild libui.a + explorer only
make run-app APP=explorer                   # build & open explorer in build/app-sandbox
make run-app APP=explorer ARGS="--theme dark /tmp"
make run-app APP=terminal                   # build & launch bterm (or APP=bterm)
make run-app APP=ui-gallery ARGS="--theme dark --lang es"
```

Key behaviors provided by [`scripts/run-app.sh`](../scripts/run-app.sh) and `ui::Window`:

- **Incremental builds:** only recompiled `src/ui/` objects, `build/libui.a`, and the selected app are built; `init`, utilities, the compositor, and `initramfs.cpio.gz` are skipped.
- **Automatic Wayland socket discovery:** if `XDG_RUNTIME_DIR` is unset (common in WSL2 terminals), `run-app.sh` checks `/run/user/$(id -u)` and `/mnt/wslg/runtime-dir` automatically.
- **Automatic Client-Side Decorations (CSD) fallback:** when a Wayland compositor does not advertise `zxdg_decoration_manager_v1` (such as WSLg's Weston or GNOME Mutter) or negotiates `MODE_CLIENT_SIDE`, `ui::Window` automatically draws a 32 px Windows 11-style titlebar (drag-to-move, double-click maximize, minimize/maximize/close buttons, and edge resize) and shifts client coordinates and popups transparently. Under BrisaOS's compositor (which negotiates server-side decorations), the CSD fallback stays disabled with zero overhead.
- **Safe default path for `explorer`:** if no directory argument is supplied in `ARGS`, `run-app.sh` creates and opens `build/app-sandbox/` so testing file operations never touches real user directories by accident.
