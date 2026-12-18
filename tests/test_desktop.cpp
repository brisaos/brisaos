#include "alt_tab.hpp"
#include "app.hpp"
#include "app_registry.hpp"
#include "auth.hpp"
#include "compositor.hpp"
#include "desktop_view.hpp"
#include "i18n.hpp"
#include "live_sync.hpp"
#include "lock_screen.hpp"
#include "notify_store.hpp"
#include "notify_ui.hpp"
#include "output.hpp"
#include "quick_settings.hpp"
#include "shell_client.hpp"
#include "snap.hpp"
#include "snap_layouts.hpp"
#include "start_menu.hpp"
#include "sys_controls.hpp"
#include "task_view.hpp"
#include "taskbar.hpp"
#include "theme.hpp"
#include "wallpaper.hpp"
#include "widget.hpp"

#include <brisa-shell-v1-client-protocol.h>

#include <assert.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace {

void pump_comp(comp::Compositor &c, int steps, int timeout_ms) {
    for (int i = 0; i < steps; i++) {
        c.step(timeout_ms);
    }
}

void test_wallpaper_modes_and_rendering() {
    desktop::WallpaperMode m = desktop::WallpaperMode::Fill;
    assert(desktop::parse_wallpaper_mode("fill", &m) && m == desktop::WallpaperMode::Fill);
    assert(desktop::parse_wallpaper_mode("fit", &m) && m == desktop::WallpaperMode::Fit);
    assert(desktop::parse_wallpaper_mode("stretch", &m) && m == desktop::WallpaperMode::Stretch);
    assert(desktop::parse_wallpaper_mode("center", &m) && m == desktop::WallpaperMode::Center);
    assert(desktop::parse_wallpaper_mode("solid", &m) && m == desktop::WallpaperMode::Solid);
    assert(!desktop::parse_wallpaper_mode("bogus", &m));

    /* 1600x1000 image into 800x600 screen */
    gfx::Rect r_fill =
        desktop::compute_wallpaper_dst_rect(1600, 1000, 800, 600, desktop::WallpaperMode::Fill);
    assert(r_fill.h == 600 && r_fill.w == 960 && r_fill.x == -80 && r_fill.y == 0);

    gfx::Rect r_fit =
        desktop::compute_wallpaper_dst_rect(1600, 1000, 800, 600, desktop::WallpaperMode::Fit);
    assert(r_fit.w == 800 && r_fit.h == 500 && r_fit.x == 0 && r_fit.y == 50);

    gfx::Rect r_stretch =
        desktop::compute_wallpaper_dst_rect(1600, 1000, 800, 600, desktop::WallpaperMode::Stretch);
    assert(r_stretch.x == 0 && r_stretch.y == 0 && r_stretch.w == 800 && r_stretch.h == 600);

    gfx::Rect r_center =
        desktop::compute_wallpaper_dst_rect(200, 100, 800, 600, desktop::WallpaperMode::Center);
    assert(r_center.x == 300 && r_center.y == 250 && r_center.w == 200 && r_center.h == 100);

    /* Render Light SVG, Dark SVG, and High Contrast solid wallpapers into offscreen buffer. */
    const int32_t W = 320;
    const int32_t H = 200;
    uint32_t *buf = static_cast<uint32_t *>(calloc(static_cast<size_t>(W * H), sizeof(uint32_t)));
    assert(buf != nullptr);
    gfx::Canvas canvas(buf, W, H, static_cast<uint32_t>(W) * 4u);

    desktop::Wallpaper wp;
    wp.use_theme_default(ui::ThemeMode::Light);
    wp.paint(canvas, gfx::Rect{0, 0, W, H}, W, H);
    uint32_t light_corner = buf[5 * W + 5];
    uint32_t light_center = buf[(H / 2) * W + (W / 2)];
    /* Light bloom wallpaper has bright sky corner and deeper blue bloom center. */
    assert(((light_corner >> 16) & 0xffu) > 150u);
    assert((light_center & 0xffu) > 140u);
    assert(light_corner != light_center);

    /* Partial dirty-rect repaint updates only the clipped sub-region from cache. */
    memset(buf, 0, static_cast<size_t>(W * H) * sizeof(uint32_t));
    wp.paint(canvas, gfx::Rect{10, 10, 40, 30}, W, H);
    assert(buf[0] == 0u);
    assert(buf[15 * W + 15] != 0u);

    wp.use_theme_default(ui::ThemeMode::Dark);
    wp.paint(canvas, gfx::Rect{0, 0, W, H}, W, H);
    uint32_t dark_corner = buf[5 * W + 5];
    assert(((dark_corner >> 16) & 0xffu) < 40u);

    wp.use_theme_default(ui::ThemeMode::HighContrast);
    wp.paint(canvas, gfx::Rect{0, 0, W, H}, W, H);
    assert(buf[5 * W + 5] == 0xff000000u);

    /* Explicit SVG load and rejection of missing files. */
    assert(!wp.load_file("/nonexistent/wallpaper.png"));
    assert(wp.load_file("share/wallpapers/brisa-bloom-dark.svg"));
    assert(wp.has_custom_file());

    free(buf);
}

void test_desktop_view_icons_and_interaction() {
    ui::set_theme(ui::ThemeMode::Light);
    ui::i18n().set_locale("en");

    ui::WidgetHost host;
    auto *view = new desktop::DesktopView();
    desktop::DesktopItem a;
    a.id = "term";
    a.label = "Terminal";
    a.icon_name = "menu";
    a.exec_cmd = "/bin/havoc";
    view->add_item(a);

    desktop::DesktopItem b;
    b.id = "gallery";
    b.label = "Widget Gallery";
    b.icon_name = "star";
    b.exec_cmd = "/bin/ui-gallery";
    view->add_item(b);

    ui::String launched_id;
    int desktop_clicks = 0;
    view->on_launch = [&](const desktop::DesktopItem &it) { launched_id = it.id; };
    view->on_desktop_clicked = [&]() { desktop_clicks++; };

    host.set_root(view, true);
    host.layout(800, 600);
    assert(view->item_count() == 2);
    assert(view->show_icons());

    gfx::Rect r0 = view->tile_rect(0);
    gfx::Rect r1 = view->tile_rect(1);
    assert(r0.x == r1.x && r1.y > r0.y); /* Column-first layout */
    assert(view->tile_at_point(r0.x + 10, r0.y + 10) == 0);
    assert(view->tile_at_point(r1.x + 10, r1.y + 10) == 1);
    assert(view->tile_at_point(700, 500) == -1);

    /* Single-click selects tile 0; double-click launches it. */
    ui::PointerEvent click0;
    click0.kind = ui::PointerEventKind::Down;
    click0.button = ui::MouseButton::Left;
    click0.x = r0.x + 12;
    click0.y = r0.y + 12;
    click0.click_count = 1;
    host.dispatch_pointer(click0);
    assert(view->selected_index() == 0);
    assert(launched_id.empty());
    assert(desktop_clicks == 1);

    click0.click_count = 2;
    host.dispatch_pointer(click0);
    assert(launched_id == "term");

    /* Keyboard arrow navigation + Enter launches tile 1; Escape clears selection. */
    launched_id.clear();
    host.set_focus(view, true);
    ui::KeyEvent down;
    down.kind = ui::KeyEventKind::Down;
    down.keycode = KEY_DOWN;
    host.dispatch_key(down);
    assert(view->selected_index() == 1);

    ui::KeyEvent enter;
    enter.kind = ui::KeyEventKind::Down;
    enter.keycode = KEY_ENTER;
    host.dispatch_key(enter);
    assert(launched_id == "gallery");

    ui::KeyEvent esc;
    esc.kind = ui::KeyEventKind::Down;
    esc.keycode = KEY_ESC;
    host.dispatch_key(esc);
    assert(view->selected_index() == -1);

    /* Toggle show_icons off hides hit-testing. */
    view->set_show_icons(false);
    assert(!view->show_icons());
    assert(view->tile_at_point(r0.x + 10, r0.y + 10) == -1);
    view->set_show_icons(true);

    /* Offscreen paint succeeds cleanly in both light and dark modes. */
    const int32_t W = 800;
    const int32_t H = 600;
    uint32_t *buf = static_cast<uint32_t *>(calloc(static_cast<size_t>(W * H), sizeof(uint32_t)));
    assert(buf != nullptr);
    gfx::Canvas canvas(buf, W, H, static_cast<uint32_t>(W) * 4u);
    host.paint(canvas, gfx::Rect{0, 0, W, H}, 120u);

    /* Right-click opens context menu overlay and toggles icons via menu item 0. */
    ui::PointerEvent rclick;
    rclick.kind = ui::PointerEventKind::Down;
    rclick.button = ui::MouseButton::Right;
    rclick.x = 300;
    rclick.y = 200;
    rclick.click_count = 1;
    host.dispatch_pointer(rclick);
    assert(host.has_modal_overlay());
    ui::KeyEvent esc2;
    esc2.kind = ui::KeyEventKind::Down;
    esc2.keycode = KEY_ESC;
    host.dispatch_key(esc2);
    assert(!host.has_modal_overlay());

    free(buf);
}

