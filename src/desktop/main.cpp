#include "a11y.hpp"
#include "alt_tab.hpp"
#include "app.hpp"
#include "app_registry.hpp"
#include "auth.hpp"
#include "desktop_view.hpp"
#include "i18n.hpp"
#include "live_sync.hpp"
#include "lock_screen.hpp"
#include "notify_store.hpp"
#include "notify_ui.hpp"
#include "quick_settings.hpp"
#include "shell_client.hpp"
#include "snap_layouts.hpp"
#include "start_menu.hpp"
#include "sys_controls.hpp"
#include "task_view.hpp"
#include "taskbar.hpp"
#include "theme.hpp"
#include "widget.hpp"

#include <brisa-shell-v1-client-protocol.h>

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace {

void usage() {
    printf("Usage: desktop-shell [--theme light|dark|hc] [--lang en|es] "
           "[--wallpaper PATH] [--wallpaper-mode fill|fit|stretch|center|solid] "
           "[--no-icons] [--login] [--auth-file PATH] [--wait-ms MS] [-v]\n");
    printf("  --theme MODE            Initial theme: light (default), dark, or hc\n");
    printf("  --lang CODE             Initial language: en or es\n");
    printf("  --wallpaper PATH        Custom PNG, JPEG, or SVG wallpaper path\n");
    printf("  --wallpaper-mode MODE   Scaling mode: fill (default), fit, stretch, center, solid\n");
    printf("  --no-icons              Hide desktop icons\n");
    printf("  --login                 Start session on the login screen\n");
    printf("  --auth-file PATH        Custom user/password file (default: /etc/brisa-auth.conf)\n");
    printf("  --wait-ms MS            Wait up to MS for compositor socket (default: 4000)\n");
    printf("  -v                      Verbose lifecycle logging\n");
}

void reap_children() {
    while (waitpid(-1, nullptr, WNOHANG) > 0) {
    }
}

bool launch_command(const char *cmd, bool verbose) {
    if (!cmd || !cmd[0]) {
        return false;
    }
    pid_t pid = fork();
    if (pid < 0) {
        printf("[ERR] desktop-shell: fork failed for '%s': %s\n", cmd, strerror(errno));
        return false;
    }
    if (pid == 0) {
        sigset_t empty;
        sigemptyset(&empty);
        sigprocmask(SIG_SETMASK, &empty, nullptr);
        signal(SIGPIPE, SIG_DFL);
        setsid();
        execl("/bin/sh", "sh", "-c", cmd, static_cast<char *>(nullptr));
        _exit(127);
    }
    if (verbose) {
        printf("[OK] desktop-shell: launched '%s' (pid=%d)\n", cmd, static_cast<int>(pid));
        fflush(stdout);
    }
    return true;
}

const char *theme_name(ui::ThemeMode m) {
    switch (m) {
    case ui::ThemeMode::Dark:
        return "dark";
    case ui::ThemeMode::HighContrast:
        return "hc";
    case ui::ThemeMode::Light:
    default:
        return "light";
    }
}

ui::String default_pins_path() {
    const char *rt = getenv("XDG_RUNTIME_DIR");
    if (rt && rt[0]) {
        ui::String p(rt);
        p.append("/desktop-pins.conf");
        return p;
    }
    return ui::String("/tmp/brisa-pins.conf");
}

ui::String default_persistent_pins_path() {
    const char *home = getenv("HOME");
    if (home && home[0] == '/') {
        return ui::String::format("%s/.config/brisa/pins.conf", home);
    }
    return ui::String();
}

ui::String default_user_settings_path() {
    const char *home = getenv("HOME");
    if (home && home[0] == '/') {
        return ui::String::format("%s/.config/brisa/settings.conf", home);
    }
    return ui::String();
}

void ensure_parent_dir(const char *file_path) {
    if (!file_path || !file_path[0]) return;
    char buf[512];
    size_t len = strlen(file_path);
    if (len >= sizeof(buf)) return;
    memcpy(buf, file_path, len + 1);
    char *slash = strrchr(buf, '/');
    if (!slash || slash == buf) return;
    *slash = '\0';
    for (char *p = buf + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(buf, 0755);
            *p = '/';
        }
    }
    mkdir(buf, 0755);
}

void update_user_settings_kv(const char *const *keys, const char *const *vals, size_t count) {
    ui::String path = default_user_settings_path();
    if (path.empty() || !keys || !vals || count == 0) {
        return;
    }
    ensure_parent_dir(path.c_str());

    ui::Vec<ui::String> lines;
    FILE *in = fopen(path.c_str(), "r");
    if (in) {
        char buf[1024];
        while (fgets(buf, sizeof(buf), in)) {
            size_t len = strlen(buf);
            while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
                buf[--len] = '\0';
            }
            lines.push_back(ui::String(buf));
        }
        fclose(in);
    }

    for (size_t k = 0; k < count; k++) {
        if (!keys[k] || !vals[k]) {
            continue;
        }
        size_t klen = strlen(keys[k]);
        ui::String entry = ui::String::format("%s = %s", keys[k], vals[k]);
        bool replaced = false;
        for (size_t i = 0; i < lines.size(); i++) {
            const char *s = lines[i].c_str();
            while (*s == ' ' || *s == '\t') {
                s++;
            }
            if (strncmp(s, keys[k], klen) == 0) {
                const char *after = s + klen;
                while (*after == ' ' || *after == '\t') {
                    after++;
                }
                if (*after == '=') {
                    lines[i] = entry;
                    replaced = true;
                    break;
                }
            }
        }
        if (!replaced) {
            lines.push_back(entry);
        }
    }

    ui::String tmp = ui::String::format("%s.tmp.%d", path.c_str(), static_cast<int>(getpid()));
    FILE *out = fopen(tmp.c_str(), "w");
    if (!out) {
        return;
    }
    for (size_t i = 0; i < lines.size(); i++) {
        fputs(lines[i].c_str(), out);
        fputc('\n', out);
    }
    if (fclose(out) == 0) {
        rename(tmp.c_str(), path.c_str());
    } else {
        unlink(tmp.c_str());
    }
}

void build_taskbar_specs(const desktop::AppRegistry &reg, const char *lang,
                         ui::Vec<desktop::TaskbarAppSpec> &specs) {
    specs.clear();
    const ui::Vec<desktop::AppDescriptor> &apps = reg.apps();
    for (size_t i = 0; i < apps.size(); i++) {
        if (apps[i].no_display) {
            continue;
        }
        desktop::TaskbarAppSpec sp;
        sp.id = apps[i].id;
        sp.label = apps[i].localized_name(lang);
        sp.icon_name = apps[i].icon_name;
        sp.app_id = apps[i].app_id;
        sp.exec_cmd = apps[i].format_exec();
        specs.push_back(ui::move(sp));
    }
}

void populate_desktop_icons(desktop::DesktopView &view, const desktop::AppRegistry &reg,
                            const char *lang) {
    view.clear_items();
    const ui::Vec<desktop::AppDescriptor> &apps = reg.apps();
    for (size_t i = 0; i < apps.size(); i++) {
        if (apps[i].no_display || !apps[i].desktop_icon) {
            continue;
        }
        desktop::DesktopItem item;
        item.id = apps[i].id;
        item.label = apps[i].localized_name(lang);
        item.icon_name = apps[i].icon_name;
        item.exec_cmd = apps[i].format_exec();
        view.add_item(item);
    }
}

/* Returns monotonic milliseconds for demand-driven notification expiration timers. */
uint64_t now_mono_ms() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000ull +
           static_cast<uint64_t>(ts.tv_nsec) / 1000000ull;
}

/* Returns milliseconds remaining until the next local minute boundary. */
uint32_t ms_until_next_minute() {
    time_t now = time(nullptr);
    struct tm tm_buf;
    if (!localtime_r(&now, &tm_buf)) {
        return 60000u;
    }
    int secs = 60 - tm_buf.tm_sec;
    if (secs <= 0 || secs > 60) {
        secs = 60;
    }
    return static_cast<uint32_t>(secs) * 1000u;
}

} // namespace