/* End-to-end wlr-layer-shell + ui::LayerSurface test against live comp::Compositor. */
void test_layer_shell_protocol_and_work_area() {
    char tmp_dir[] = "/tmp/brisa-desktop-test-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    setenv("XDG_RUNTIME_DIR", tmp_dir, 1);
    setenv("WAYLAND_DISPLAY", "wayland-desktop-test", 1);

    comp::HeadlessOutput hout;
    assert(hout.init(640, 480, 60));

    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-desktop-test";
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;

    comp::Compositor comp;
    assert(comp.init(hout.output(), cfg));

    /* Initial work area equals full 640x480 output. */
    gfx::Rect wa0 = comp.output_work_area();
    assert(wa0.x == 0 && wa0.y == 0 && wa0.w == 640 && wa0.h == 480);

    int pipe_c2p[2];
    int pipe_p2c[2];
    assert(pipe(pipe_c2p) == 0 && pipe(pipe_p2c) == 0);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        close(pipe_c2p[0]);
        close(pipe_p2c[1]);

        ui::App app;
        if (!app.connect("wayland-desktop-test") || !app.has_layer_shell()) {
            _exit(2);
        }

        /* 1. Background wallpaper layer (greenish-blue fill, exclusive_zone = -1). */
        ui::LayerSurfaceOptions bg_opts;
        bg_opts.layer = ui::Layer::Background;
        bg_opts.anchor = ui::LAYER_ANCHOR_TOP | ui::LAYER_ANCHOR_BOTTOM | ui::LAYER_ANCHOR_LEFT |
                         ui::LAYER_ANCHOR_RIGHT;
        bg_opts.exclusive_zone = -1;
        bg_opts.keyboard = ui::LayerKeyboard::OnDemand;
        bg_opts.transparent = false;
        ui::LayerSurface *bg = app.create_layer_surface(bg_opts);
        if (!bg) _exit(3);
        bg->on_paint = [](gfx::Canvas &c, gfx::Rect, uint32_t) {
            c.clear(gfx::Color::rgb(20, 90, 160));
        };

        /* 2. Bottom taskbar layer (height 48, exclusive_zone 48, solid gray). */
        ui::LayerSurfaceOptions bar_opts;
        bar_opts.layer = ui::Layer::Top;
        bar_opts.anchor =
            ui::LAYER_ANCHOR_BOTTOM | ui::LAYER_ANCHOR_LEFT | ui::LAYER_ANCHOR_RIGHT;
        bar_opts.width = 0;
        bar_opts.height = 48;
        bar_opts.exclusive_zone = 48;
        bar_opts.keyboard = ui::LayerKeyboard::None;
        bar_opts.transparent = false;
        ui::LayerSurface *bar = app.create_layer_surface(bar_opts);
        if (!bar) _exit(4);
        bar->on_paint = [](gfx::Canvas &c, gfx::Rect, uint32_t) {
            c.clear(gfx::Color::rgb(40, 44, 54));
        };

        /* 3. Normal maximized window (should fit inside 640x432 work area!). */
        ui::WindowOptions win_opts;
        win_opts.title = "MaxTest";
        win_opts.width = 200;
        win_opts.height = 150;
        win_opts.client_side_decorations = true;
        ui::Window *win = app.create_window(win_opts);
        if (!win) _exit(5);
        win->set_maximized(true);
        win->on_paint = [](gfx::Canvas &c, gfx::Rect, uint32_t) {
            c.clear(gfx::Color::rgb(220, 80, 60));
        };

        /* 4. Small Overlay layer in top-right (above normal window). */
        ui::LayerSurfaceOptions ov_opts;
        ov_opts.layer = ui::Layer::Overlay;
        ov_opts.anchor = ui::LAYER_ANCHOR_TOP | ui::LAYER_ANCHOR_RIGHT;
        ov_opts.width = 100;
        ov_opts.height = 60;
        ov_opts.margin_top = 10;
        ov_opts.margin_right = 10;
        ov_opts.keyboard = ui::LayerKeyboard::None;
        ov_opts.transparent = false;
        ui::LayerSurface *ov = app.create_layer_surface(ov_opts);
        if (!ov) _exit(6);
        ov->on_paint = [](gfx::Canvas &c, gfx::Rect, uint32_t) {
            c.clear(gfx::Color::rgb(50, 200, 90));
        };

        for (int i = 0; i < 12; i++) {
            app.roundtrip();
        }
        if (bg->width() != 640 || bg->height() != 480) _exit(7);
        if (bar->width() != 640 || bar->height() != 48) _exit(8);
        /* Maximized CSD window fits inside work area 640x432! */
        if (win->width() != 640 || win->height() != 432) _exit(9);

        char ready = '1';
        ssize_t wr = write(pipe_c2p[1], &ready, 1);
        (void)wr;

        /* Wait for parent to instruct destroying the taskbar and verifying work area restores. */
        char cmd = 0;
        while (read(pipe_p2c[0], &cmd, 1) == 1) {
            if (cmd == 'D') {
                app.destroy_layer_surface(bar);
                bar = nullptr;
                for (int i = 0; i < 6; i++) {
                    app.roundtrip();
                }
                if (win->height() != 480) _exit(10);
                char ack = '2';
                wr = write(pipe_c2p[1], &ack, 1);
                (void)wr;
            } else if (cmd == 'Q') {
                break;
            }
        }

        app.destroy_layer_surface(ov);
        app.destroy_window(win);
        app.destroy_layer_surface(bg);
        app.disconnect();
        _exit(0);
    }

    close(pipe_c2p[1]);
    close(pipe_p2c[0]);

    /* Pump compositor until child reports phase 1 ready. */
    char flag = 0;
    for (int i = 0; i < 400; i++) {
        comp.step(5);
        struct timeval tv{0, 0};
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(pipe_c2p[0], &rfds);
        if (select(pipe_c2p[0] + 1, &rfds, nullptr, nullptr, &tv) > 0) {
            if (read(pipe_c2p[0], &flag, 1) == 1) {
                break;
            }
        }
    }
    assert(flag == '1');
    pump_comp(comp, 5, 5);

    /* Work area shrunk by 48px bottom exclusive zone. */
    gfx::Rect wa1 = comp.output_work_area();
    assert(wa1.x == 0 && wa1.y == 0 && wa1.w == 640 && wa1.h == 432);

    /* Pixel stacking verification:
     * - (100, 100): normal maximized window (220, 80, 60) above background
     * - (580, 30): overlay layer (50, 200, 90) above normal window
     * - (100, 460): top taskbar layer (40, 44, 54) at bottom 48px
     */
    const uint32_t *fb = hout.front_pixels();
    assert(fb != nullptr);
    auto px_rgb = [&](int32_t x, int32_t y) -> uint32_t {
        return fb[y * 640 + x] & 0x00ffffffu;
    };
    assert(px_rgb(100, 100) == 0x00dc503cu); /* Normal window */
    assert(px_rgb(580, 30) == 0x0032c85au);  /* Overlay layer above window */
    assert(px_rgb(100, 460) == 0x00282c36u); /* Top taskbar layer */

    /* Ask child to destroy taskbar -> work area restores to 640x480 and window expands! */
    char cmd_d = 'D';
    assert(write(pipe_p2c[1], &cmd_d, 1) == 1);
    flag = 0;
    for (int i = 0; i < 400; i++) {
        comp.step(5);
        struct timeval tv{0, 0};
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(pipe_c2p[0], &rfds);
        if (select(pipe_c2p[0] + 1, &rfds, nullptr, nullptr, &tv) > 0) {
            if (read(pipe_c2p[0], &flag, 1) == 1) {
                break;
            }
        }
    }
    assert(flag == '2');
    pump_comp(comp, 5, 5);
    gfx::Rect wa2 = comp.output_work_area();
    assert(wa2.w == 640 && wa2.h == 480);

    char cmd_q = 'Q';
    assert(write(pipe_p2c[1], &cmd_q, 1) == 1);
    for (int i = 0; i < 40; i++) {
        comp.step(5);
    }

    int status = 0;
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    close(pipe_c2p[0]);
    close(pipe_p2c[1]);
    comp.destroy();
    rmdir(tmp_dir);
}

void test_pin_store_and_taskbar_view() {
    /* PinStore roundtrip */
    char pin_path[] = "/tmp/brisa-pins-test-XXXXXX";
    int fd = mkstemp(pin_path);
    assert(fd >= 0);
    close(fd);

    desktop::PinStore ps;
    assert(ps.pin("terminal"));
    assert(!ps.pin("terminal")); /* duplicate ignored */
    assert(ps.pin("ui-gallery"));
    assert(ps.count() == 2);
    assert(ps.save_file(pin_path));

    desktop::PinStore ps2;
    assert(ps2.load_file(pin_path));
    assert(ps2.count() == 2);
    assert(ps2.is_pinned("terminal") && ps2.is_pinned("ui-gallery"));
    assert(ps2.unpin("terminal"));
    assert(!ps2.is_pinned("terminal") && ps2.count() == 1);
    unlink(pin_path);

    /* TaskbarView centered layout, running matching, pinning, clock, and tray clicks */
    ui::set_theme(ui::ThemeMode::Light);
    ui::WidgetHost host;
    auto *bar = new desktop::TaskbarView();

    ui::Vec<desktop::TaskbarAppSpec> specs;
    desktop::TaskbarAppSpec s1;
    s1.id = "terminal";
    s1.label = "Terminal";
    s1.icon_name = "terminal";
    s1.app_id = "havoc";
    s1.exec_cmd = "/bin/havoc";
    specs.push_back(ui::move(s1));

    desktop::TaskbarAppSpec s2;
    s2.id = "ui-gallery";
    s2.label = "Widget Gallery";
    s2.icon_name = "star";
    s2.app_id = "org.brisa.ui-gallery";
    s2.exec_cmd = "/bin/ui-gallery";
    specs.push_back(ui::move(s2));

    bar->set_known_apps(specs);
    ui::Vec<ui::String> pins;
    pins.push_back(ui::String("terminal"));
    bar->set_pinned_ids(pins);

    /* Add running toplevels: 1 matching pinned 'havoc', 1 unpinned 'org.brisa.ui-gallery'. */
    ui::Vec<desktop::ToplevelInfo> tls;
    desktop::ToplevelInfo t1;
    t1.id = 10;
    t1.title = "havoc";
    t1.app_id = "havoc";
    t1.activated = true;
    tls.push_back(ui::move(t1));

    desktop::ToplevelInfo t2;
    t2.id = 11;
    t2.title = "Gallery";
    t2.app_id = "org.brisa.ui-gallery";
    t2.activated = false;
    t2.minimized = true;
    tls.push_back(ui::move(t2));
    bar->sync_toplevels(tls);

    host.set_root(bar, true);
    host.layout(800, desktop::TaskbarView::BAR_HEIGHT);

    assert(bar->dock_slot_count() == 2);
    assert(bar->dock_slot(0).pinned && bar->dock_slot(0).running && bar->dock_slot(0).active);
    assert(!bar->dock_slot(1).pinned && bar->dock_slot(1).running && bar->dock_slot(1).minimized);

    /* Centered dock sits near horizontal middle of 800px bar. */
    gfx::Rect slot0 = bar->dock_slot(0).rect;
    assert(slot0.x > 300 && slot0.x < 460);

    int start_clicks = 0;
    uint32_t minimized_id = 0;
    uint32_t activated_id = 0;
    int qs_clicks = 0;
    int notif_clicks = 0;
    int show_desk_clicks = 0;
    bar->on_start_clicked = [&]() { start_clicks++; };
    bar->on_minimize_window = [&](uint32_t id) { minimized_id = id; };
    bar->on_activate_window = [&](uint32_t id) { activated_id = id; };
    bar->on_quick_settings_clicked = [&]() { qs_clicks++; };
    bar->on_notifications_clicked = [&]() { notif_clicks++; };
    bar->on_show_desktop_clicked = [&]() { show_desk_clicks++; };

    /* Click active slot 0 -> minimizes id 10. */
    ui::PointerEvent ev;
    ev.kind = ui::PointerEventKind::Down;
    ev.button = ui::MouseButton::Left;
    ev.x = slot0.x + 10;
    ev.y = slot0.y + 10;
    host.dispatch_pointer(ev);
    assert(minimized_id == 10);

    /* Click minimized slot 1 -> activates id 11. */
    gfx::Rect slot1 = bar->dock_slot(1).rect;
    ev.x = slot1.x + 10;
    ev.y = slot1.y + 10;
    host.dispatch_pointer(ev);
    assert(activated_id == 11);

    /* Click far-right show desktop sliver. */
    ev.x = 796;
    ev.y = 24;
    host.dispatch_pointer(ev);
    assert(show_desk_clicks == 1);

    /* Clock formatting */
    bar->update_clock(static_cast<time_t>(1700000000));
    assert(bar->clock_text().size() == 5 && bar->clock_text().c_str()[2] == ':');
    assert(bar->date_text().size() == 10 && bar->date_text().c_str()[4] == '-');

    /* Pin / unpin dynamically */
    bar->set_pinned("ui-gallery", true);
    assert(bar->is_pinned("ui-gallery"));
    bar->set_unread_notifications(3);
    bar->set_battery_percent(82);

    /* Paint cleanly in Light and Dark themes */
    uint32_t *buf =
        static_cast<uint32_t *>(calloc(800u * desktop::TaskbarView::BAR_HEIGHT, sizeof(uint32_t)));
    assert(buf != nullptr);
    gfx::Canvas c(buf, 800, desktop::TaskbarView::BAR_HEIGHT, 800u * 4u);
    host.paint(c, gfx::Rect{0, 0, 800, desktop::TaskbarView::BAR_HEIGHT}, 120u);
    assert(buf[24 * 800 + 20] != 0u);
    ui::set_theme(ui::ThemeMode::Dark);
    host.paint(c, gfx::Rect{0, 0, 800, desktop::TaskbarView::BAR_HEIGHT}, 120u);
    assert(((buf[24 * 800 + 20] >> 16) & 0xffu) < 40u);
    free(buf);
    (void)start_clicks;
    (void)qs_clicks;
    (void)notif_clicks;
}

void test_foreign_toplevel_and_shell_protocol() {
    char tmp_dir[] = "/tmp/brisa-shellproto-test-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    setenv("XDG_RUNTIME_DIR", tmp_dir, 1);
    setenv("WAYLAND_DISPLAY", "wayland-shellproto-test", 1);

    comp::HeadlessOutput hout;
    assert(hout.init(640, 480, 60));

    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-shellproto-test";
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;

    comp::Compositor comp;
    assert(comp.init(hout.output(), cfg));

    int c2p[2];
    int p2c[2];
    assert(pipe(c2p) == 0 && pipe(p2c) == 0);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        close(c2p[0]);
        close(p2c[1]);

        ui::App app;
        desktop::ShellClient shell;
        app.on_registry_global_ext = [&shell](struct wl_registry *reg, uint32_t name,
                                              const char *iface, uint32_t ver) {
            shell.bind_global(reg, name, iface, ver);
        };
        if (!app.connect("wayland-shellproto-test") || !shell.bound() ||
            !shell.has_foreign_list()) {
            _exit(2);
        }

        ui::WindowOptions wopts;
        wopts.title = "ShellTarget";
        wopts.app_id = "org.brisa.target";
        wopts.width = 200;
        wopts.height = 120;
        ui::Window *win = app.create_window(wopts);
        if (!win) _exit(3);
        bool got_close = false;
        win->on_close = [&]() { got_close = true; };
        win->on_paint = [](gfx::Canvas &c, gfx::Rect, uint32_t) {
            c.clear(gfx::Color::rgb(60, 120, 200));
        };

        for (int i = 0; i < 10; i++) app.roundtrip();
        if (shell.toplevels().size() != 1) _exit(4);
        if (shell.foreign_toplevel_count() != 1) _exit(5);
        uint32_t tid = shell.toplevels()[0].id;
        if (strcmp(shell.toplevels()[0].title.c_str(), "ShellTarget") != 0) _exit(6);
        if (strcmp(shell.toplevels()[0].app_id.c_str(), "org.brisa.target") != 0) _exit(7);
        if (!shell.toplevels()[0].activated || shell.toplevels()[0].minimized) _exit(8);

        /* Minimize via shell protocol */
        shell.set_minimized(tid, true);
        for (int i = 0; i < 6; i++) app.roundtrip();
        if (!shell.toplevels()[0].minimized) _exit(9);

        /* Activate/restore via shell protocol */
        shell.activate(tid);
        for (int i = 0; i < 6; i++) app.roundtrip();
        if (shell.toplevels()[0].minimized || !shell.toplevels()[0].activated) _exit(10);

        /* Show Desktop hides & restores multiple windows in original stacking order,
         * leaving already-minimized windows minimized (BUG-060 / #92). */
        auto find_tl = [&](uint32_t id) -> const desktop::ToplevelInfo * {
            for (size_t i = 0; i < shell.toplevels().size(); i++) {
                if (shell.toplevels()[i].id == id) {
                    return &shell.toplevels()[i];
                }
            }
            return nullptr;
        };
        auto find_tl_by_title = [&](const char *title) -> uint32_t {
            for (size_t i = 0; i < shell.toplevels().size(); i++) {
                if (strcmp(shell.toplevels()[i].title.c_str(), title) == 0) {
                    return shell.toplevels()[i].id;
                }
            }
            return 0;
        };

        ui::WindowOptions wopts_b = wopts;
        wopts_b.title = "ShellTargetB";
        ui::Window *win_b = app.create_window(wopts_b);
        ui::WindowOptions wopts_c = wopts;
        wopts_c.title = "ShellTargetC";
        ui::Window *win_c = app.create_window(wopts_c);
        ui::WindowOptions wopts_m = wopts;
        wopts_m.title = "ShellTargetM";
        ui::Window *win_m = app.create_window(wopts_m);
        if (!win_b || !win_c || !win_m) _exit(15);
        auto paint_fill = [](gfx::Canvas &c, gfx::Rect, uint32_t) {
            c.clear(gfx::Color::rgb(80, 140, 180));
        };
        win_b->on_paint = paint_fill;
        win_c->on_paint = paint_fill;
        win_m->on_paint = paint_fill;

        for (int i = 0; i < 12; i++) app.roundtrip();
        if (shell.toplevels().size() != 4) _exit(16);
        uint32_t tid_b = find_tl_by_title("ShellTargetB");
        uint32_t tid_c = find_tl_by_title("ShellTargetC");
        uint32_t tid_m = find_tl_by_title("ShellTargetM");
        if (!tid_b || !tid_c || !tid_m) _exit(17);

        /* Pre-minimize M and stack visible windows bottom-to-top as A < B < C. */
        shell.set_minimized(tid_m, true);
        shell.activate(tid);
        shell.activate(tid_b);
        shell.activate(tid_c);
        for (int i = 0; i < 8; i++) app.roundtrip();

        uint32_t ids[4] = {tid, tid_b, tid_c, tid_m};
        if (write(c2p[1], ids, sizeof(ids)) != static_cast<ssize_t>(sizeof(ids))) _exit(18);
        char ack = 0;
        if (read(p2c[0], &ack, 1) != 1 || ack != '1') _exit(19);

        shell.set_show_desktop(true);
        for (int i = 0; i < 8; i++) app.roundtrip();
        const desktop::ToplevelInfo *ta = find_tl(tid);
        const desktop::ToplevelInfo *tb = find_tl(tid_b);
        const desktop::ToplevelInfo *tc = find_tl(tid_c);
        const desktop::ToplevelInfo *tm = find_tl(tid_m);
        if (!shell.show_desktop_active() || !ta || !tb || !tc || !tm || !ta->minimized ||
            !tb->minimized || !tc->minimized || !tm->minimized) {
            _exit(11);
        }

        shell.set_show_desktop(false);
        for (int i = 0; i < 8; i++) app.roundtrip();
        ta = find_tl(tid);
        tb = find_tl(tid_b);
        tc = find_tl(tid_c);
        tm = find_tl(tid_m);
        if (shell.show_desktop_active() || !ta || !tb || !tc || !tm || ta->minimized ||
            tb->minimized || tc->minimized || !tm->minimized || !tc->activated || ta->activated ||
            tb->activated) {
            _exit(12);
        }

        char phase2 = '2';
        if (write(c2p[1], &phase2, 1) != 1) _exit(20);
        if (read(p2c[0], &ack, 1) != 1 || ack != '2') _exit(21);

        app.destroy_window(win_b);
        app.destroy_window(win_c);
        app.destroy_window(win_m);
        for (int i = 0; i < 8; i++) app.roundtrip();
        if (shell.toplevels().size() != 1) _exit(22);

        /* Close request delivers xdg_toplevel.close; destroying window emits toplevel_closed */
        shell.close(tid);
        for (int i = 0; i < 6; i++) app.roundtrip();
        if (!got_close) _exit(13);

        app.destroy_window(win);
        for (int i = 0; i < 6; i++) app.roundtrip();
        if (shell.toplevels().size() != 0 || shell.foreign_toplevel_count() != 0) _exit(14);

        close(c2p[1]);
        close(p2c[0]);
        shell.reset();
        app.disconnect();
        _exit(0);
    }

    close(c2p[1]);
    close(p2c[0]);

    auto pump_until_readable = [&](int fd) -> bool {
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        for (int i = 0; i < 600; i++) {
            comp.step(5);
            if (poll(&pfd, 1, 0) > 0) {
                return true;
            }
        }
        return false;
    };
    auto z_index_of = [&](uint32_t id) -> int {
        for (size_t z = 0; z < 16; z++) {
            uint32_t sid = comp.mapped_surface_id_at(z);
            if (sid == 0) break;
            if (sid == id) return static_cast<int>(z);
        }
        return -1;
    };

    uint32_t ids[4] = {0, 0, 0, 0};
    assert(pump_until_readable(c2p[0]));
    assert(read(c2p[0], ids, sizeof(ids)) == static_cast<ssize_t>(sizeof(ids)));
    int za = z_index_of(ids[0]);
    int zb = z_index_of(ids[1]);
    int zc = z_index_of(ids[2]);
    assert(za >= 0 && za < zb && zb < zc);
    assert(!comp.surface_is_minimized(ids[0]) && !comp.surface_is_minimized(ids[1]) &&
           !comp.surface_is_minimized(ids[2]) && comp.surface_is_minimized(ids[3]));
    assert(comp.keyboard_focus_surface_id() == ids[2]);
    char ack1 = '1';
    assert(write(p2c[1], &ack1, 1) == 1);

    char phase2 = 0;
    assert(pump_until_readable(c2p[0]));
    assert(read(c2p[0], &phase2, 1) == 1 && phase2 == '2');
    za = z_index_of(ids[0]);
    zb = z_index_of(ids[1]);
    zc = z_index_of(ids[2]);
    assert(za >= 0 && za < zb && zb < zc);
    assert(!comp.surface_is_minimized(ids[0]) && !comp.surface_is_minimized(ids[1]) &&
           !comp.surface_is_minimized(ids[2]) && comp.surface_is_minimized(ids[3]));
    assert(comp.keyboard_focus_surface_id() == ids[2]);
    char ack2 = '2';
    assert(write(p2c[1], &ack2, 1) == 1);

    close(c2p[0]);
    close(p2c[1]);

    int status = 0;
    for (int i = 0; i < 600; i++) {
        comp.step(5);
        if (waitpid(pid, &status, WNOHANG) == pid) {
            break;
        }
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "snap child failed: wifexited=%d code=%d\n", WIFEXITED(status) ? 1 : 0,
                WIFEXITED(status) ? WEXITSTATUS(status) : -1);
        if (!WIFEXITED(status)) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
        }
        assert(false);
    }

    comp.destroy();
    rmdir(tmp_dir);
}

void test_start_menu_and_power_actions() {
    ui::set_theme(ui::ThemeMode::Light);
    ui::i18n().set_locale("en");

    ui::Vec<desktop::StartAppEntry> apps;
    {
        desktop::StartAppEntry a;
        a.id = "terminal";
        a.label = "Terminal";
        a.icon_name = "terminal";
        a.exec_cmd = "/bin/havoc /bin/sh";
        a.category = "System";
        a.pinned = true;
        apps.push_back(ui::move(a));
    }
    {
        desktop::StartAppEntry a;
        a.id = "ui-gallery";
        a.label = "Widget Gallery";
        a.icon_name = "star";
        a.exec_cmd = "/bin/ui-gallery";
        a.category = "Utilities";
        a.pinned = true;
        apps.push_back(ui::move(a));
    }
    {
        desktop::StartAppEntry a;
        a.id = "calculator";
        a.label = "Calculator";
        a.icon_name = "apps";
        a.exec_cmd = "/bin/calc";
        a.category = "Accessories";
        a.pinned = false;
        apps.push_back(ui::move(a));
    }

    ui::WidgetHost host;
    auto *menu = new desktop::StartMenuView();
    menu->set_apps(apps);
    menu->set_username("alice");
    host.set_root(menu, true);
    host.layout(desktop::StartMenuView::PANEL_W, desktop::StartMenuView::PANEL_H);
    menu->reset_state();

    /* Default view shows only pinned apps (2). */
    assert(!menu->showing_all());
    assert(menu->visible_entry_count() == 2);

    /* Switching to All Apps shows all 3 apps sorted alphabetically: Calculator, Terminal, Widget Gallery. */
    menu->set_showing_all(true);
    assert(menu->visible_entry_count() == 3);
    assert(strcmp(menu->visible_entry(0)->id.c_str(), "calculator") == 0);
    assert(strcmp(menu->visible_entry(1)->id.c_str(), "terminal") == 0);
    assert(strcmp(menu->visible_entry(2)->id.c_str(), "ui-gallery") == 0);

    /* Case-insensitive live search filters by label/category and ranks prefix match first. */
    menu->set_search_query("term");
    assert(menu->visible_entry_count() == 1);
    assert(strcmp(menu->visible_entry(0)->id.c_str(), "terminal") == 0);

    menu->set_search_query("acc");
    assert(menu->visible_entry_count() == 1);
    assert(strcmp(menu->visible_entry(0)->id.c_str(), "calculator") == 0);

    menu->set_search_query("zzz-nonexistent");
    assert(menu->visible_entry_count() == 0);

    /* Escape clears search query first, then closes Start menu on second Escape. */
    bool closed = false;
    menu->on_request_close = [&]() { closed = true; };
    ui::KeyEvent esc{};
    esc.kind = ui::KeyEventKind::Down;
    esc.keycode = KEY_ESC;
    host.dispatch_key(esc);
    assert(menu->search_query().empty());
    assert(!closed);
    host.dispatch_key(esc);
    assert(closed);

    /* Enter launches selected match. */
    ui::String launched;
    closed = false;
    menu->on_launch_app = [&](const ui::String &cmd) { launched = cmd; };
    menu->set_search_query("gall");
    assert(menu->visible_entry_count() == 1);
    assert(menu->launch_selected());
    assert(strcmp(launched.c_str(), "/bin/ui-gallery") == 0);
    assert(closed);

    /* Power popover opens, paints cleanly in Light & Dark, and dispatches Sleep/Restart/ShutDown. */
    menu->reset_state();
    menu->set_power_menu_open(true);
    desktop::PowerAction got_power = desktop::PowerAction::Lock;
    bool got_power_ev = false;
    menu->on_power_action = [&](desktop::PowerAction act) {
        got_power = act;
        got_power_ev = true;
    };

    const int32_t pw = desktop::StartMenuView::PANEL_W;
    const int32_t ph = desktop::StartMenuView::PANEL_H;
    auto *pixels = static_cast<uint32_t *>(calloc(static_cast<size_t>(pw * ph), sizeof(uint32_t)));
    assert(pixels != nullptr);
    gfx::Canvas canvas(pixels, pw, ph);
    host.invalidate_all();
    host.paint(canvas, gfx::Rect{0, 0, canvas.width(), canvas.height()}, 120u);
    /* Verify panel background pixel is painted (Light Start panel = 245, 248, 253). */
    uint32_t corner_px = canvas.get_pixel(12, 12);
    assert(((corner_px >> 16) & 0xffu) == 245u && ((corner_px >> 8) & 0xffu) == 248u &&
           (corner_px & 0xffu) == 253u);
    free(pixels);

    /* Click Shut down (4th row of power popover). */
    int32_t pop_x = desktop::StartMenuView::PANEL_W - 22 - 80;
    int32_t pop_y = desktop::StartMenuView::PANEL_H - 54 - 6 - 6 - 17;
    ui::PointerEvent click{};
    click.kind = ui::PointerEventKind::Down;
    click.button = ui::MouseButton::Left;
    click.x = pop_x;
    click.y = pop_y;
    host.dispatch_pointer(click);
    assert(got_power_ev);
    assert(got_power == desktop::PowerAction::ShutDown);
    assert(!menu->power_menu_open());

    /* Verify execute_power_action(Sleep) writes "mem\n" to a mock /sys/power/state file. */
    char sleep_path[] = "/tmp/brisa-sleep-XXXXXX";
    int fd = mkstemp(sleep_path);
    assert(fd >= 0);
    close(fd);
    assert(desktop::execute_power_action(desktop::PowerAction::Sleep, sleep_path, -1));
    FILE *sf = fopen(sleep_path, "r");
    assert(sf != nullptr);
    char buf[16] = {};
    size_t n = fread(buf, 1, sizeof(buf) - 1, sf);
    fclose(sf);
    unlink(sleep_path);
    assert(n == 4 && strcmp(buf, "mem\n") == 0);
    assert(!desktop::execute_power_action(desktop::PowerAction::Sleep, "/nonexistent/sleep/state",
                                          -1));
    assert(!desktop::execute_power_action(desktop::PowerAction::Restart, nullptr, -1));
    assert(!desktop::execute_power_action(desktop::PowerAction::ShutDown, nullptr, -1));
}