int main(int argc, char **argv) {
    ui::ThemeMode init_theme = ui::ThemeMode::Light;
    bool cli_theme = false;
    const char *init_lang = nullptr;
    const char *wallpaper_path = nullptr;
    desktop::WallpaperMode wp_mode = desktop::WallpaperMode::Fill;
    bool cli_wp_mode = false;
    bool show_icons = true;
    bool start_in_login = false;
    const char *auth_file_path = nullptr;
    int32_t wait_ms = 4000;
    bool verbose = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage();
            return 0;
        } else if (strcmp(argv[i], "--theme") == 0 && i + 1 < argc) {
            const char *t = argv[++i];
            if (strcmp(t, "light") == 0) {
                init_theme = ui::ThemeMode::Light;
            } else if (strcmp(t, "dark") == 0) {
                init_theme = ui::ThemeMode::Dark;
            } else if (strcmp(t, "hc") == 0) {
                init_theme = ui::ThemeMode::HighContrast;
            } else {
                printf("[ERR] desktop-shell: invalid theme '%s'\n", t);
                return 1;
            }
            cli_theme = true;
        } else if (strcmp(argv[i], "--lang") == 0 && i + 1 < argc) {
            init_lang = argv[++i];
        } else if (strcmp(argv[i], "--wallpaper") == 0 && i + 1 < argc) {
            wallpaper_path = argv[++i];
        } else if (strcmp(argv[i], "--wallpaper-mode") == 0 && i + 1 < argc) {
            if (!desktop::parse_wallpaper_mode(argv[++i], &wp_mode)) {
                printf("[ERR] desktop-shell: invalid wallpaper mode '%s'\n", argv[i]);
                return 1;
            }
            cli_wp_mode = true;
        } else if (strcmp(argv[i], "--no-icons") == 0) {
            show_icons = false;
        } else if (strcmp(argv[i], "--login") == 0) {
            start_in_login = true;
        } else if (strcmp(argv[i], "--auth-file") == 0 && i + 1 < argc) {
            auth_file_path = argv[++i];
        } else if (strcmp(argv[i], "--wait-ms") == 0 && i + 1 < argc) {
            wait_ms = atoi(argv[++i]);
            if (wait_ms < 0) wait_ms = 0;
        } else if (strcmp(argv[i], "-v") == 0) {
            verbose = true;
        } else {
            usage();
            return 1;
        }
    }

    desktop::BrisaSettingsConfState boot_sc;
    bool have_boot_sc = false;
    {
        ui::String cfg_p = default_user_settings_path();
        if (!cfg_p.empty()) {
            have_boot_sc = desktop::parse_brisa_settings_conf(cfg_p.c_str(), &boot_sc);
        }
    }
    if (have_boot_sc) {
        if (!cli_theme && boot_sc.has_theme) {
            init_theme = boot_sc.theme;
        }
        if (!init_lang && boot_sc.has_lang) {
            init_lang = boot_sc.lang.c_str();
        }
        if (!cli_wp_mode && boot_sc.has_wallpaper_mode) {
            wp_mode = boot_sc.wallpaper_mode;
        }
        if (!wallpaper_path && boot_sc.has_wallpaper_path && !boot_sc.wallpaper_path.empty()) {
            wallpaper_path = boot_sc.wallpaper_path.c_str();
        }
        if (boot_sc.has_reduced_motion) {
            ui::a11y().set_reduced_motion(boot_sc.reduced_motion);
        }
        if (boot_sc.has_focus_ring) {
            ui::a11y().set_always_show_focus_ring(boot_sc.focus_ring);
        }
        if (boot_sc.has_text_scale) {
            ui::a11y().set_text_scale(boot_sc.text_scale);
        }
    }

    if (init_theme == ui::ThemeMode::HighContrast) {
        ui::set_theme(init_theme);
    } else if (have_boot_sc && boot_sc.has_accent) {
        ui::set_theme(init_theme, boot_sc.accent);
    } else {
        ui::set_theme(init_theme);
    }
    if (init_lang) {
        ui::i18n().set_locale(init_lang);
    }

    /* Disconnected notification or control peers must not kill desktop-shell with SIGPIPE. */
    signal(SIGPIPE, SIG_IGN);

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGCHLD);
    sigprocmask(SIG_BLOCK, &mask, nullptr);
    int sig_fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);

    ui::App app;
    desktop::ShellClient shell;
    desktop::SessionLockClient lock_client;
    desktop::WorkspaceClient workspaces;
    app.on_registry_global_ext = [&shell, &lock_client, &workspaces](
                                     struct wl_registry *reg, uint32_t name, const char *iface,
                                     uint32_t version) {
        shell.bind_global(reg, name, iface, version);
        lock_client.bind_global(reg, name, iface, version);
        workspaces.bind_global(reg, name, iface, version);
    };
    app.on_ext_pointer = [&lock_client](struct wl_surface *surf, const ui::PointerEvent &ev) {
        lock_client.handle_pointer(surf, ev);
    };
    app.on_ext_wheel = [&lock_client](struct wl_surface *surf, const ui::WheelEvent &ev) {
        lock_client.handle_wheel(surf, ev);
    };
    app.on_ext_key = [&lock_client](struct wl_surface *surf, const ui::KeyEvent &ev) {
        lock_client.handle_key(surf, ev);
    };
    app.on_before_present = [&lock_client]() { lock_client.present_if_needed(); };

    bool connected = false;
    int32_t waited = 0;
    while (!connected) {
        if (app.connect()) {
            connected = true;
            break;
        }
        if (waited >= wait_ms) {
            break;
        }
        usleep(50000);
        waited += 50;
    }
    if (!connected) {
        printf("[ERR] desktop-shell: failed to connect to Wayland compositor\n");
        if (sig_fd >= 0) close(sig_fd);
        return 1;
    }
    if (!app.has_layer_shell()) {
        printf("[ERR] desktop-shell: compositor does not expose zwlr_layer_shell_v1\n");
        if (sig_fd >= 0) close(sig_fd);
        return 1;
    }

    if (sig_fd >= 0) {
        app.loop().add_fd(sig_fd, POLLIN, [&app, sig_fd](short) {
            struct signalfd_siginfo info;
            while (read(sig_fd, &info, sizeof(info)) == static_cast<ssize_t>(sizeof(info))) {
                if (info.ssi_signo == SIGCHLD) {
                    reap_children();
                } else if (info.ssi_signo == SIGINT || info.ssi_signo == SIGTERM) {
                    app.quit(0);
                }
            }
        });
    }

    /* 1. Background desktop & wallpaper layer surface. */
    ui::LayerSurfaceOptions bg_opts;
    bg_opts.layer = ui::Layer::Background;
    bg_opts.anchor = ui::LAYER_ANCHOR_TOP | ui::LAYER_ANCHOR_BOTTOM | ui::LAYER_ANCHOR_LEFT |
                     ui::LAYER_ANCHOR_RIGHT;
    bg_opts.exclusive_zone = -1;
    bg_opts.keyboard = ui::LayerKeyboard::OnDemand;
    bg_opts.ns = "brisa-desktop";
    bg_opts.transparent = false;

    ui::LayerSurface *bg_surface = app.create_layer_surface(bg_opts);
    if (!bg_surface) {
        printf("[ERR] desktop-shell: failed to create desktop layer surface\n");
        if (sig_fd >= 0) close(sig_fd);
        return 1;
    }

    /* 2. Bottom taskbar layer surface (48px exclusive zone). */
    ui::LayerSurfaceOptions bar_opts;
    bar_opts.layer = ui::Layer::Top;
    bar_opts.anchor = ui::LAYER_ANCHOR_BOTTOM | ui::LAYER_ANCHOR_LEFT | ui::LAYER_ANCHOR_RIGHT;
    bar_opts.width = 0;
    bar_opts.height = desktop::TaskbarView::BAR_HEIGHT;
    bar_opts.exclusive_zone = desktop::TaskbarView::BAR_HEIGHT;
    bar_opts.keyboard = ui::LayerKeyboard::OnDemand;
    bar_opts.ns = "brisa-taskbar";
    bar_opts.transparent = false;

    ui::LayerSurface *bar_surface = app.create_layer_surface(bar_opts);
    if (!bar_surface) {
        printf("[ERR] desktop-shell: failed to create taskbar layer surface\n");
        app.destroy_layer_surface(bg_surface);
        if (sig_fd >= 0) close(sig_fd);
        return 1;
    }

    ui::WidgetHost bg_host;
    bg_host.attach_layer_surface(bg_surface);
    ui::WidgetHost bar_host;
    bar_host.attach_layer_surface(bar_surface);

    desktop::AppRegistry app_registry;
    app_registry.load_defaults();
    if (have_boot_sc) {
        for (size_t i = 0; i < boot_sc.desktop_icon_overrides.size(); i++) {
            app_registry.apply_desktop_icon_override(boot_sc.desktop_icon_overrides[i].id.c_str(),
                                                     boot_sc.desktop_icon_overrides[i].enabled);
        }
    }

    desktop::LocalAuthBackend auth_backend;
    auth_backend.load_default(auth_file_path);
    ui::String current_user =
        (auth_backend.user_count() > 0 && auth_backend.user_at(0))
            ? auth_backend.user_at(0)->username
            : ui::String("brisa");

    ui::Vec<desktop::TaskbarAppSpec> known_apps;
    build_taskbar_specs(app_registry, ui::i18n().current_locale(), known_apps);

    desktop::PinStore pin_store;
    ui::String pins_path = default_pins_path();
    ui::String persist_pins_path = default_persistent_pins_path();
    bool loaded_pins = pin_store.load_file(pins_path.c_str());
    if (!loaded_pins && !persist_pins_path.empty()) {
        loaded_pins = pin_store.load_file(persist_pins_path.c_str());
        if (loaded_pins) {
            pin_store.save_file(pins_path.c_str());
        }
    }
    if (!loaded_pins) {
        const ui::Vec<desktop::AppDescriptor> &apps = app_registry.apps();
        for (size_t i = 0; i < apps.size(); i++) {
            if (!apps[i].no_display && apps[i].pinned) {
                pin_store.pin(apps[i].id.c_str());
            }
        }
    }
    auto save_pins_both = [&]() {
        pin_store.save_file(pins_path.c_str());
        if (!persist_pins_path.empty()) {
            ensure_parent_dir(persist_pins_path.c_str());
            pin_store.save_file(persist_pins_path.c_str());
        }
    };

    auto *desktop_view = new desktop::DesktopView();
    desktop_view->set_show_icons(show_icons);
    if (have_boot_sc && boot_sc.has_wallpaper_color) {
        desktop_view->wallpaper().set_solid_color(boot_sc.wallpaper_color);
    }
    desktop_view->wallpaper().set_mode(wp_mode);
    if (wallpaper_path && wp_mode != desktop::WallpaperMode::Solid) {
        if (!desktop_view->wallpaper().load_file(wallpaper_path)) {
            printf("[ERR] desktop-shell: failed to load wallpaper '%s', using default\n",
                   wallpaper_path);
            desktop_view->wallpaper().use_theme_default(init_theme);
        }
    } else {
        desktop_view->wallpaper().use_theme_default(init_theme);
    }
    populate_desktop_icons(*desktop_view, app_registry, ui::i18n().current_locale());

    auto *taskbar = new desktop::TaskbarView();
    taskbar->set_task_view_visible(true);
    if (have_boot_sc && boot_sc.has_use_24h) {
        taskbar->set_use_24h(boot_sc.use_24h);
        lock_client.set_use_24h(boot_sc.use_24h);
    }
    taskbar->set_known_apps(known_apps);
    {
        ui::Vec<ui::String> init_pins;
        for (size_t i = 0; i < pin_store.count(); i++) {
            init_pins.push_back(pin_store.at(i));
        }
        taskbar->set_pinned_ids(init_pins);
    }
    taskbar->sync_toplevels(shell.toplevels());

    /* Start menu widget hosted on an on-demand Top-layer surface above the taskbar. */
    ui::WidgetHost start_host;
    auto *start_view = new desktop::StartMenuView();
    start_view->set_username(current_user.c_str());
    start_host.set_root(start_view, true);
    ui::LayerSurface *start_surface = nullptr;
    bool start_close_queued = false;

    auto sync_start_apps = [&]() {
        const char *lang = ui::i18n().current_locale();
        const ui::Vec<desktop::AppDescriptor> &apps = app_registry.apps();
        ui::Vec<desktop::StartAppEntry> entries;
        for (size_t i = 0; i < apps.size(); i++) {
            if (apps[i].no_display) {
                continue;
            }
            desktop::StartAppEntry e;
            e.id = apps[i].id;
            e.label = apps[i].localized_name(lang);
            e.icon_name = apps[i].icon_name;
            e.exec_cmd = apps[i].format_exec();
            e.category = apps[i].category;
            e.pinned = pin_store.is_pinned(apps[i].id.c_str());
            entries.push_back(ui::move(e));
        }
        start_view->set_apps(entries);
    };
    sync_start_apps();

    auto close_start_menu = [&]() {
        if (!start_surface) {
            return;
        }
        start_host.attach_layer_surface(nullptr);
        app.destroy_layer_surface(start_surface);
        start_surface = nullptr;
        taskbar->set_start_open(false);
        app.flush();
        if (verbose) {
            printf("[OK] desktop-shell: start-menu closed\n");
            fflush(stdout);
        }
    };

    auto schedule_close_start = [&]() {
        if (!start_surface || start_close_queued) {
            return;
        }
        start_close_queued = true;
        app.loop().add_timer(0, 0, [&]() {
            start_close_queued = false;
            close_start_menu();
        });
    };

    auto open_start_menu = [&]() {
        if (start_surface) {
            return;
        }
        ui::LayerSurfaceOptions sopts;
        sopts.layer = ui::Layer::Top;
        sopts.anchor = ui::LAYER_ANCHOR_BOTTOM;
        sopts.width = desktop::StartMenuView::PANEL_W;
        sopts.height = desktop::StartMenuView::PANEL_H;
        sopts.margin_bottom = 8;
        sopts.exclusive_zone = 0;
        sopts.keyboard = ui::LayerKeyboard::Exclusive;
        sopts.ns = "brisa-start";
        sopts.transparent = true;

        start_surface = app.create_layer_surface(sopts);
        if (!start_surface) {
            return;
        }
        start_host.attach_layer_surface(start_surface);
        start_view->reset_state();
        start_surface->on_closed = [&]() { schedule_close_start(); };
        taskbar->set_start_open(true);
        app.flush();
        if (verbose) {
            printf("[OK] desktop-shell: start-menu open\n");
            fflush(stdout);
        }
    };

    auto toggle_start_menu = [&]() {
        if (start_surface) {
            close_start_menu();
        } else {
            open_start_menu();
        }
    };

    /* Alt+Tab window switcher overlay hosted on an on-demand Overlay-layer surface. */
    ui::WidgetHost alttab_host;
    auto *alttab_view = new desktop::AltTabView();
    alttab_host.set_root(alttab_view, true);
    ui::LayerSurface *alttab_surface = nullptr;
    bool alttab_close_queued = false;

    auto close_alt_tab = [&]() {
        if (!alttab_surface) {
            return;
        }
        alttab_host.attach_layer_surface(nullptr);
        app.destroy_layer_surface(alttab_surface);
        alttab_surface = nullptr;
        app.flush();
        if (verbose) {
            printf("[OK] desktop-shell: alt-tab closed\n");
            fflush(stdout);
        }
    };

    auto schedule_close_alt_tab = [&]() {
        if (!alttab_surface || alttab_close_queued) {
            return;
        }
        alttab_close_queued = true;
        app.loop().add_timer(0, 0, [&]() {
            alttab_close_queued = false;
            close_alt_tab();
        });
    };

    auto filter_active_toplevels = [&]() -> ui::Vec<desktop::ToplevelInfo> {
        uint32_t active_ws = workspaces.active_workspace_id();
        ui::Vec<desktop::ToplevelInfo> out;
        const ui::Vec<desktop::ToplevelInfo> &all = shell.toplevels();
        for (size_t i = 0; i < all.size(); i++) {
            uint32_t ws = all[i].workspace_id > 0 ? all[i].workspace_id : 1u;
            if (active_ws == 0 || ws == active_ws) {
                out.push_back(all[i]);
            }
        }
        return out;
    };

    auto open_alt_tab = [&](bool backwards) {
        ui::Vec<desktop::ToplevelInfo> active_tls = filter_active_toplevels();
        if (active_tls.empty()) {
            return;
        }
        alttab_view->begin_session(active_tls, &app_registry, backwards);
        ui::Size pref = alttab_view->preferred_panel_size();
        if (alttab_surface) {
            alttab_surface->set_size(pref.w, pref.h);
            alttab_surface->commit_config();
            alttab_host.invalidate_all();
            app.flush();
            return;
        }
        ui::LayerSurfaceOptions aopts;
        aopts.layer = ui::Layer::Overlay;
        aopts.anchor = 0;
        aopts.width = pref.w;
        aopts.height = pref.h;
        aopts.exclusive_zone = 0;
        aopts.keyboard = ui::LayerKeyboard::OnDemand;
        aopts.ns = "brisa-alttab";
        aopts.transparent = true;

        alttab_surface = app.create_layer_surface(aopts);
        if (!alttab_surface) {
            return;
        }
        alttab_host.attach_layer_surface(alttab_surface);
        alttab_surface->on_closed = [&]() { schedule_close_alt_tab(); };
        app.flush();
        if (verbose) {
            printf("[OK] desktop-shell: alt-tab open count=%zu\n", alttab_view->entry_count());
            fflush(stdout);
        }
    };

    alttab_view->on_commit = [&shell, &app, &schedule_close_alt_tab](uint32_t tid) {
        if (tid > 0) {
            shell.activate(tid);
            app.flush();
        }
        schedule_close_alt_tab();
    };
    alttab_view->on_cancel = [&]() { schedule_close_alt_tab(); };

    /* Snap Layouts flyout hosted on an on-demand Overlay-layer surface under Maximize button. */
    ui::WidgetHost snap_host;
    auto *snap_view = new desktop::SnapLayoutsView();
    snap_host.set_root(snap_view, true);
    ui::LayerSurface *snap_surface = nullptr;
    bool snap_close_queued = false;

    auto close_snap_layouts = [&]() {
        if (!snap_surface) {
            return;
        }
        snap_host.attach_layer_surface(nullptr);
        app.destroy_layer_surface(snap_surface);
        snap_surface = nullptr;
        app.flush();
        if (verbose) {
            printf("[OK] desktop-shell: snap-layouts closed\n");
            fflush(stdout);
        }
    };

    auto schedule_close_snap = [&]() {
        if (!snap_surface || snap_close_queued) {
            return;
        }
        snap_close_queued = true;
        app.loop().add_timer(0, 0, [&]() {
            snap_close_queued = false;
            close_snap_layouts();
        });
    };

    auto open_snap_layouts = [&](uint32_t tid, gfx::Rect btn_rect) {
        snap_view->set_target_toplevel(tid);
        int32_t out_w = bg_surface->width() > 0 ? bg_surface->width() : 800;
        int32_t out_h = bg_surface->height() > 0 ? bg_surface->height() : 600;
        int32_t mx = btn_rect.x + btn_rect.w - desktop::SnapLayoutsView::PANEL_W;
        if (mx < 8) mx = 8;
        if (mx + desktop::SnapLayoutsView::PANEL_W > out_w - 8) {
            mx = out_w - desktop::SnapLayoutsView::PANEL_W - 8;
        }
        int32_t my = btn_rect.y + btn_rect.h + 4;
        if (my < 4) my = 4;
        if (my + desktop::SnapLayoutsView::PANEL_H > out_h - desktop::TaskbarView::BAR_HEIGHT - 8) {
            my = out_h - desktop::TaskbarView::BAR_HEIGHT - desktop::SnapLayoutsView::PANEL_H - 8;
        }

        if (snap_surface) {
            snap_surface->set_margin(my, 0, 0, mx);
            snap_surface->commit_config();
            snap_host.invalidate_all();
            app.flush();
            return;
        }
        ui::LayerSurfaceOptions snopts;
        snopts.layer = ui::Layer::Overlay;
        snopts.anchor = ui::LAYER_ANCHOR_TOP | ui::LAYER_ANCHOR_LEFT;
        snopts.width = desktop::SnapLayoutsView::PANEL_W;
        snopts.height = desktop::SnapLayoutsView::PANEL_H;
        snopts.margin_top = my;
        snopts.margin_left = mx;
        snopts.exclusive_zone = 0;
        snopts.keyboard = ui::LayerKeyboard::OnDemand;
        snopts.ns = "brisa-snap-layouts";
        snopts.transparent = true;

        snap_surface = app.create_layer_surface(snopts);
        if (!snap_surface) {
            return;
        }
        snap_host.attach_layer_surface(snap_surface);
        snap_surface->on_closed = [&]() { schedule_close_snap(); };
        app.flush();
        if (verbose) {
            printf("[OK] desktop-shell: snap-layouts open toplevel=%u\n", tid);
            fflush(stdout);
        }
    };

    snap_view->on_select_zone = [&shell, &app](uint32_t tid, uint32_t zone) {
        shell.snap(tid, zone);
        app.flush();
    };
    snap_view->on_request_close = [&]() { schedule_close_snap(); };

    /* Notifications: Unix socket server, stacked toasts (Overlay), and Notification Center (Top). */
    desktop::NotificationStore notify_store;
    if (have_boot_sc && boot_sc.has_dnd) {
        notify_store.set_dnd(boot_sc.dnd);
    }
    desktop::NotifyServer notify_server;
    ui::String notify_sock = desktop::default_notify_socket_path();
    uint64_t notify_fd_watch = 0;
    uint64_t toast_timer_id = 0;

    ui::WidgetHost toast_host;
    auto *toast_view = new desktop::ToastPopupView();
    toast_host.set_root(toast_view, true);
    ui::LayerSurface *toast_surface = nullptr;

    ui::WidgetHost notif_host;
    auto *notif_view = new desktop::NotificationCenterView();
    notif_host.set_root(notif_view, true);
    ui::LayerSurface *notif_surface = nullptr;
    bool notif_close_queued = false;

    auto close_toast_surface = [&]() {
        if (!toast_surface) {
            return;
        }
        toast_host.attach_layer_surface(nullptr);
        app.destroy_layer_surface(toast_surface);
        toast_surface = nullptr;
        app.flush();
    };

    auto close_notif_center = [&]() {
        if (!notif_surface) {
            return;
        }
        notif_host.attach_layer_surface(nullptr);
        app.destroy_layer_surface(notif_surface);
        notif_surface = nullptr;
        taskbar->set_notifications_open(false);
        app.flush();
        if (verbose) {
            printf("[OK] desktop-shell: notification-center closed\n");
            fflush(stdout);
        }
    };

    auto schedule_close_notif = [&]() {
        if (!notif_surface || notif_close_queued) {
            return;
        }
        notif_close_queued = true;
        app.loop().add_timer(0, 0, [&]() {
            notif_close_queued = false;
            close_notif_center();
        });
    };

    auto open_notif_center = [&]() {
        if (notif_surface) {
            return;
        }
        close_start_menu();
        close_snap_layouts();
        notify_store.mark_all_read();
        notif_view->sync_store(notify_store);

        ui::LayerSurfaceOptions nopts;
        nopts.layer = ui::Layer::Top;
        nopts.anchor = ui::LAYER_ANCHOR_BOTTOM | ui::LAYER_ANCHOR_RIGHT;
        nopts.width = desktop::NotificationCenterView::PANEL_W;
        nopts.height = desktop::NotificationCenterView::PANEL_H;
        nopts.margin_bottom = 8;
        nopts.margin_right = 12;
        nopts.exclusive_zone = 0;
        nopts.keyboard = ui::LayerKeyboard::Exclusive;
        nopts.ns = "brisa-notifications";
        nopts.transparent = true;

        notif_surface = app.create_layer_surface(nopts);
        if (!notif_surface) {
            return;
        }
        notif_host.attach_layer_surface(notif_surface);
        notif_surface->on_closed = [&]() { schedule_close_notif(); };
        taskbar->set_notifications_open(true);
        app.flush();
        if (verbose) {
            printf("[OK] desktop-shell: notification-center open count=%zu\n", notify_store.count());
            fflush(stdout);
        }
    };

    auto toggle_notif_center = [&]() {
        if (notif_surface) {
            close_notif_center();
        } else {
            open_notif_center();
        }
    };

    auto sync_notifications = [&]() {
        taskbar->set_unread_notifications(notify_store.unread_count());
        toast_view->sync_store(notify_store);
        notif_view->sync_store(notify_store);

        if (toast_view->visible_count() == 0) {
            close_toast_surface();
        } else {
            ui::Size pref = toast_view->preferred_size();
            if (!toast_surface) {
                ui::LayerSurfaceOptions topts;
                topts.layer = ui::Layer::Overlay;
                topts.anchor = ui::LAYER_ANCHOR_BOTTOM | ui::LAYER_ANCHOR_RIGHT;
                topts.width = pref.w;
                topts.height = pref.h;
                topts.margin_bottom = 12;
                topts.margin_right = 12;
                topts.exclusive_zone = 0;
                topts.keyboard = ui::LayerKeyboard::None;
                topts.ns = "brisa-toast";
                topts.transparent = true;
                toast_surface = app.create_layer_surface(topts);
                if (toast_surface) {
                    toast_host.attach_layer_surface(toast_surface);
                    if (verbose) {
                        printf("[OK] desktop-shell: toast open count=%zu\n",
                               toast_view->visible_count());
                        fflush(stdout);
                    }
                }
            } else {
                toast_surface->set_size(pref.w, pref.h);
                toast_surface->commit_config();
                toast_host.invalidate_all();
            }
            app.flush();
        }

        if (toast_timer_id != 0) {
            app.loop().cancel_timer(toast_timer_id);
            toast_timer_id = 0;
        }
        uint64_t next_exp = notify_store.next_expire_ms();
        if (next_exp > 0) {
            uint64_t now = now_mono_ms();
            uint32_t delay = (next_exp > now) ? static_cast<uint32_t>(next_exp - now) : 1u;
            toast_timer_id = app.loop().add_timer(delay, 0, [&notify_store, &toast_timer_id]() {
                toast_timer_id = 0;
                notify_store.expire_due(now_mono_ms());
            });
        }
    };

    notify_store.on_changed = [&]() { sync_notifications(); };
    toast_view->on_dismiss_toast = [&notify_store](uint32_t id) {
        notify_store.dismiss_toast(id);
    };
    toast_view->on_click_toast = [&notify_store, &open_notif_center](uint32_t id) {
        notify_store.dismiss_toast(id);
        open_notif_center();
    };
    notif_view->on_toggle_dnd = [&notify_store](bool dnd) { notify_store.set_dnd(dnd); };
    notif_view->on_clear_all = [&notify_store]() { notify_store.clear_all(); };
    notif_view->on_remove_item = [&notify_store](uint32_t id) { notify_store.remove(id); };
    notif_view->on_request_close = [&]() { schedule_close_notif(); };

    if (notify_server.listen(notify_sock.c_str())) {
        notify_fd_watch =
            app.loop().add_fd(notify_server.fd(), POLLIN, [&notify_server, &notify_store](short) {
                notify_server.handle_readable(notify_store, now_mono_ms());
            });
    }

    /* Quick Settings flyout: volume, brightness, network, battery, dark mode. */
    desktop::SystemControls sys_ctrl;
    sys_ctrl.refresh_all();
    if (have_boot_sc && boot_sc.has_brightness) {
        sys_ctrl.set_brightness(boot_sc.brightness);
    }

    ui::WidgetHost qs_host;
    auto *qs_view = new desktop::QuickSettingsView();
    qs_host.set_root(qs_view, true);
    ui::LayerSurface *qs_surface = nullptr;
    bool qs_close_queued = false;

    auto sync_quick_settings = [&]() {
        taskbar->set_network_online(sys_ctrl.network().online);
        taskbar->set_volume_muted(sys_ctrl.volume_muted() || sys_ctrl.volume_percent() == 0);
        taskbar->set_battery_percent(sys_ctrl.battery().present ? sys_ctrl.battery().percent : -1);
        qs_view->sync_state(sys_ctrl, ui::active_theme_mode(), notify_store.dnd());
    };
    sync_quick_settings();

    auto close_quick_settings = [&]() {
        if (!qs_surface) {
            return;
        }
        qs_host.attach_layer_surface(nullptr);
        app.destroy_layer_surface(qs_surface);
        qs_surface = nullptr;
        taskbar->set_quick_settings_open(false);
        app.flush();
        if (verbose) {
            printf("[OK] desktop-shell: quick-settings closed\n");
            fflush(stdout);
        }
    };

    auto schedule_close_qs = [&]() {
        if (!qs_surface || qs_close_queued) {
            return;
        }
        qs_close_queued = true;
        app.loop().add_timer(0, 0, [&]() {
            qs_close_queued = false;
            close_quick_settings();
        });
    };

    auto open_quick_settings = [&]() {
        if (qs_surface) {
            return;
        }
        close_start_menu();
        close_snap_layouts();
        close_notif_center();
        sys_ctrl.refresh_all();
        sync_quick_settings();

        ui::LayerSurfaceOptions qopts;
        qopts.layer = ui::Layer::Top;
        qopts.anchor = ui::LAYER_ANCHOR_BOTTOM | ui::LAYER_ANCHOR_RIGHT;
        qopts.width = desktop::QuickSettingsView::PANEL_W;
        qopts.height = desktop::QuickSettingsView::PANEL_H;
        qopts.margin_bottom = 8;
        qopts.margin_right = 12;
        qopts.exclusive_zone = 0;
        qopts.keyboard = ui::LayerKeyboard::Exclusive;
        qopts.ns = "brisa-quick-settings";
        qopts.transparent = true;

        qs_surface = app.create_layer_surface(qopts);
        if (!qs_surface) {
            return;
        }
        qs_host.attach_layer_surface(qs_surface);
        qs_surface->on_closed = [&]() { schedule_close_qs(); };
        taskbar->set_quick_settings_open(true);
        app.flush();
        if (verbose) {
            printf("[OK] desktop-shell: quick-settings open net=%s vol=%d br=%d\n",
                   sys_ctrl.network().online ? "online" : "offline", sys_ctrl.volume_percent(),
                   sys_ctrl.brightness_percent());
            fflush(stdout);
        }
    };

    auto toggle_quick_settings = [&]() {
        if (qs_surface) {
            close_quick_settings();
        } else {
            open_quick_settings();
        }
    };

    /* Task View full-screen overlay for virtual desktops (10.10). */
    ui::WidgetHost tv_host;
    auto *tv_view = new desktop::TaskView();
    tv_host.set_root(tv_view, true);
    ui::LayerSurface *tv_surface = nullptr;
    bool tv_close_queued = false;

    auto close_task_view = [&]() {
        if (!tv_surface) {
            return;
        }
        tv_host.attach_layer_surface(nullptr);
        app.destroy_layer_surface(tv_surface);
        tv_surface = nullptr;
        taskbar->set_task_view_open(false);
        app.flush();
        if (verbose) {
            printf("[OK] desktop-shell: task-view closed\n");
            fflush(stdout);
        }
    };

    auto schedule_close_task_view = [&]() {
        if (!tv_surface || tv_close_queued) {
            return;
        }
        tv_close_queued = true;
        app.loop().add_timer(0, 0, [&]() {
            tv_close_queued = false;
            close_task_view();
        });
    };

    auto sync_windows_and_workspaces = [&]() {
        taskbar->sync_toplevels(filter_active_toplevels());
        tv_view->sync(workspaces.workspaces(), shell.toplevels(), &app_registry);
    };
    sync_windows_and_workspaces();

    auto open_task_view = [&]() {
        if (tv_surface) {
            return;
        }
        close_start_menu();
        close_alt_tab();
        close_snap_layouts();
        close_notif_center();
        close_quick_settings();
        tv_view->sync(workspaces.workspaces(), shell.toplevels(), &app_registry);

        ui::LayerSurfaceOptions tvopts;
        tvopts.layer = ui::Layer::Overlay;
        tvopts.anchor = ui::LAYER_ANCHOR_TOP | ui::LAYER_ANCHOR_BOTTOM | ui::LAYER_ANCHOR_LEFT |
                        ui::LAYER_ANCHOR_RIGHT;
        tvopts.exclusive_zone = -1;
        tvopts.keyboard = ui::LayerKeyboard::Exclusive;
        tvopts.ns = "brisa-task-view";
        tvopts.transparent = true;

        tv_surface = app.create_layer_surface(tvopts);
        if (!tv_surface) {
            return;
        }
        tv_host.attach_layer_surface(tv_surface);
        tv_surface->on_closed = [&]() { schedule_close_task_view(); };
        taskbar->set_task_view_open(true);
        app.flush();
        if (verbose) {
            printf("[OK] desktop-shell: task-view open workspaces=%zu windows=%zu\n",
                   workspaces.workspaces().size(), tv_view->window_card_count());
            fflush(stdout);
        }
    };

    auto toggle_task_view = [&]() {
        if (tv_surface) {
            close_task_view();
        } else {
            open_task_view();
        }
    };

    tv_view->on_activate_window = [&shell, &app](uint32_t tid) {
        shell.activate(tid);
        app.flush();
    };
    tv_view->on_close_window = [&shell, &app](uint32_t tid) {
        shell.close(tid);
        app.flush();
    };
    tv_view->on_move_window = [&shell, &app](uint32_t tid, uint32_t target_ws) {
        shell.move_to_workspace(tid, target_ws);
        app.flush();
    };
    tv_view->on_activate_workspace = [&workspaces, &app](uint32_t ws_id) {
        workspaces.activate(ws_id);
        app.flush();
    };
    tv_view->on_remove_workspace = [&workspaces, &app](uint32_t ws_id) {
        workspaces.remove(ws_id);
        app.flush();
    };
    tv_view->on_create_workspace = [&workspaces, &app]() {
        workspaces.create_workspace(nullptr);
        app.flush();
    };
    tv_view->on_request_close = [&]() { schedule_close_task_view(); };

    auto invalidate_all_surfaces = [&]() {
        bg_host.invalidate_all();
        bar_host.invalidate_all();
        start_host.invalidate_all();
        alttab_host.invalidate_all();
        snap_host.invalidate_all();
        toast_host.invalidate_all();
        notif_host.invalidate_all();
        tv_host.invalidate_all();
        sync_quick_settings();
        qs_host.invalidate_all();
    };

    auto apply_theme_all = [&](ui::ThemeMode mode) {
        ui::set_theme(mode);
        sys_ctrl.save_theme_mode(mode);
        if (mode == ui::ThemeMode::HighContrast) {
            const char *k[] = {"appearance.theme"};
            const char *v[] = {theme_name(mode)};
            update_user_settings_kv(k, v, 1);
        } else {
            const char *tname = theme_name(mode);
            const char *k[] = {"appearance.theme", "appearance.last_base_theme"};
            const char *v[] = {tname, tname};
            update_user_settings_kv(k, v, 2);
        }
        desktop_view->on_theme_changed(mode);
        lock_client.on_theme_changed(mode);
        invalidate_all_surfaces();
    };

    ui::String runtime_dir;
    {
        const char *rt = getenv("XDG_RUNTIME_DIR");
        runtime_dir = (rt && rt[0]) ? rt : "/tmp";
    }
    ui::String user_apps_dir;
    {
        const char *home = getenv("HOME");
        if (home && home[0]) {
            user_apps_dir = ui::String::format("%s/.local/share/apps", home);
        }
    }

    auto apply_live_changes = [&](uint32_t mask) {
        if (mask == desktop::LIVE_CHANGE_NONE) return;
        bool redraw = false;

        if (mask & desktop::LIVE_CHANGE_THEME) {
            ui::String tp = ui::String::format("%s/theme.conf", runtime_dir.c_str());
            ui::ThemeMode next_mode = ui::active_theme_mode();
            if (desktop::parse_theme_conf(tp.c_str(), &next_mode) &&
                next_mode != ui::active_theme_mode()) {
                ui::set_theme(next_mode);
                desktop_view->on_theme_changed(next_mode);
                lock_client.on_theme_changed(next_mode);
                redraw = true;
            }
        }

        if (mask & desktop::LIVE_CHANGE_WALLPAPER) {
            ui::String wp = ui::String::format("%s/wallpaper.conf", runtime_dir.c_str());
            desktop::WallpaperConfState wcs;
            if (desktop::parse_wallpaper_conf(wp.c_str(), &wcs)) {
                if (wcs.has_accent && wcs.accent.to_argb() != ui::active_theme().accent.to_argb()) {
                    ui::set_accent_color(wcs.accent);
                    redraw = true;
                }
                if (wcs.has_color &&
                    wcs.color.to_argb() != desktop_view->wallpaper().solid_color().to_argb()) {
                    desktop_view->wallpaper().set_solid_color(wcs.color);
                    redraw = true;
                }
                if (wcs.has_mode && wcs.mode != desktop_view->wallpaper().mode()) {
                    desktop_view->wallpaper().set_mode(wcs.mode);
                    redraw = true;
                }
                if (wcs.has_path) {
                    if (wcs.path.empty()) {
                        if (desktop_view->wallpaper().has_custom_file()) {
                            desktop_view->wallpaper().use_theme_default(ui::active_theme_mode());
                            redraw = true;
                        }
                    } else if (strcmp(wcs.path.c_str(),
                                      desktop_view->wallpaper().path().c_str()) != 0) {
                        if (!desktop_view->wallpaper().load_file(wcs.path.c_str())) {
                            desktop_view->wallpaper().use_theme_default(ui::active_theme_mode());
                        }
                        redraw = true;
                    }
                }
            }
        }

        if (mask & (desktop::LIVE_CHANGE_PINS | desktop::LIVE_CHANGE_APPS)) {
            if (mask & desktop::LIVE_CHANGE_APPS) {
                app_registry.load_defaults();
                ui::String sp = ui::String::format("%s/brisa-settings.conf", runtime_dir.c_str());
                desktop::BrisaSettingsConfState sc_apps;
                if (!desktop::parse_brisa_settings_conf(sp.c_str(), &sc_apps)) {
                    ui::String cfg_p = default_user_settings_path();
                    if (!cfg_p.empty()) {
                        desktop::parse_brisa_settings_conf(cfg_p.c_str(), &sc_apps);
                    }
                }
                for (size_t i = 0; i < sc_apps.desktop_icon_overrides.size(); i++) {
                    app_registry.apply_desktop_icon_override(
                        sc_apps.desktop_icon_overrides[i].id.c_str(),
                        sc_apps.desktop_icon_overrides[i].enabled);
                }
                build_taskbar_specs(app_registry, ui::i18n().current_locale(), known_apps);
                taskbar->set_known_apps(known_apps);
                populate_desktop_icons(*desktop_view, app_registry, ui::i18n().current_locale());
                sync_start_apps();
                redraw = true;
            }
            if (mask & desktop::LIVE_CHANGE_PINS) {
                desktop::PinStore next_pins;
                if (next_pins.load_file(pins_path.c_str())) {
                    pin_store = ui::move(next_pins);
                    if (!persist_pins_path.empty()) {
                        ensure_parent_dir(persist_pins_path.c_str());
                        pin_store.save_file(persist_pins_path.c_str());
                    }
                    ui::Vec<ui::String> pids;
                    for (size_t i = 0; i < pin_store.count(); i++) {
                        pids.push_back(pin_store.at(i));
                    }
                    taskbar->set_pinned_ids(pids);
                    sync_start_apps();
                    redraw = true;
                }
            }
        }

        if (mask & desktop::LIVE_CHANGE_DISPLAY) {
            sys_ctrl.refresh_brightness();
            sync_quick_settings();
            redraw = true;
        }

        if (mask & desktop::LIVE_CHANGE_SETTINGS) {
            ui::String sp = ui::String::format("%s/brisa-settings.conf", runtime_dir.c_str());
            desktop::BrisaSettingsConfState sc;
            if (desktop::parse_brisa_settings_conf(sp.c_str(), &sc)) {
                if (sc.has_theme && sc.theme != ui::active_theme_mode()) {
                    ui::set_theme(sc.theme);
                    desktop_view->on_theme_changed(sc.theme);
                    lock_client.on_theme_changed(sc.theme);
                    redraw = true;
                }
                if (sc.has_accent && ui::active_theme_mode() != ui::ThemeMode::HighContrast &&
                    sc.accent.to_argb() != ui::active_theme().accent.to_argb()) {
                    ui::set_accent_color(sc.accent);
                    redraw = true;
                }
                if (sc.has_lang && strcmp(sc.lang.c_str(), ui::i18n().current_locale()) != 0) {
                    ui::i18n().set_locale(sc.lang.c_str());
                    build_taskbar_specs(app_registry, ui::i18n().current_locale(), known_apps);
                    taskbar->set_known_apps(known_apps);
                    populate_desktop_icons(*desktop_view, app_registry,
                                           ui::i18n().current_locale());
                    sync_start_apps();
                    redraw = true;
                }
                if (sc.has_dnd && sc.dnd != notify_store.dnd()) {
                    notify_store.set_dnd(sc.dnd);
                    redraw = true;
                }
                if (sc.has_reduced_motion && sc.reduced_motion != ui::a11y().reduced_motion()) {
                    ui::a11y().set_reduced_motion(sc.reduced_motion);
                }
                if (sc.has_focus_ring &&
                    sc.focus_ring != ui::a11y().always_show_focus_ring()) {
                    ui::a11y().set_always_show_focus_ring(sc.focus_ring);
                    redraw = true;
                }
                if (sc.has_text_scale) {
                    int32_t cur_pct = static_cast<int32_t>(ui::a11y().text_scale() * 100.0f + 0.5f);
                    int32_t next_pct = static_cast<int32_t>(sc.text_scale * 100.0f + 0.5f);
                    if (cur_pct != next_pct) {
                        ui::a11y().set_text_scale(sc.text_scale);
                        redraw = true;
                    }
                }
                if (sc.has_use_24h && sc.use_24h != taskbar->use_24h()) {
                    taskbar->set_use_24h(sc.use_24h);
                    lock_client.set_use_24h(sc.use_24h);
                    redraw = true;
                }
                bool icons_changed = false;
                for (size_t i = 0; i < sc.desktop_icon_overrides.size(); i++) {
                    if (app_registry.apply_desktop_icon_override(
                            sc.desktop_icon_overrides[i].id.c_str(),
                            sc.desktop_icon_overrides[i].enabled)) {
                        icons_changed = true;
                    }
                }
                if (icons_changed) {
                    populate_desktop_icons(*desktop_view, app_registry,
                                           ui::i18n().current_locale());
                    redraw = true;
                }
            }
        }

        if (mask & desktop::LIVE_CHANGE_TIME) {
            tzset();
            time_t now = time(nullptr);
            taskbar->update_clock(now);
            lock_client.update_clock(now);
            redraw = true;
        }

        if (mask & desktop::LIVE_CHANGE_AUTH) {
            auth_backend.load_default(auth_file_path);
            if (auth_backend.user_count() > 0 && auth_backend.user_at(0)) {
                current_user = auth_backend.user_at(0)->username;
                start_view->set_username(current_user.c_str());
            }
        }

        if (redraw) {
            invalidate_all_surfaces();
            app.flush();
            if (verbose) {
                printf("[OK] desktop-shell: live-sync mask=0x%x\n", mask);
                fflush(stdout);
            }
        }
    };

    desktop::LiveConfigWatcher live_watcher;
    uint32_t live_fd_watch = 0;
    if (!user_apps_dir.empty()) {
        ui::String apps_marker = ui::String::format("%s/.keep", user_apps_dir.c_str());
        ensure_parent_dir(apps_marker.c_str());
    }
    if (live_watcher.open(runtime_dir.c_str(), auth_file_path,
                          user_apps_dir.empty() ? nullptr : user_apps_dir.c_str())) {
        live_fd_watch = app.loop().add_fd(
            live_watcher.fd(), POLLIN, [&live_watcher, &apply_live_changes](short) {
                uint32_t changed = live_watcher.drain_changed_mask();
                if (changed != desktop::LIVE_CHANGE_NONE) {
                    apply_live_changes(changed);
                }
            });
    }

    auto trigger_lock = [&](desktop::LockMode mode) {
        close_start_menu();
        close_alt_tab();
        close_snap_layouts();
        close_notif_center();
        close_quick_settings();
        close_task_view();
        if (lock_client.lock(app, auth_backend, mode, current_user.c_str())) {
            if (verbose) {
                printf("[OK] desktop-shell: session locked mode=%s\n",
                       mode == desktop::LockMode::Login ? "login" : "lock");
                fflush(stdout);
            }
        }
    };

    lock_client.on_unlocked = [&](const ui::String &user) {
        current_user = user;
        start_view->set_username(current_user.c_str());
        if (verbose) {
            printf("[OK] desktop-shell: session unlocked user=%s\n", current_user.c_str());
            fflush(stdout);
        }
    };
    lock_client.on_power_action = [verbose](desktop::PowerAction act) {
        bool ok = desktop::execute_power_action(act);
        if (verbose) {
            printf("[OK] desktop-shell: lock power action=%u ok=%d\n", static_cast<unsigned>(act),
                   ok ? 1 : 0);
            fflush(stdout);
        }
    };
    lock_client.on_request_theme = [&](ui::ThemeMode mode) { apply_theme_all(mode); };

    qs_view->on_toggle_network = [&]() {
        sys_ctrl.toggle_network();
        sync_quick_settings();
    };
    qs_view->on_request_theme = [&](ui::ThemeMode mode) { apply_theme_all(mode); };
    qs_view->on_toggle_dnd = [&](bool dnd) {
        notify_store.set_dnd(dnd);
        const char *k[] = {"notifications.dnd"};
        const char *v[] = {dnd ? "true" : "false"};
        update_user_settings_kv(k, v, 1);
        sync_quick_settings();
    };
    qs_view->on_brightness_changed = [&](int32_t pct) {
        sys_ctrl.set_brightness(pct);
        ui::String bstr = ui::String::format("%d", sys_ctrl.brightness_percent());
        const char *k[] = {"display.brightness"};
        const char *v[] = {bstr.c_str()};
        update_user_settings_kv(k, v, 1);
        sync_quick_settings();
    };
    qs_view->on_volume_changed = [&](int32_t pct) {
        sys_ctrl.set_volume(pct);
        sync_quick_settings();
    };
    qs_view->on_toggle_mute = [&](bool m) {
        sys_ctrl.set_volume_muted(m);
        sync_quick_settings();
    };
    qs_view->on_open_settings = [&]() {
        const desktop::AppDescriptor *st = app_registry.find_by_id("settings");
        if (st && access("/bin/settings", X_OK) == 0) {
            launch_command(st->format_exec().c_str(), verbose);
        }
    };
    qs_view->on_request_close = [&]() { schedule_close_qs(); };

    desktop_view->on_launch = [verbose](const desktop::DesktopItem &item) {
        launch_command(item.exec_cmd.c_str(), verbose);
    };
    desktop_view->on_desktop_clicked = [&]() {
        close_start_menu();
        close_alt_tab();
        close_snap_layouts();
        close_notif_center();
        close_quick_settings();
        close_task_view();
    };
    desktop_view->on_request_theme = [&](ui::ThemeMode mode) { apply_theme_all(mode); };

    taskbar->on_start_clicked = [&]() {
        close_notif_center();
        close_quick_settings();
        close_task_view();
        toggle_start_menu();
    };
    taskbar->on_task_view_clicked = [&]() { toggle_task_view(); };
    taskbar->on_quick_settings_clicked = [&]() { toggle_quick_settings(); };
    taskbar->on_notifications_clicked = [&]() {
        close_quick_settings();
        toggle_notif_center();
    };
    taskbar->on_launch_app = [verbose, &close_start_menu](const ui::String &cmd) {
        close_start_menu();
        launch_command(cmd.c_str(), verbose);
    };
    taskbar->on_activate_window = [&shell, &app, &close_start_menu](uint32_t id) {
        close_start_menu();
        shell.activate(id);
        app.flush();
    };
    taskbar->on_minimize_window = [&shell, &app](uint32_t id) {
        shell.set_minimized(id, true);
        app.flush();
    };
    taskbar->on_close_window = [&shell, &app](uint32_t id) {
        shell.close(id);
        app.flush();
    };
    taskbar->on_pin_changed = [&pin_store, save_pins_both, &sync_start_apps](const ui::String &app_key,
                                                                        bool pinned) {
        if (pinned) {
            pin_store.pin(app_key.c_str());
        } else {
            pin_store.unpin(app_key.c_str());
        }
        save_pins_both();
        sync_start_apps();
    };
    taskbar->on_show_desktop_clicked = [&shell, &app, &close_start_menu]() {
        close_start_menu();
        shell.set_show_desktop(!shell.show_desktop_active());
        app.flush();
    };

    start_view->on_launch_app = [verbose](const ui::String &cmd) {
        launch_command(cmd.c_str(), verbose);
    };
    start_view->on_toggle_pin = [&pin_store, save_pins_both, taskbar, &sync_start_apps](
                                    const ui::String &app_id, bool pinned) {
        if (pinned) {
            pin_store.pin(app_id.c_str());
        } else {
            pin_store.unpin(app_id.c_str());
        }
        save_pins_both();
        taskbar->set_pinned(app_id.c_str(), pinned);
        sync_start_apps();
    };
    start_view->on_power_action = [verbose, &app, &trigger_lock](desktop::PowerAction act) {
        if (act == desktop::PowerAction::Lock) {
            app.loop().add_timer(0, 0, [&trigger_lock]() {
                trigger_lock(desktop::LockMode::Lock);
            });
            return;
        }
        bool ok = desktop::execute_power_action(act);
        if (verbose) {
            printf("[OK] desktop-shell: power action=%u ok=%d\n", static_cast<unsigned>(act),
                   ok ? 1 : 0);
            fflush(stdout);
        }
    };
    start_view->on_request_close = [&]() { schedule_close_start(); };

    shell.on_toplevels_changed = [&]() { sync_windows_and_workspaces(); };
    workspaces.on_changed = [&]() {
        sync_windows_and_workspaces();
        if (verbose) {
            printf("[OK] desktop-shell: workspace changed active=%u count=%zu\n",
                   workspaces.active_workspace_id(), workspaces.workspaces().size());
            fflush(stdout);
        }
    };
    shell.on_snap_hover = [&](uint32_t tid, gfx::Rect btn_rect, bool active) {
        if (active && tid > 0) {
            close_start_menu();
            open_snap_layouts(tid, btn_rect);
        } else {
            close_snap_layouts();
        }
    };
    shell.on_hotkey = [&](uint32_t action, uint32_t) {
        switch (action) {
        case ZBRISA_SHELL_V1_HOTKEY_ACTION_START:
            close_alt_tab();
            toggle_start_menu();
            break;
        case ZBRISA_SHELL_V1_HOTKEY_ACTION_EXPLORER: {
            close_start_menu();
            close_alt_tab();
            const desktop::AppDescriptor *exp = app_registry.find_by_id("explorer");
            if (exp && access("/bin/explorer", X_OK) == 0) {
                launch_command(exp->format_exec().c_str(), verbose);
            } else {
                const desktop::AppDescriptor *term = app_registry.find_by_id("terminal");
                if (term) {
                    launch_command(term->format_exec().c_str(), verbose);
                }
            }
            if (verbose) {
                printf("[OK] desktop-shell: hotkey explorer\n");
                fflush(stdout);
            }
            break;
        }
        case ZBRISA_SHELL_V1_HOTKEY_ACTION_SHOW_DESKTOP:
            close_start_menu();
            close_alt_tab();
            if (verbose) {
                printf("[OK] desktop-shell: hotkey show-desktop\n");
                fflush(stdout);
            }
            break;
        case ZBRISA_SHELL_V1_HOTKEY_ACTION_LOCK:
            trigger_lock(desktop::LockMode::Lock);
            if (verbose) {
                printf("[OK] desktop-shell: hotkey lock\n");
                fflush(stdout);
            }
            break;
        case ZBRISA_SHELL_V1_HOTKEY_ACTION_ALT_TAB_NEXT:
            close_start_menu();
            if (!alttab_surface) {
                open_alt_tab(false);
            } else {
                alttab_view->step(1);
            }
            break;
        case ZBRISA_SHELL_V1_HOTKEY_ACTION_ALT_TAB_PREV:
            close_start_menu();
            if (!alttab_surface) {
                open_alt_tab(true);
            } else {
                alttab_view->step(-1);
            }
            break;
        case ZBRISA_SHELL_V1_HOTKEY_ACTION_ALT_TAB_COMMIT:
            if (alttab_surface) {
                uint32_t tid = alttab_view->selected_toplevel_id();
                close_alt_tab();
                if (tid > 0) {
                    shell.activate(tid);
                    app.flush();
                }
            }
            break;
        case ZBRISA_SHELL_V1_HOTKEY_ACTION_ALT_TAB_CANCEL:
            close_alt_tab();
            break;
        case ZBRISA_SHELL_V1_HOTKEY_ACTION_TASK_VIEW:
            toggle_task_view();
            break;
        case ZBRISA_SHELL_V1_HOTKEY_ACTION_WORKSPACE_PREV:
        case ZBRISA_SHELL_V1_HOTKEY_ACTION_WORKSPACE_NEXT:
        case ZBRISA_SHELL_V1_HOTKEY_ACTION_WORKSPACE_NEW:
        case ZBRISA_SHELL_V1_HOTKEY_ACTION_WORKSPACE_CLOSE:
            close_start_menu();
            close_alt_tab();
            break;
        default:
            break;
        }
    };

    bg_host.set_root(desktop_view, true);
    bar_host.set_root(taskbar, true);

    /* Demand-driven minute-aligned clock timer (~0% idle CPU: wakes once per minute). */
    app.loop().add_timer(ms_until_next_minute(), 60000u, [taskbar, &lock_client]() {
        time_t now = time(nullptr);
        taskbar->update_clock(now);
        lock_client.update_clock(now);
    });

    bool bg_ready = false;
    bool bar_ready = false;
    bool printed_ready = false;
    auto maybe_print_ready = [&]() {
        if (!printed_ready && bg_ready && bar_ready && bg_surface->configured() &&
            bar_surface->configured()) {
            printed_ready = true;
            printf("[READY] desktop-shell theme=%s lang=%s size=%dx%d taskbar=%dx%d scale=%u%% "
                   "icons=%s\n",
                   theme_name(ui::active_theme_mode()), ui::i18n().current_locale(),
                   bg_surface->width(), bg_surface->height(), bar_surface->width(),
                   bar_surface->height(), (bg_surface->scale_120() * 100u + 60u) / 120u,
                   desktop_view->show_icons() ? "on" : "off");
            fflush(stdout);
        }
    };

    bg_surface->on_frame = [&]() {
        bg_ready = true;
        maybe_print_ready();
    };
    bar_surface->on_frame = [&]() {
        bar_ready = true;
        maybe_print_ready();
    };
    bg_surface->on_closed = [&app]() { app.quit(0); };

    if (start_in_login) {
        trigger_lock(desktop::LockMode::Login);
    }

    if (verbose) {
        printf("[OK] desktop-shell: started (pid=%d)\n", static_cast<int>(getpid()));
        fflush(stdout);
    }

    int rc = app.run();

    if (toast_timer_id != 0) {
        app.loop().cancel_timer(toast_timer_id);
        toast_timer_id = 0;
    }
    if (live_fd_watch != 0) {
        app.loop().remove_fd(live_fd_watch);
        live_fd_watch = 0;
    }
    live_watcher.close();
    if (notify_fd_watch != 0) {
        app.loop().remove_fd(notify_fd_watch);
        notify_fd_watch = 0;
    }
    notify_server.close();
    close_task_view();
    close_quick_settings();
    close_toast_surface();
    close_notif_center();
    close_snap_layouts();
    close_alt_tab();
    close_start_menu();
    bar_host.attach_layer_surface(nullptr);
    bg_host.attach_layer_surface(nullptr);
    lock_client.reset();
    workspaces.reset();
    shell.reset();
    app.destroy_layer_surface(bar_surface);
    app.destroy_layer_surface(bg_surface);
    app.disconnect();
    if (sig_fd >= 0) {
        close(sig_fd);
    }
    reap_children();

    if (verbose) {
        printf("[OK] desktop-shell: exiting (rc=%d)\n", rc);
        fflush(stdout);
    }
    return rc;
}