void test_app_registry() {
    desktop::AppRegistry reg;
    size_t loaded = reg.load_directory("share/apps");
    assert(loaded >= 5);

    const desktop::AppDescriptor *term = reg.find_by_id("terminal");
    assert(term != nullptr);
    assert(strcmp(term->localized_name("en"), "Terminal") == 0);
    assert(strcmp(term->icon_name.c_str(), "app-terminal") == 0);
    assert(term->pinned && term->desktop_icon);
    assert(reg.find_by_app_id("havoc") == term);
    assert(reg.find_for_file("/tmp/demo.sh") == term);
    assert(reg.find_for_mime("application/x-shellscript") == term);

    const desktop::AppDescriptor *exp = reg.find_by_id("explorer");
    assert(exp != nullptr);
    assert(strcmp(exp->localized_name("en"), "File Explorer") == 0);
    assert(strcmp(exp->localized_name("es"), "Explorador de archivos") == 0);
    assert(reg.find_for_file("/tmp") == exp);
    assert(strcmp(exp->format_exec().c_str(), "/bin/explorer") == 0);
    assert(strcmp(exp->format_exec("/home/a b").c_str(), "/bin/explorer '/home/a b'") == 0);

    /* User override directory replaces matching ID and adds custom app with extensions. */
    char tmp_dir[] = "/tmp/brisa-apps-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    char custom_path[256];
    snprintf(custom_path, sizeof(custom_path), "%s/notes.app", tmp_dir);
    FILE *f = fopen(custom_path, "w");
    assert(f != nullptr);
    fprintf(f, "[app]\nid = notes\nname = Notes\nname_es = Notas\nicon = file\n"
               "exec = /bin/notes %%f\ncategory = Accessories\nextensions = .txt, md\n"
               "mime_types = text/plain\npinned = false\n");
    fclose(f);

    char override_path[256];
    snprintf(override_path, sizeof(override_path), "%s/terminal.app", tmp_dir);
    f = fopen(override_path, "w");
    assert(f != nullptr);
    fprintf(f, "id = terminal\nname = Custom Terminal\nexec = /bin/havoc\n");
    fclose(f);

    assert(reg.load_directory(tmp_dir) == 2);
    assert(strcmp(reg.find_by_id("terminal")->name.c_str(), "Custom Terminal") == 0);
    const desktop::AppDescriptor *notes = reg.find_for_file("readme.MD");
    assert(notes != nullptr && strcmp(notes->id.c_str(), "notes") == 0);
    assert(reg.find_for_mime("text/plain") == notes);

    ui::Vec<const desktop::AppDescriptor *> hits;
    reg.search("notas", "es", hits);
    assert(hits.size() == 1 && hits[0] == notes);

    unlink(custom_path);
    unlink(override_path);
    rmdir(tmp_dir);
}

void test_alt_tab_and_win_shortcuts() {
    /* 1. Test AltTabView MRU sorting, forward/backward stepping, and rendering. */
    ui::set_theme(ui::ThemeMode::Light);
    ui::i18n().set_locale("en");
    desktop::AppRegistry reg;
    reg.load_directory("share/apps");

    ui::Vec<desktop::ToplevelInfo> tls;
    {
        desktop::ToplevelInfo a;
        a.id = 10;
        a.title = "First Window";
        a.app_id = "havoc";
        a.mru_seq = 1;
        tls.push_back(ui::move(a));
    }
    {
        desktop::ToplevelInfo b;
        b.id = 20;
        b.title = "Second Window";
        b.app_id = "org.brisa.ui-gallery";
        b.activated = true;
        b.mru_seq = 5;
        tls.push_back(ui::move(b));
    }
    {
        desktop::ToplevelInfo c;
        c.id = 30;
        c.title = "Third Window";
        c.app_id = "gfxdemo";
        c.minimized = true;
        c.mru_seq = 3;
        tls.push_back(ui::move(c));
    }

    ui::WidgetHost host;
    auto *sw = new desktop::AltTabView();
    host.set_root(sw, true);
    sw->begin_session(tls, &reg, false);
    assert(sw->entry_count() == 3);
    /* MRU descending order: id=20 (seq 5), id=30 (seq 3), id=10 (seq 1). */
    assert(sw->entry_at(0)->toplevel_id == 20);
    assert(sw->entry_at(1)->toplevel_id == 30);
    assert(sw->entry_at(2)->toplevel_id == 10);
    /* Initial selection on forward Alt+Tab is index 1 (previous MRU window). */
    assert(sw->selected_toplevel_id() == 30);
    sw->step(1);
    assert(sw->selected_toplevel_id() == 10);
    sw->step(1);
    assert(sw->selected_toplevel_id() == 20);
    sw->step(-1);
    assert(sw->selected_toplevel_id() == 10);

    ui::Size pref = sw->preferred_panel_size();
    host.layout(pref.w, pref.h);
    auto *px = static_cast<uint32_t *>(calloc(static_cast<size_t>(pref.w * pref.h), sizeof(uint32_t)));
    assert(px != nullptr);
    gfx::Canvas canvas(px, pref.w, pref.h);
    host.invalidate_all();
    host.paint(canvas, gfx::Rect{0, 0, pref.w, pref.h}, 120u);
    uint32_t bg_px = canvas.get_pixel(10, 10);
    assert(((bg_px >> 16) & 0xffu) == 244u && ((bg_px >> 8) & 0xffu) == 247u &&
           (bg_px & 0xffu) == 252u);
    free(px);

    /* 2. Test compositor global Win shortcuts and Alt+Tab protocol events with a shell client. */
    char tmp_dir[] = "/tmp/brisa-keys-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    setenv("XDG_RUNTIME_DIR", tmp_dir, 1);

    comp::HeadlessOutput hout;
    assert(hout.init(800, 600, 60));
    comp::Compositor comp;
    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-keys-test";
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;
    cfg.verbose = false;
    assert(comp.init(hout.output(), cfg));
    const char *sock = comp.socket_name();

    int ready_pipe[2];
    int done_pipe[2];
    assert(pipe(ready_pipe) == 0 && pipe(done_pipe) == 0);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        close(ready_pipe[0]);
        close(done_pipe[1]);

        ui::App app;
        desktop::ShellClient shell;
        ui::Vec<uint32_t> hotkeys;
        app.on_registry_global_ext = [&](struct wl_registry *r, uint32_t n, const char *iface,
                                         uint32_t v) { shell.bind_global(r, n, iface, v); };
        shell.on_hotkey = [&](uint32_t action, uint32_t) { hotkeys.push_back(action); };
        if (!app.connect(sock) || !shell.bound()) _exit(1);

        ui::WindowOptions wopts;
        wopts.width = 200;
        wopts.height = 140;
        wopts.title = "WinA";
        wopts.app_id = "app.a";
        ui::Window *w1 = app.create_window(wopts);
        wopts.title = "WinB";
        wopts.app_id = "app.b";
        ui::Window *w2 = app.create_window(wopts);
        if (!w1 || !w2) _exit(2);
        w1->on_paint = [](gfx::Canvas &c, gfx::Rect, uint32_t) { c.clear(gfx::Color::rgb(20, 40, 80)); };
        w2->on_paint = [](gfx::Canvas &c, gfx::Rect, uint32_t) { c.clear(gfx::Color::rgb(80, 40, 20)); };
        for (int i = 0; i < 8; i++) {
            app.roundtrip();
            w1->present_if_needed();
            w2->present_if_needed();
        }
        if (shell.toplevels().size() != 2) _exit(3);

        /* Signal parent compositor that shell + 2 windows are ready for key injection. */
        char ok = 'R';
        if (write(ready_pipe[1], &ok, 1) != 1) _exit(4);
        close(ready_pipe[1]);

        /* Keep pumping events until parent signals done. */
        struct pollfd pfd;
        pfd.fd = done_pipe[0];
        pfd.events = POLLIN;
        for (int i = 0; i < 400; i++) {
            app.step(5);
            if (poll(&pfd, 1, 0) > 0) {
                break;
            }
        }
        app.roundtrip();
        close(done_pipe[0]);

        /* Expect exact sequence:
         * 0: START (standalone Win tap)
         * 1: EXPLORER (Win+E, must NOT fire START on Win release)
         * 2: SHOW_DESKTOP (Win+D)
         * 3: LOCK (Win+L)
         * 4: ALT_TAB_NEXT (Alt+Tab)
         * 5: ALT_TAB_PREV (Alt+Shift+Tab)
         * 6: ALT_TAB_COMMIT (Alt release)
         * 7: ALT_TAB_NEXT (Alt+Tab)
         * 8: ALT_TAB_CANCEL (Esc)
         */
        const uint32_t expected[] = {
            ZBRISA_SHELL_V1_HOTKEY_ACTION_START,
            ZBRISA_SHELL_V1_HOTKEY_ACTION_EXPLORER,
            ZBRISA_SHELL_V1_HOTKEY_ACTION_SHOW_DESKTOP,
            ZBRISA_SHELL_V1_HOTKEY_ACTION_LOCK,
            ZBRISA_SHELL_V1_HOTKEY_ACTION_ALT_TAB_NEXT,
            ZBRISA_SHELL_V1_HOTKEY_ACTION_ALT_TAB_PREV,
            ZBRISA_SHELL_V1_HOTKEY_ACTION_ALT_TAB_COMMIT,
            ZBRISA_SHELL_V1_HOTKEY_ACTION_ALT_TAB_NEXT,
            ZBRISA_SHELL_V1_HOTKEY_ACTION_ALT_TAB_CANCEL,
        };
        if (hotkeys.size() != sizeof(expected) / sizeof(expected[0])) {
            _exit(10 + static_cast<int>(hotkeys.size()));
        }
        for (size_t i = 0; i < hotkeys.size(); i++) {
            if (hotkeys[i] != expected[i]) {
                _exit(40 + static_cast<int>(i));
            }
        }
        app.destroy_window(w2);
        app.destroy_window(w1);
        shell.reset();
        app.disconnect();
        _exit(0);
    }

    close(ready_pipe[1]);
    close(done_pipe[0]);

    /* Pump compositor until child signals ready. */
    struct pollfd rpfd;
    rpfd.fd = ready_pipe[0];
    rpfd.events = POLLIN;
    bool ready = false;
    for (int i = 0; i < 400; i++) {
        comp.step(5);
        if (poll(&rpfd, 1, 0) > 0) {
            char ch = 0;
            if (read(ready_pipe[0], &ch, 1) == 1) {
                ready = true;
            }
            break;
        }
    }
    close(ready_pipe[0]);
    assert(ready);

    auto send_key = [&](uint16_t code, int32_t val) {
        gfx_input_event ev{};
        ev.type = GFX_INPUT_KEY;
        ev.code = code;
        ev.value = val;
        comp.feed_input_event(ev);
        comp.step(2);
    };

    /* 0. Standalone Win tap */
    send_key(KEY_LEFTMETA, 1);
    send_key(KEY_LEFTMETA, 0);
    /* 1. Win+E (must not trigger START on release) */
    send_key(KEY_LEFTMETA, 1);
    send_key(KEY_E, 1);
    send_key(KEY_E, 0);
    send_key(KEY_LEFTMETA, 0);
    /* 2. Win+D (Show Desktop) */
    send_key(KEY_LEFTMETA, 1);
    send_key(KEY_D, 1);
    send_key(KEY_D, 0);
    send_key(KEY_LEFTMETA, 0);
    /* 3. Win+L (Lock) */
    send_key(KEY_LEFTMETA, 1);
    send_key(KEY_L, 1);
    send_key(KEY_L, 0);
    send_key(KEY_LEFTMETA, 0);
    /* 4-6. Alt+Tab, Alt+Shift+Tab, release Alt -> COMMIT */
    send_key(KEY_LEFTALT, 1);
    send_key(KEY_TAB, 1);
    send_key(KEY_TAB, 0);
    send_key(KEY_LEFTSHIFT, 1);
    send_key(KEY_TAB, 1);
    send_key(KEY_TAB, 0);
    send_key(KEY_LEFTSHIFT, 0);
    send_key(KEY_LEFTALT, 0);
    /* 7-8. Alt+Tab, Esc -> CANCEL, release Alt (must not emit COMMIT) */
    send_key(KEY_LEFTALT, 1);
    send_key(KEY_TAB, 1);
    send_key(KEY_TAB, 0);
    send_key(KEY_ESC, 1);
    send_key(KEY_ESC, 0);
    send_key(KEY_LEFTALT, 0);

    for (int i = 0; i < 20; i++) comp.step(5);
    char done = 'D';
    assert(write(done_pipe[1], &done, 1) == 1);
    close(done_pipe[1]);

    int status = 0;
    for (int i = 0; i < 400; i++) {
        comp.step(5);
        if (waitpid(pid, &status, WNOHANG) == pid) {
            break;
        }
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "snap child failed: wifexited=%d code=%d\n", WIFEXITED(status) ? 1 : 0,
                WIFEXITED(status) ? WEXITSTATUS(status) : -1);
        if (!WIFEXITED(status)) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
        }
        assert(false);
    }

    comp.destroy();
    rmdir(tmp_dir);
}

void test_window_snapping_and_snap_layouts() {
    /* 1. Pure snap geometry & drag edge/corner zone detection. */
    gfx::Rect wa{0, 0, 800, 552};
    assert(comp::detect_drag_snap_zone(4, 250, wa) == comp::SnapZone::LeftHalf);
    assert(comp::detect_drag_snap_zone(4, 20, wa) == comp::SnapZone::TopLeft);
    assert(comp::detect_drag_snap_zone(4, 540, wa) == comp::SnapZone::BottomLeft);
    assert(comp::detect_drag_snap_zone(796, 250, wa) == comp::SnapZone::RightHalf);
    assert(comp::detect_drag_snap_zone(796, 20, wa) == comp::SnapZone::TopRight);
    assert(comp::detect_drag_snap_zone(796, 540, wa) == comp::SnapZone::BottomRight);
    assert(comp::detect_drag_snap_zone(400, 4, wa) == comp::SnapZone::Maximize);
    assert(comp::detect_drag_snap_zone(400, 250, wa) == comp::SnapZone::None);

    gfx::Rect lh = comp::compute_snap_frame_rect(comp::SnapZone::LeftHalf, wa);
    assert(lh.x == 0 && lh.y == 0 && lh.w == 400 && lh.h == 552);
    gfx::Rect br = comp::compute_snap_frame_rect(comp::SnapZone::BottomRight, wa);
    assert(br.x == 400 && br.y == 276 && br.w == 400 && br.h == 276);
    gfx::Rect l67 = comp::compute_snap_frame_rect(comp::SnapZone::LeftTwoThirds, wa);
    gfx::Rect r33 = comp::compute_snap_frame_rect(comp::SnapZone::RightOneThird, wa);
    assert(l67.w + r33.w == wa.w && r33.x == l67.w);

    /* 2. SnapLayoutsView tiles, hit-testing, click dispatch, and painting. */
    ui::set_theme(ui::ThemeMode::Light);
    ui::WidgetHost host;
    auto *sv = new desktop::SnapLayoutsView();
    sv->set_target_toplevel(77);
    host.set_root(sv, true);
    host.layout(desktop::SnapLayoutsView::PANEL_W, desktop::SnapLayoutsView::PANEL_H);
    assert(sv->tile_count() == 11); /* 2 + 2 + 3 + 4 */

    uint32_t picked_id = 0;
    uint32_t picked_zone = 0;
    bool closed = false;
    sv->on_select_zone = [&](uint32_t id, uint32_t z) {
        picked_id = id;
        picked_zone = z;
    };
    sv->on_request_close = [&]() { closed = true; };

    gfx::Rect first_tile = sv->tile_at(0).rect;
    ui::PointerEvent click{};
    click.kind = ui::PointerEventKind::Down;
    click.button = ui::MouseButton::Left;
    click.x = first_tile.x + first_tile.w / 2;
    click.y = first_tile.y + first_tile.h / 2;
    host.dispatch_pointer(click);
    assert(picked_id == 77);
    assert(picked_zone == ZBRISA_SHELL_V1_SNAP_ZONE_LEFT_HALF);
    assert(closed);

    const int32_t sw = desktop::SnapLayoutsView::PANEL_W;
    const int32_t sh = desktop::SnapLayoutsView::PANEL_H;
    auto *px = static_cast<uint32_t *>(calloc(static_cast<size_t>(sw * sh), sizeof(uint32_t)));
    assert(px != nullptr);
    gfx::Canvas canvas(px, sw, sh);
    host.invalidate_all();
    host.paint(canvas, gfx::Rect{0, 0, sw, sh}, 120u);
    uint32_t bg = canvas.get_pixel(6, 6);
    assert(((bg >> 16) & 0xffu) == 248u && ((bg >> 8) & 0xffu) == 250u && (bg & 0xffu) == 254u);
    free(px);

    /* 3. End-to-end compositor snapping + shell_snap_toplevel + Maximize hover timer. */
    char tmp_dir[] = "/tmp/brisa-snap-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    setenv("XDG_RUNTIME_DIR", tmp_dir, 1);

    comp::HeadlessOutput hout;
    assert(hout.init(800, 600, 60));
    comp::Compositor comp;
    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-snap-test";
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;
    assert(comp.init(hout.output(), cfg));

    int ready_pipe[2];
    int done_pipe[2];
    assert(pipe(ready_pipe) == 0 && pipe(done_pipe) == 0);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        close(ready_pipe[0]);
        close(done_pipe[1]);

        ui::App app;
        desktop::ShellClient shell;
        uint32_t hover_tid = 0;
        gfx::Rect hover_rect{};
        app.on_registry_global_ext = [&](struct wl_registry *r, uint32_t n, const char *iface,
                                         uint32_t v) { shell.bind_global(r, n, iface, v); };
        shell.on_snap_hover = [&](uint32_t tid, gfx::Rect br, bool active) {
            if (active) {
                hover_tid = tid;
                hover_rect = br;
            }
        };
        if (!app.connect("wayland-snap-test") || !shell.bound()) _exit(1);

        ui::WindowOptions wopts;
        wopts.width = 300;
        wopts.height = 200;
        wopts.title = "SnapWin";
        wopts.app_id = "app.snap";
        ui::Window *win = app.create_window(wopts);
        if (!win) _exit(2);
        win->on_paint = [](gfx::Canvas &c, gfx::Rect, uint32_t) { c.clear(gfx::Color::rgb(40, 80, 120)); };
        for (int i = 0; i < 8; i++) {
            app.roundtrip();
            win->present_if_needed();
        }
        if (shell.toplevels().size() != 1) _exit(3);
        uint32_t tid = shell.toplevels()[0].id;

        /* Request LeftHalf snap over zbrisa_shell_v1 and verify window resizes to 400 x (600-32). */
        shell.snap(tid, ZBRISA_SHELL_V1_SNAP_ZONE_LEFT_HALF);
        for (int i = 0; i < 10; i++) {
            app.roundtrip();
            win->present_if_needed();
        }
        if (win->width() != 400 || win->height() != 600 - comp::SSD_TITLEBAR_HEIGHT) _exit(4);

        /* Request unsnap (None) and verify saved 300x200 size restores. */
        shell.snap(tid, ZBRISA_SHELL_V1_SNAP_ZONE_NONE);
        for (int i = 0; i < 10; i++) {
            app.roundtrip();
            win->present_if_needed();
        }
        if (win->width() != 300 || win->height() != 200) _exit(5);

        /* Signal parent to hover over Maximize button for 400ms and wait for snap_hover event. */
        char ok = 'R';
        if (write(ready_pipe[1], &ok, 1) != 1) _exit(6);
        close(ready_pipe[1]);

        struct pollfd pfd;
        pfd.fd = done_pipe[0];
        pfd.events = POLLIN;
        for (int i = 0; i < 200; i++) {
            app.step(10);
            if (hover_tid == tid) break;
            if (poll(&pfd, 1, 0) > 0) break;
        }
        app.roundtrip();
        close(done_pipe[0]);
        if (hover_tid != tid || hover_rect.w != comp::SSD_BUTTON_WIDTH) {
            fprintf(stderr, "snap_hover mismatch: hover_tid=%u tid=%u w=%d\n", hover_tid, tid,
                    hover_rect.w);
            _exit(7);
        }

        app.destroy_window(win);
        shell.reset();
        app.disconnect();
        _exit(0);
    }

    close(ready_pipe[1]);
    close(done_pipe[0]);

    struct pollfd rpfd;
    rpfd.fd = ready_pipe[0];
    rpfd.events = POLLIN;
    bool ready = false;
    for (int i = 0; i < 400; i++) {
        comp.step(5);
        if (poll(&rpfd, 1, 0) > 0) {
            char ch = 0;
            if (read(ready_pipe[0], &ch, 1) == 1) ready = true;
            break;
        }
    }
    close(ready_pipe[0]);
    assert(ready);

    /* Find the single mapped window and move pointer onto its SSD Maximize button. */
    uint32_t wid = 0;
    for (uint32_t id = 1; id < 16; id++) {
        gfx::Rect g = comp.surface_geometry_by_id(id);
        if (!g.empty()) {
            wid = id;
            break;
        }
    }
    assert(wid > 0);
    gfx::Rect g = comp.surface_geometry_by_id(wid);
    int32_t max_bx = g.x + g.w - (comp::SSD_BUTTON_WIDTH * 3) / 2;
    int32_t max_by = g.y - comp::SSD_TITLEBAR_HEIGHT / 2;
    gfx_input_event mev{};
    mev.type = GFX_INPUT_POINTER_ABS;
    mev.x = max_bx;
    mev.y = max_by;
    comp.feed_input_event(mev);

    /* Pump compositor until child receives snap_hover and exits (or 800ms timeout). */
    int status = 0;
    bool child_exited = false;
    struct timespec ts0{};
    clock_gettime(CLOCK_MONOTONIC, &ts0);
    for (;;) {
        comp.step(20);
        if (waitpid(pid, &status, WNOHANG) == pid) {
            child_exited = true;
            break;
        }
        struct timespec ts1{};
        clock_gettime(CLOCK_MONOTONIC, &ts1);
        int64_t elapsed_ms = (ts1.tv_sec - ts0.tv_sec) * 1000 + (ts1.tv_nsec - ts0.tv_nsec) / 1000000;
        if (elapsed_ms >= 800) {
            break;
        }
    }
    char done = 'D';
    if (!child_exited) {
        ssize_t wr = write(done_pipe[1], &done, 1);
        (void)wr;
    }
    close(done_pipe[1]);

    if (!child_exited) {
        for (int i = 0; i < 300; i++) {
            comp.step(5);
            if (waitpid(pid, &status, WNOHANG) == pid) {
                child_exited = true;
                break;
            }
        }
    }
    if (!child_exited || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "snap child failed: exited=%d wifexited=%d code=%d\n",
                child_exited ? 1 : 0, WIFEXITED(status) ? 1 : 0,
                WIFEXITED(status) ? WEXITSTATUS(status) : -1);
        if (!child_exited) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
        }
        assert(false);
    }

    comp.destroy();
    rmdir(tmp_dir);
}

void test_notifications_and_center() {
    ui::set_theme(ui::ThemeMode::Light);
    ui::i18n().set_locale("en");

    /* 1. NotificationStore: push, unread count, expiration, DND, critical override, clear. */
    desktop::NotificationStore store;
    uint32_t id1 = store.push("Updater", "info", "System Ready", "All services online",
                              desktop::NotifyUrgency::Normal, 3000, 1000);
    assert(id1 == 1);
    assert(store.count() == 1);
    assert(store.unread_count() == 1);
    assert(store.active_toast_count() == 1);
    assert(store.next_expire_ms() == 4000);

    /* Enable DND: normal notification adds to history without popping a toast, critical pops. */
    store.set_dnd(true);
    uint32_t id2 = store.push("Mail", "bell", "New message", "Hello",
                              desktop::NotifyUrgency::Normal, 3000, 1500);
    assert(id2 == 2);
    assert(store.active_toast_count() == 1); /* id2 suppressed by DND */
    uint32_t id3 = store.push("Battery", "warning", "Battery Low", "5% remaining",
                              desktop::NotifyUrgency::Critical, 0, 2000);
    assert(id3 == 3);
    assert(store.active_toast_count() == 2); /* critical bypasses DND and persists */

    /* Expire due toasts at t=4500: id1 hides, critical id3 stays visible. */
    assert(store.expire_due(4500));
    assert(store.active_toast_count() == 1);
    assert(store.next_expire_ms() == 0);

    /* 2. NotifyServer Unix socket IPC: NOTIFY, COUNT, CLOSE, CLEAR. */
    char tmp_dir[] = "/tmp/brisa-notify-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    char sock_path[96];
    snprintf(sock_path, sizeof(sock_path), "%s/notify.sock", tmp_dir);

    desktop::NotifyServer srv;
    assert(srv.listen(sock_path));
    ui::String r = desktop::NotifyServer::execute_line(
        "NOTIFY normal 2000 App\tbell\tHello\tWorld\n", store, 5000);
    assert(strncmp(r.c_str(), "OK ", 3) == 0);
    ui::String c = desktop::NotifyServer::execute_line("COUNT\n", store, 5000);
    assert(strcmp(c.c_str(), "OK 4 4\n") == 0);

    /* Real AF_UNIX client connection roundtrip. */
    int cfd = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(cfd >= 0);
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock_path);
    assert(connect(cfd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) == 0);
    const char *wire = "NOTIFY critical -1 CLI\twarning\tAlert\tDisk full\n";
    assert(write(cfd, wire, strlen(wire)) == static_cast<ssize_t>(strlen(wire)));
    assert(srv.handle_readable(store, 6000) == 1);
    char resp[64] = {};
    ssize_t rn = read(cfd, resp, sizeof(resp) - 1);
    close(cfd);
    assert(rn > 0 && strncmp(resp, "OK ", 3) == 0);
    assert(store.count() == 5);

    /* Early client disconnect must not kill NotifyServer with SIGPIPE even with SIG_DFL. */
    pid_t sp_child = fork();
    assert(sp_child >= 0);
    if (sp_child == 0) {
        signal(SIGPIPE, SIG_DFL);
        char sp_sock[96];
        snprintf(sp_sock, sizeof(sp_sock), "%s/notify-sp.sock", tmp_dir);
        desktop::NotificationStore child_store;
        desktop::NotifyServer child_srv;
        if (!child_srv.listen(sp_sock)) _exit(1);

        struct sockaddr_un sp_addr{};
        sp_addr.sun_family = AF_UNIX;
        snprintf(sp_addr.sun_path, sizeof(sp_addr.sun_path), "%s", sp_sock);

        int early = socket(AF_UNIX, SOCK_STREAM, 0);
        if (early < 0) _exit(2);
        if (connect(early, reinterpret_cast<struct sockaddr *>(&sp_addr), sizeof(sp_addr)) != 0) {
            _exit(3);
        }
        if (write(early, "LIST\n", 5) != 5) _exit(4);
        close(early);

        if (child_srv.handle_readable(child_store, 6500) != 1) _exit(5);

        /* Follow-up client must still get a valid reply after the failed write. */
        int follow = socket(AF_UNIX, SOCK_STREAM, 0);
        if (follow < 0) _exit(6);
        if (connect(follow, reinterpret_cast<struct sockaddr *>(&sp_addr), sizeof(sp_addr)) != 0) {
            _exit(7);
        }
        if (write(follow, "COUNT\n", 6) != 6) _exit(8);
        if (child_srv.handle_readable(child_store, 6600) != 1) _exit(9);
        char fresp[64] = {};
        ssize_t fn = read(follow, fresp, sizeof(fresp) - 1);
        close(follow);
        child_srv.close();
        if (fn <= 0 || strcmp(fresp, "OK 0 0\n") != 0) _exit(10);
        _exit(0);
    }
    int sp_status = 0;
    assert(waitpid(sp_child, &sp_status, 0) == sp_child);
    assert(WIFEXITED(sp_status) && WEXITSTATUS(sp_status) == 0);

    /* 3. ToastPopupView & NotificationCenterView rendering & interaction. */
    ui::WidgetHost toast_host;
    auto *tv = new desktop::ToastPopupView();
    tv->sync_store(store);
    assert(tv->visible_count() == 2); /* two critical toasts visible */
    toast_host.set_root(tv, true);
    ui::Size tsz = tv->preferred_size();
    toast_host.layout(tsz.w, tsz.h);

    auto *tpx = static_cast<uint32_t *>(calloc(static_cast<size_t>(tsz.w * tsz.h), sizeof(uint32_t)));
    assert(tpx != nullptr);
    gfx::Canvas tcanvas(tpx, tsz.w, tsz.h);
    toast_host.invalidate_all();
    toast_host.paint(tcanvas, gfx::Rect{0, 0, tsz.w, tsz.h}, 120u);
    uint32_t card_px = tcanvas.get_pixel(10, 10);
    assert(((card_px >> 16) & 0xffu) == 248u && ((card_px >> 8) & 0xffu) == 250u &&
           (card_px & 0xffu) == 254u);
    free(tpx);

    ui::WidgetHost nc_host;
    auto *nc = new desktop::NotificationCenterView();
    store.mark_all_read();
    assert(store.unread_count() == 0);
    nc->sync_store(store);
    assert(nc->item_count() == 5);
    nc_host.set_root(nc, true);
    nc_host.layout(desktop::NotificationCenterView::PANEL_W,
                   desktop::NotificationCenterView::PANEL_H);

    bool cleared = false;
    nc->on_clear_all = [&]() {
        cleared = true;
        store.clear_all();
    };
    /* Click Clear All button at top-right of Notification Center. */
    ui::PointerEvent click{};
    click.kind = ui::PointerEventKind::Down;
    click.button = ui::MouseButton::Left;
    click.x = desktop::NotificationCenterView::PANEL_W - 16 - 30;
    click.y = 24;
    nc_host.dispatch_pointer(click);
    assert(cleared && store.count() == 0);

    srv.close();
    rmdir(tmp_dir);
}

void test_quick_settings_and_system_controls() {
    ui::set_theme(ui::ThemeMode::Light);
    ui::i18n().set_locale("en");

    char tmp_dir[] = "/tmp/brisa-qs-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);

    /* Create mock sysfs power_supply/BAT0 and backlight/panel0 directories. */
    ui::String ps_dir = ui::String::format("%s/ps", tmp_dir);
    ui::String bat_dir = ui::String::format("%s/ps/BAT0", tmp_dir);
    ui::String bl_dir = ui::String::format("%s/bl", tmp_dir);
    ui::String bl_dev = ui::String::format("%s/bl/panel0", tmp_dir);
    assert(mkdir(ps_dir.c_str(), 0700) == 0);
    assert(mkdir(bat_dir.c_str(), 0700) == 0);
    assert(mkdir(bl_dir.c_str(), 0700) == 0);
    assert(mkdir(bl_dev.c_str(), 0700) == 0);

    auto write_str = [](const ui::String &p, const char *s) {
        FILE *f = fopen(p.c_str(), "w");
        assert(f != nullptr);
        fputs(s, f);
        fclose(f);
    };
    write_str(ui::String::format("%s/type", bat_dir.c_str()), "Battery\n");
    write_str(ui::String::format("%s/capacity", bat_dir.c_str()), "84\n");
    write_str(ui::String::format("%s/status", bat_dir.c_str()), "Charging\n");
    write_str(ui::String::format("%s/max_brightness", bl_dev.c_str()), "200\n");
    write_str(ui::String::format("%s/brightness", bl_dev.c_str()), "120\n");

    /* Mock netd control socket responding to STATUS and DOWN/UP. */
    char net_sock[96];
    snprintf(net_sock, sizeof(net_sock), "%s/net.ctl", tmp_dir);
    int srv_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(srv_fd >= 0);
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", net_sock);
    assert(bind(srv_fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) == 0);
    assert(listen(srv_fd, 4) == 0);

    pid_t mock_netd = fork();
    assert(mock_netd >= 0);
    if (mock_netd == 0) {
        bool online = true;
        for (int req = 0; req < 4; req++) {
            int cfd = accept(srv_fd, nullptr, nullptr);
            if (cfd < 0) break;
            char buf[128] = {};
            ssize_t n = read(cfd, buf, sizeof(buf) - 1);
            if (n > 0) {
                if (strncmp(buf, "DOWN ", 5) == 0) {
                    online = false;
                    const char *ok = "OK\n";
                    if (write(cfd, ok, 3) != 3) _exit(1);
                } else if (strncmp(buf, "UP ", 3) == 0) {
                    online = true;
                    const char *ok = "OK\n";
                    if (write(cfd, ok, 3) != 3) _exit(1);
                } else {
                    const char *st = online ? "connectivity=online\neth0 online 10.0.2.15/24\n"
                                            : "connectivity=offline\neth0 down -\n";
                    if (write(cfd, st, strlen(st)) < 0) _exit(1);
                }
            }
            close(cfd);
        }
        close(srv_fd);
        _exit(0);
    }
    close(srv_fd);

    desktop::SystemControls ctrl;
    ctrl.set_net_socket_path(net_sock);
    ctrl.set_power_supply_dir(ps_dir.c_str());
    ctrl.set_backlight_dir(bl_dir.c_str());
    ctrl.set_state_dir(tmp_dir);
    ctrl.refresh_all();

    assert(ctrl.network().daemon_reachable && ctrl.network().online);
    assert(strcmp(ctrl.network().primary_iface.c_str(), "eth0") == 0);
    assert(ctrl.battery().present && ctrl.battery().percent == 84 && ctrl.battery().charging);
    assert(ctrl.has_hardware_backlight() && ctrl.brightness_percent() == 60);

    /* Setting brightness writes scaled raw value (50% of 200 = 100) back to sysfs backlight. */
    assert(ctrl.set_brightness(50));
    FILE *bf = fopen(ui::String::format("%s/brightness", bl_dev.c_str()).c_str(), "r");
    assert(bf != nullptr);
    int raw_br = 0;
    assert(fscanf(bf, "%d", &raw_br) == 1 && raw_br == 100);
    fclose(bf);

    /* Toggle network sends DOWN eth0 and refreshes status to offline. */
    assert(ctrl.toggle_network());
    assert(!ctrl.network().online);

    int mstatus = 0;
    waitpid(mock_netd, &mstatus, 0);
    assert(WIFEXITED(mstatus) && WEXITSTATUS(mstatus) == 0);

    /* Audio volume + mute persistence. */
    ctrl.set_volume(45);
    ctrl.set_volume_muted(true);
    desktop::SystemControls ctrl2;
    ctrl2.set_state_dir(tmp_dir);
    ctrl2.load_audio_state();
    assert(ctrl2.volume_percent() == 45 && ctrl2.volume_muted());

    /* QuickSettingsView rendering & Dark Mode tile click. */
    ui::WidgetHost qs_host;
    auto *qs = new desktop::QuickSettingsView();
    qs->sync_state(ctrl, ui::ThemeMode::Light, false);
    qs_host.set_root(qs, true);
    qs_host.layout(desktop::QuickSettingsView::PANEL_W, desktop::QuickSettingsView::PANEL_H);

    ui::ThemeMode requested_theme = ui::ThemeMode::Light;
    qs->on_request_theme = [&](ui::ThemeMode m) { requested_theme = m; };
    /* Click Dark Mode tile (tile index 1: top-right). */
    ui::PointerEvent click{};
    click.kind = ui::PointerEventKind::Down;
    click.button = ui::MouseButton::Left;
    click.x = desktop::QuickSettingsView::PANEL_W - 60;
    click.y = 40;
    qs_host.dispatch_pointer(click);
    assert(requested_theme == ui::ThemeMode::Dark);

    const int32_t qw = desktop::QuickSettingsView::PANEL_W;
    const int32_t qh = desktop::QuickSettingsView::PANEL_H;
    auto *qpx = static_cast<uint32_t *>(calloc(static_cast<size_t>(qw * qh), sizeof(uint32_t)));
    assert(qpx != nullptr);
    gfx::Canvas qcanvas(qpx, qw, qh);
    qs_host.invalidate_all();
    qs_host.paint(qcanvas, gfx::Rect{0, 0, qw, qh}, 120u);
    uint32_t bg = qcanvas.get_pixel(8, 8);
    assert(((bg >> 16) & 0xffu) == 244u && ((bg >> 8) & 0xffu) == 247u && (bg & 0xffu) == 253u);
    free(qpx);

    /* Cleanup temp directory. */
    unlink(net_sock);
    unlink(ui::String::format("%s/type", bat_dir.c_str()).c_str());
    unlink(ui::String::format("%s/capacity", bat_dir.c_str()).c_str());
    unlink(ui::String::format("%s/status", bat_dir.c_str()).c_str());
    unlink(ui::String::format("%s/max_brightness", bl_dev.c_str()).c_str());
    unlink(ui::String::format("%s/brightness", bl_dev.c_str()).c_str());
    unlink(ui::String::format("%s/audio.conf", tmp_dir).c_str());
    rmdir(bat_dir.c_str());
    rmdir(ps_dir.c_str());
    rmdir(bl_dev.c_str());
    rmdir(bl_dir.c_str());
    rmdir(tmp_dir);
}

void test_session_lock_and_auth() {
    ui::set_theme(ui::ThemeMode::Light);
    ui::i18n().set_locale("en");

    /* 1. LocalAuthBackend: default account + custom salted SHA-256 auth file. */
    desktop::LocalAuthBackend def_auth;
    def_auth.load_default("/tmp/nonexistent-brisa-auth.conf");
    assert(def_auth.user_count() == 1);
    assert(strcmp(def_auth.user_at(0)->username.c_str(), "brisa") == 0);
    assert(def_auth.authenticate("brisa", ""));

    char tmp_dir[] = "/tmp/brisa-lock-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    ui::String auth_path = ui::String::format("%s/auth.conf", tmp_dir);
    ui::String alice_hash = desktop::LocalAuthBackend::hash_password_hex("s1", "secret123");
    assert(alice_hash.size() == 64);
    {
        FILE *f = fopen(auth_path.c_str(), "w");
        assert(f != nullptr);
        fprintf(f, "# Test accounts\nalice:Alice Dev:s1:%s\nbob:Bob Guest::\n", alice_hash.c_str());
        fclose(f);
    }

    desktop::LocalAuthBackend auth;
    assert(auth.load_file(auth_path.c_str()));
    assert(auth.user_count() == 2);
    assert(auth.user_at(0)->password_required);
    assert(!auth.user_at(1)->password_required);
    assert(auth.authenticate("alice", "secret123"));
    assert(!auth.authenticate("alice", "wrong"));
    assert(!auth.authenticate("alice", ""));
    assert(auth.authenticate("bob", ""));
    assert(!auth.authenticate("ghost", ""));

    /* 2. LockScreenView widget: rejected vs accepted password + rendering. */
    ui::WidgetHost lhost;
    auto *lv = new desktop::LockScreenView();
    lv->set_auth_backend(&auth);
    lv->configure(desktop::LockMode::Login, "alice");
    lhost.set_root(lv, true);
    lhost.layout(800, 600);

    ui::String authed_user;
    lv->on_authenticated = [&](const ui::String &u) { authed_user = u; };
    lv->password_box()->set_text("badpass");
    assert(!lv->attempt_authenticate());
    assert(!lv->error_message().empty());
    assert(authed_user.empty());

    lv->password_box()->set_text("secret123");
    assert(lv->attempt_authenticate());
    assert(lv->error_message().empty());
    assert(strcmp(authed_user.c_str(), "alice") == 0);

    auto *lpx = static_cast<uint32_t *>(calloc(800u * 600u, sizeof(uint32_t)));
    assert(lpx != nullptr);
    gfx::Canvas lcanvas(lpx, 800, 600);
    lhost.invalidate_all();
    lhost.paint(lcanvas, gfx::Rect{0, 0, 800, 600}, 120u);
    assert(lcanvas.get_pixel(400, 300) != 0);
    free(lpx);

    /* 3. End-to-end ext-session-lock-v1: lock, shortcut isolation, crash safety, and unlock. */
    setenv("XDG_RUNTIME_DIR", tmp_dir, 1);
    comp::HeadlessOutput hout;
    assert(hout.init(800, 600, 60));
    comp::Compositor comp;
    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-lock-test";
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;
    assert(comp.init(hout.output(), cfg));

    /* Child 1 locks the session and abruptly exits without unlock_and_destroy() (crash test). */
    pid_t p1 = fork();
    assert(p1 >= 0);
    if (p1 == 0) {
        ui::App app;
        desktop::SessionLockClient lc;
        app.on_registry_global_ext = [&](struct wl_registry *r, uint32_t n, const char *iface,
                                         uint32_t v) { lc.bind_global(r, n, iface, v); };
        app.on_before_present = [&]() { lc.present_if_needed(); };
        if (!app.connect("wayland-lock-test") || !lc.available()) _exit(1);
        if (!lc.lock(app, def_auth, desktop::LockMode::Lock, "brisa")) _exit(2);
        for (int i = 0; i < 10; i++) {
            app.roundtrip();
            lc.present_if_needed();
        }
        /* Simulate crash without calling unlock_and_destroy(). */
        _exit(0);
    }

    int st1 = 0;
    bool saw_locked_during_p1 = false;
    for (int i = 0; i < 200; i++) {
        comp.step(10);
        if (comp.session_locked()) {
            saw_locked_during_p1 = true;
        }
        if (waitpid(p1, &st1, WNOHANG) == p1) {
            break;
        }
    }
    assert(WIFEXITED(st1) && WEXITSTATUS(st1) == 0);
    assert(saw_locked_during_p1);
    /* Pump compositor after client 1 disconnected: MUST stay locked per ext-session-lock-v1! */
    for (int i = 0; i < 10; i++) {
        comp.step(5);
    }
    assert(comp.session_locked());

    /* Verify WM shortcuts (Win+D) cannot bypass the locked session. */
    struct gfx_input_event ev{};
    ev.type = GFX_INPUT_KEY;
    ev.code = KEY_LEFTMETA;
    ev.value = 1;
    comp.feed_input_event(ev);
    ev.code = KEY_D;
    ev.value = 1;
    ev.modifiers = GFX_MOD_SUPER;
    comp.feed_input_event(ev);
    ev.code = KEY_D;
    ev.value = 0;
    comp.feed_input_event(ev);
    ev.code = KEY_LEFTMETA;
    ev.value = 0;
    ev.modifiers = 0;
    comp.feed_input_event(ev);
    assert(comp.session_locked());

    /* Child 2 takes over lock and explicitly unlocks via unlock_and_destroy(). */
    pid_t p2 = fork();
    assert(p2 >= 0);
    if (p2 == 0) {
        ui::App app;
        desktop::SessionLockClient lc;
        app.on_registry_global_ext = [&](struct wl_registry *r, uint32_t n, const char *iface,
                                         uint32_t v) { lc.bind_global(r, n, iface, v); };
        app.on_before_present = [&]() { lc.present_if_needed(); };
        if (!app.connect("wayland-lock-test") || !lc.available()) _exit(1);
        if (!lc.lock(app, def_auth, desktop::LockMode::Lock, "brisa")) _exit(2);
        for (int i = 0; i < 8; i++) {
            app.roundtrip();
            lc.present_if_needed();
        }
        lc.unlock_and_destroy();
        app.roundtrip();
        lc.reset();
        app.disconnect();
        _exit(0);
    }

    int st2 = 0;
    for (int i = 0; i < 200; i++) {
        comp.step(10);
        if (waitpid(p2, &st2, WNOHANG) == p2) {
            break;
        }
    }
    assert(WIFEXITED(st2) && WEXITSTATUS(st2) == 0);
    for (int i = 0; i < 10; i++) {
        comp.step(5);
    }
    assert(!comp.session_locked());

    comp.destroy();
    hout.destroy();
    unlink(auth_path.c_str());
    rmdir(tmp_dir);
}

void test_virtual_desktops_and_task_view() {
    ui::set_theme(ui::ThemeMode::Light);
    ui::i18n().set_locale("en");

    /* 1. TaskView widget: multi-desktop sync, active filtering, Move/New/Activate/Close + paint. */
    ui::Vec<desktop::WorkspaceInfo> ws_list;
    desktop::WorkspaceInfo w1;
    w1.id = 1;
    w1.name = "Desktop 1";
    w1.coord = 0;
    w1.active = true;
    ws_list.push_back(w1);
    desktop::WorkspaceInfo w2;
    w2.id = 2;
    w2.name = "Desktop 2";
    w2.coord = 1;
    w2.active = false;
    ws_list.push_back(w2);

    ui::Vec<desktop::ToplevelInfo> tls;
    desktop::ToplevelInfo t1;
    t1.id = 10;
    t1.title = "Editor";
    t1.app_id = "org.brisa.editor";
    t1.workspace_id = 1;
    tls.push_back(t1);
    desktop::ToplevelInfo t2;
    t2.id = 20;
    t2.title = "Terminal";
    t2.app_id = "org.brisa.terminal";
    t2.workspace_id = 2;
    tls.push_back(t2);

    ui::WidgetHost tv_host;
    auto *tv = new desktop::TaskView();
    tv_host.set_root(tv, true);
    tv_host.layout(800, 600);
    tv->sync(ws_list, tls);

    assert(tv->desktop_card_count() == 2);
    assert(tv->window_card_count() == 1); /* only Desktop 1's window shown */
    assert(tv->desktop_card(0).window_count == 1);
    assert(tv->desktop_card(1).window_count == 1);

    uint32_t moved_tid = 0;
    uint32_t moved_ws = 0;
    uint32_t activated_ws = 0;
    bool created_ws = false;
    tv->on_move_window = [&](uint32_t tid, uint32_t target) {
        moved_tid = tid;
        moved_ws = target;
    };
    tv->on_activate_workspace = [&](uint32_t id) { activated_ws = id; };
    tv->on_create_workspace = [&]() { created_ws = true; };

    /* Click Move > button on window card 0 -> targets Desktop 2. */
    gfx::Rect mr = tv->window_card(0).move_rect;
    assert(!mr.empty());
    ui::PointerEvent click{};
    click.kind = ui::PointerEventKind::Down;
    click.button = ui::MouseButton::Left;
    click.x = mr.x + mr.w / 2;
    click.y = mr.y + mr.h / 2;
    tv_host.dispatch_pointer(click);
    assert(moved_tid == 10 && moved_ws == 2);

    /* Click Desktop 2 card -> activates workspace 2. */
    gfx::Rect d2r = tv->desktop_card(1).card_rect;
    click.x = d2r.x + 20;
    click.y = d2r.y + 40;
    tv_host.dispatch_pointer(click);
    assert(activated_ws == 2);

    /* Click "+ New desktop" card -> requests workspace creation. */
    gfx::Rect ndr = tv->new_desktop_rect();
    assert(!ndr.empty());
    click.x = ndr.x + ndr.w / 2;
    click.y = ndr.y + ndr.h / 2;
    tv_host.dispatch_pointer(click);
    assert(created_ws);

    auto *tpx = static_cast<uint32_t *>(calloc(800u * 600u, sizeof(uint32_t)));
    assert(tpx != nullptr);
    gfx::Canvas tv_canvas(tpx, 800, 600);
    tv_host.invalidate_all();
    tv_host.paint(tv_canvas, gfx::Rect{0, 0, 800, 600}, 120u);
    assert(tv_canvas.get_pixel(400, 560) != 0);
    free(tpx);

    /* 2. End-to-end compositor ext-workspace-v1 + zbrisa_shell_v1 + Win+Ctrl shortcuts. */
    char tmp_dir[] = "/tmp/brisa-ws-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    setenv("XDG_RUNTIME_DIR", tmp_dir, 1);

    comp::HeadlessOutput hout;
    assert(hout.init(800, 600, 60));
    comp::Compositor comp;
    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-ws-test";
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;
    assert(comp.init(hout.output(), cfg));
    assert(comp.workspace_count() == 1 && comp.active_workspace_id() == 1);

    int ready_pipe[2];
    int done_pipe[2];
    assert(pipe(ready_pipe) == 0 && pipe(done_pipe) == 0);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        close(ready_pipe[0]);
        close(done_pipe[1]);

        ui::App app;
        desktop::ShellClient shell;
        desktop::WorkspaceClient ws;
        app.on_registry_global_ext = [&](struct wl_registry *r, uint32_t n, const char *iface,
                                         uint32_t v) {
            shell.bind_global(r, n, iface, v);
            ws.bind_global(r, n, iface, v);
        };
        if (!app.connect("wayland-ws-test") || !shell.bound() || !ws.available()) _exit(1);
        app.roundtrip();
        if (ws.workspaces().size() != 1 || ws.active_workspace_id() != 1) _exit(2);

        /* Map Win A on Desktop 1. */
        ui::WindowOptions wopts;
        wopts.width = 240;
        wopts.height = 160;
        wopts.title = "WinA";
        wopts.app_id = "app.a";
        ui::Window *win_a = app.create_window(wopts);
        if (!win_a) _exit(3);
        win_a->on_paint = [](gfx::Canvas &c, gfx::Rect, uint32_t) {
            c.clear(gfx::Color::rgb(60, 120, 180));
        };
        for (int i = 0; i < 6; i++) {
            app.roundtrip();
            win_a->present_if_needed();
        }
        if (shell.toplevels().size() != 1 || shell.toplevels()[0].workspace_id != 1) _exit(4);
        uint32_t tid_a = shell.toplevels()[0].id;

        /* Create Desktop 2 via ext-workspace-v1 and verify auto-activation. */
        if (!ws.create_workspace("Work")) _exit(5);
        for (int i = 0; i < 6; i++) app.roundtrip();
        if (ws.workspaces().size() != 2 || ws.active_workspace_id() != 2) _exit(6);

        /* Move Win A to Desktop 2 via zbrisa_shell_v1.move_toplevel_workspace. */
        shell.move_to_workspace(tid_a, 2);
        for (int i = 0; i < 6; i++) app.roundtrip();
        const desktop::ToplevelInfo *tla = shell.find_toplevel(tid_a);
        if (!tla || tla->workspace_id != 2) _exit(7);

        /* Remove Desktop 2 via ext-workspace-v1 -> Win A must migrate back to Desktop 1. */
        if (!ws.remove(2)) _exit(8);
        for (int i = 0; i < 6; i++) app.roundtrip();
        if (ws.workspaces().size() != 1 || ws.active_workspace_id() != 1) _exit(9);
        tla = shell.find_toplevel(tid_a);
        if (!tla || tla->workspace_id != 1) _exit(10);

        /* Signal parent to test Win+Ctrl+D / Left / Right / F4 shortcuts. */
        char ok = 'R';
        if (write(ready_pipe[1], &ok, 1) != 1) _exit(11);
        close(ready_pipe[1]);

        struct pollfd pfd;
        pfd.fd = done_pipe[0];
        pfd.events = POLLIN;
        for (int i = 0; i < 200; i++) {
            app.step(10);
            if (poll(&pfd, 1, 0) > 0) break;
        }
        close(done_pipe[0]);
        app.destroy_window(win_a);
        ws.reset();
        shell.reset();
        app.disconnect();
        _exit(0);
    }

    close(ready_pipe[1]);
    close(done_pipe[0]);
    bool client_ready = false;
    for (int i = 0; i < 300 && !client_ready; i++) {
        comp.step(10);
        struct pollfd pfd{ready_pipe[0], POLLIN, 0};
        if (poll(&pfd, 1, 0) > 0) {
            char ch = 0;
            if (read(ready_pipe[0], &ch, 1) == 1) client_ready = true;
        }
    }
    close(ready_pipe[0]);
    assert(client_ready);
    assert(comp.workspace_count() == 1 && comp.active_workspace_id() == 1);

    /* Send Win+Ctrl+D -> creates and activates workspace 3 (next_workspace_id_). */
    auto send_win_ctrl_key = [&comp](uint16_t code) {
        struct gfx_input_event ev{};
        ev.type = GFX_INPUT_KEY;
        ev.code = KEY_LEFTMETA;
        ev.value = 1;
        comp.feed_input_event(ev);
        ev.code = KEY_LEFTCTRL;
        ev.value = 1;
        ev.modifiers = GFX_MOD_SUPER;
        comp.feed_input_event(ev);
        ev.code = code;
        ev.value = 1;
        ev.modifiers = GFX_MOD_SUPER | GFX_MOD_CTRL;
        comp.feed_input_event(ev);
        ev.value = 0;
        comp.feed_input_event(ev);
        ev.code = KEY_LEFTCTRL;
        ev.value = 0;
        ev.modifiers = GFX_MOD_SUPER;
        comp.feed_input_event(ev);
        ev.code = KEY_LEFTMETA;
        ev.value = 0;
        ev.modifiers = 0;
        comp.feed_input_event(ev);
    };

    send_win_ctrl_key(KEY_D);
    assert(comp.workspace_count() == 2);
    uint32_t ws_new = comp.active_workspace_id();
    assert(ws_new != 1);

    send_win_ctrl_key(KEY_LEFT);
    assert(comp.active_workspace_id() == 1);

    send_win_ctrl_key(KEY_RIGHT);
    assert(comp.active_workspace_id() == ws_new);

    send_win_ctrl_key(KEY_F4);
    assert(comp.workspace_count() == 1 && comp.active_workspace_id() == 1);

    /* Removing the last remaining workspace must fail cleanly. */
    send_win_ctrl_key(KEY_F4);
    assert(comp.workspace_count() == 1 && comp.active_workspace_id() == 1);

    char done = 'D';
    assert(write(done_pipe[1], &done, 1) == 1);
    close(done_pipe[1]);

    int st = 0;
    for (int i = 0; i < 200; i++) {
        comp.step(10);
        if (waitpid(pid, &st, WNOHANG) == pid) break;
    }
    assert(WIFEXITED(st) && WEXITSTATUS(st) == 0);

    comp.destroy();
    hout.destroy();
    rmdir(tmp_dir);
}

void test_live_config_sync() {
    char tmp_dir[] = "/tmp/brisa-live-sync-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);

    ui::String rt_dir = ui::String::format("%s/rt", tmp_dir);
    ui::String etc_dir = ui::String::format("%s/etc", tmp_dir);
    assert(mkdir(rt_dir.c_str(), 0700) == 0);
    assert(mkdir(etc_dir.c_str(), 0700) == 0);
    ui::String auth_path = ui::String::format("%s/brisa-auth.conf", etc_dir.c_str());

    desktop::LiveConfigWatcher watcher;
    assert(watcher.open(rt_dir.c_str(), auth_path.c_str(), nullptr));
    assert(watcher.is_open() && watcher.fd() >= 0);

    ui::String theme_p = ui::String::format("%s/theme.conf", rt_dir.c_str());
    ui::String wp_p = ui::String::format("%s/wallpaper.conf", rt_dir.c_str());
    ui::String sc_p = ui::String::format("%s/brisa-settings.conf", rt_dir.c_str());

    auto write_atomic = [](const char *dst, const char *txt) {
        ui::String tmp = ui::String::format("%s.tmp", dst);
        FILE *f = fopen(tmp.c_str(), "w");
        assert(f != nullptr);
        fputs(txt, f);
        fclose(f);
        assert(rename(tmp.c_str(), dst) == 0);
    };

    write_atomic(theme_p.c_str(), "dark\n");
    write_atomic(wp_p.c_str(), "mode=fit\npath=/usr/share/wallpapers/custom.png\ncolor=#112233\naccent=#ff5500\n");
    write_atomic(sc_p.c_str(),
                 "[locale]\nlang=es\n[notifications]\ndnd=true\n[a11y]\ntext_scale=1.25\n"
                 "reduced_motion=true\nappearance.wallpaper_mode = fit\n"
                 "appearance.wallpaper_path = /usr/share/wallpapers/custom.png\n"
                 "appearance.wallpaper_color = #112233\ndisplay.brightness = 65\n"
                 "time.use_24h = false\n");
    write_atomic(auth_path.c_str(), "brisa:Matias::\n");

    struct pollfd pfd{};
    pfd.fd = watcher.fd();
    pfd.events = POLLIN;
    assert(poll(&pfd, 1, 200) == 1);

    uint32_t mask = watcher.drain_changed_mask();
    assert((mask & desktop::LIVE_CHANGE_THEME) != 0);
    assert((mask & desktop::LIVE_CHANGE_WALLPAPER) != 0);
    assert((mask & desktop::LIVE_CHANGE_SETTINGS) != 0);
    assert((mask & desktop::LIVE_CHANGE_AUTH) != 0);

    ui::ThemeMode tm = ui::ThemeMode::Light;
    assert(desktop::parse_theme_conf(theme_p.c_str(), &tm) && tm == ui::ThemeMode::Dark);

    desktop::WallpaperConfState wc;
    assert(desktop::parse_wallpaper_conf(wp_p.c_str(), &wc));
    assert(wc.has_mode && wc.mode == desktop::WallpaperMode::Fit);
    assert(wc.has_path && wc.path == "/usr/share/wallpapers/custom.png");
    assert(wc.has_color && wc.color.r == 0x11 && wc.color.g == 0x22 && wc.color.b == 0x33);
    assert(wc.has_accent && wc.accent.r == 0xff && wc.accent.g == 0x55 && wc.accent.b == 0x00);

    desktop::BrisaSettingsConfState sc;
    assert(desktop::parse_brisa_settings_conf(sc_p.c_str(), &sc));
    assert(sc.has_lang && sc.lang == "es");
    assert(sc.has_dnd && sc.dnd);
    assert(sc.has_reduced_motion && sc.reduced_motion);
    assert(sc.has_text_scale && sc.text_scale > 1.24f && sc.text_scale < 1.26f);
    assert(sc.has_wallpaper_mode && sc.wallpaper_mode == desktop::WallpaperMode::Fit);
    assert(sc.has_wallpaper_path && sc.wallpaper_path == "/usr/share/wallpapers/custom.png");
    assert(sc.has_wallpaper_color && sc.wallpaper_color.r == 0x11 &&
           sc.wallpaper_color.g == 0x22 && sc.wallpaper_color.b == 0x33);
    assert(sc.has_brightness && sc.brightness == 65);
    assert(sc.has_use_24h && !sc.use_24h);

    /* TaskbarView 12h vs 24h clock formatting (15:05 -> 3:05 PM). */
    {
        desktop::TaskbarView tb;
        struct tm fix{};
        fix.tm_year = 2026 - 1900;
        fix.tm_mon = 5;
        fix.tm_mday = 10;
        fix.tm_hour = 15;
        fix.tm_min = 5;
        fix.tm_isdst = -1;
        time_t t = mktime(&fix);
        tb.set_use_24h(true);
        tb.update_clock(t);
        assert(tb.clock_text() == "15:05");
        tb.set_use_24h(false);
        tb.update_clock(t);
        assert(tb.clock_text() == "3:05 PM");
    }

    /* AppRegistry path-traversal ID rejection & ConfigStore desktop.icon.<id> override. */
    {
        ui::String bad_app = ui::String::format("%s/bad_id.app", rt_dir.c_str());
        FILE *bf = fopen(bad_app.c_str(), "w");
        assert(bf != nullptr);
        fputs("id=../../escape\nname=Escape\nexec=/bin/sh\n", bf);
        fclose(bf);
        desktop::AppDescriptor bad_desc;
        assert(!desktop::AppRegistry::parse_file(bad_app.c_str(), &bad_desc));
        unlink(bad_app.c_str());
    }

    watcher.close();
    unlink(theme_p.c_str());
    unlink(wp_p.c_str());
    unlink(sc_p.c_str());
    unlink(auth_path.c_str());
    rmdir(rt_dir.c_str());
    rmdir(etc_dir.c_str());
    rmdir(tmp_dir);
}

} // namespace

int main() {
    test_wallpaper_modes_and_rendering();
    test_desktop_view_icons_and_interaction();
    test_layer_shell_protocol_and_work_area();
    test_pin_store_and_taskbar_view();
    test_foreign_toplevel_and_shell_protocol();
    test_start_menu_and_power_actions();
    test_app_registry();
    test_alt_tab_and_win_shortcuts();
    test_window_snapping_and_snap_layouts();
    test_notifications_and_center();
    test_quick_settings_and_system_controls();
    test_session_lock_and_auth();
    test_virtual_desktops_and_task_view();
    test_live_config_sync();
    printf("[PASS] test_desktop\n");
    return 0;
}
