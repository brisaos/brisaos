# Desktop Shell (`/bin/desktop-shell`)

This document describes BrisaOS's Windows 11-inspired desktop shell (roadmap Phase 10, milestone `v0.11`). Implemented in C++17 under `src/desktop/` (namespace `desktop`) on top of the Phase 9 native UI toolkit ([`docs/14-ui-toolkit.md`](14-ui-toolkit.md)), `/bin/desktop-shell` connects to the Wayland compositor ([`docs/13-compositor.md`](13-compositor.md)) over `zwlr_layer_shell_v1`, `zbrisa_shell_v1`, `ext-foreign-toplevel-list-v1`, `ext-session-lock-v1`, and `ext-workspace-v1`, and runs as a supervised service under `/etc/services.d/desktop.conf`.

---

## Overview

| Component | Installed as / Output | Source | Purpose |
| :--- | :--- | :--- | :--- |
| Wallpaper renderer | linked into `/bin/desktop-shell` | [`src/desktop/wallpaper.hpp`](../src/desktop/wallpaper.hpp), [`wallpaper.cpp`](../src/desktop/wallpaper.cpp) | Loads PNG/JPEG/SVG (`brisa-bloom-{light,dark}.svg`) or procedural bloom fallback across 5 scaling modes with physical pixel caching |
| Desktop view | linked into `/bin/desktop-shell` | [`src/desktop/desktop_view.hpp`](../src/desktop/desktop_view.hpp), [`desktop_view.cpp`](../src/desktop/desktop_view.cpp) | Background layer widget: cached wallpaper, optional column-first `88×92` desktop icon grid, keyboard navigation, and right-click context menu |
| Shell protocol bridge | linked into `/bin/desktop-shell` | [`src/desktop/shell_client.hpp`](../src/desktop/shell_client.hpp), [`shell_client.cpp`](../src/desktop/shell_client.cpp) | Binds `zbrisa_shell_v1` and `ext-foreign-toplevel-list-v1` to track open windows (MRU sequence, state, workspace) and dispatch actions/hotkeys |
| Taskbar & pin store | linked into `/bin/desktop-shell` | [`src/desktop/taskbar.hpp`](../src/desktop/taskbar.hpp), [`taskbar.cpp`](../src/desktop/taskbar.cpp) | `48 px` bottom dock with Start, Task View, centered pinned/running app slots, system tray, minute-aligned clock, and Show Desktop strip |
| Start menu & power | linked into `/bin/desktop-shell` | [`src/desktop/start_menu.hpp`](../src/desktop/start_menu.hpp), [`start_menu.cpp`](../src/desktop/start_menu.cpp) | `520×488` Start panel with live search, 4-column pinned grid, All Apps list, context-menu pinning, and Lock/Sleep/Restart/Shut Down actions |
| App launcher registry | `/usr/share/apps/*.app` | [`src/desktop/app_registry.hpp`](../src/desktop/app_registry.hpp), [`app_registry.cpp`](../src/desktop/app_registry.cpp), [`share/apps/`](../share/apps/) | Scans INI-style `.app` descriptors for localized names, icons, MIME/extension associations, `%f`/`%u` expansion, and search |
| Alt+Tab switcher | linked into `/bin/desktop-shell` | [`src/desktop/alt_tab.hpp`](../src/desktop/alt_tab.hpp), [`alt_tab.cpp`](../src/desktop/alt_tab.cpp) | MRU-sorted window switcher overlay scoped to the active virtual desktop |
| Snap layouts flyout | linked into `/bin/desktop-shell` | [`src/desktop/snap_layouts.hpp`](../src/desktop/snap_layouts.hpp), [`snap_layouts.cpp`](../src/desktop/snap_layouts.cpp) | `280×148` overlay shown on Maximize button hover offering 4 snap templates (50/50, 67/33, thirds, quadrants) |
| Notification daemon & UI | linked into `/bin/desktop-shell` | [`src/desktop/notify_store.hpp`](../src/desktop/notify_store.hpp), [`notify_store.cpp`](../src/desktop/notify_store.cpp), [`notify_ui.hpp`](../src/desktop/notify_ui.hpp), [`notify_ui.cpp`](../src/desktop/notify_ui.cpp) | In-memory 64-entry history, non-blocking Unix socket server (`NotifyServer`), stacked bottom-right toast popups, and `360×468` Notification Center |
| Notification CLI | `/bin/notify-send` | [`src/utils/notify-send.c`](../src/utils/notify-send.c) | Static C command-line tool sending `NOTIFY` messages to `$XDG_RUNTIME_DIR/notify.sock` |
| System controls & Quick Settings | linked into `/bin/desktop-shell` | [`src/desktop/sys_controls.hpp`](../src/desktop/sys_controls.hpp), [`sys_controls.cpp`](../src/desktop/sys_controls.cpp), [`quick_settings.hpp`](../src/desktop/quick_settings.hpp), [`quick_settings.cpp`](../src/desktop/quick_settings.cpp) | `340×316` flyout for `netd` network toggle, Light/Dark/High Contrast themes, Do Not Disturb, brightness, volume/mute, and battery readout |
| Auth & Lock/Login screen | linked into `/bin/desktop-shell` | [`src/desktop/auth.hpp`](../src/desktop/auth.hpp), [`auth.cpp`](../src/desktop/auth.cpp), [`lock_screen.hpp`](../src/desktop/lock_screen.hpp), [`lock_screen.cpp`](../src/desktop/lock_screen.cpp) | `LocalAuthBackend` (constant-time SHA-256) and `SessionLockClient` (`ext-session-lock-v1`) hosting the full-screen Lock / Login UI |
| Virtual desktops & Task View | linked into `/bin/desktop-shell` | [`src/desktop/task_view.hpp`](../src/desktop/task_view.hpp), [`task_view.cpp`](../src/desktop/task_view.cpp) | `WorkspaceClient` (`ext-workspace-v1`) and full-screen `TaskView` overlay (`Win+Tab`) for switching, creating, closing, and moving windows |
| Shell entry point | `/bin/desktop-shell` | [`src/desktop/main.cpp`](../src/desktop/main.cpp) | Connects Wayland protocols, manages on-demand layer surfaces, spawns apps (`fork`/`exec`), reaps `SIGCHLD`, and runs the event loop |
| Service definition | `/etc/services.d/desktop.conf` | [`etc/services.d/desktop.conf`](../etc/services.d/desktop.conf) | Starts `/bin/desktop-shell` under `init` supervision (`after=compositor`, `condition=graphics`, `restart=always`) |

### Measured Footprint

- Static `/bin/desktop-shell` (built with `-std=c++17 -fno-exceptions -fno-rtti -nostdinc++` against `build/libui.a`, `libwayland-client`, `libxkbcommon`, FreeType, HarfBuzz, PlutoSVG/PlutoVG, libpng, libjpeg, zlib, and static `musl` with `-Wl,--gc-sections`): **~2.7 MiB** (2,826,288 bytes unstripped).
- Static `/bin/notify-send`: **~42 KiB** (43,296 bytes unstripped).
- Total `build/initramfs.cpio.gz` including kernel modules, Mesa GBM/GLES2, fonts, icons, wallpapers, locales, `.app` descriptors, `compositor`, `havoc`, `ui-gallery`, and `desktop-shell`: **~13.5 MiB** (14,176,642 bytes).

---

## Architecture & Wayland Surfaces

[`src/desktop/main.cpp`](../src/desktop/main.cpp) hosts every desktop element inside a single `ui::EventLoop` (`poll` + `timerfd` + `signalfd` + `wl_display`), creating persistent surfaces only for the background and taskbar while allocating flyouts and overlays **on demand** and destroying their `ui::LayerSurface` when closed so idle memory and CPU remain minimal:

| Surface | Layer | Anchor & Size | Exclusive Zone | Keyboard | Lifetime |
| :--- | :--- | :--- | :---: | :--- | :--- |
| `brisa-desktop` | `Background` | All edges (full output) | `-1` | `OnDemand` | Persistent |
| `brisa-taskbar` | `Top` | Bottom + Left + Right (`48 px` tall) | `48` | `OnDemand` | Persistent |
| `brisa-start` | `Top` | Bottom (`520×488`, `8 px` bottom margin) | `0` | `Exclusive` | On-demand |
| `brisa-quick-settings` | `Top` | Bottom + Right (`340×316`, `8×12 px` margin) | `0` | `Exclusive` | On-demand |
| `brisa-notifications` | `Top` | Bottom + Right (`360×468`, `8×12 px` margin) | `0` | `Exclusive` | On-demand |
| `brisa-toast` | `Overlay` | Bottom + Right (`340 px` wide × up to 3 × `84 px` cards) | `0` | `None` | On-demand |
| `brisa-alttab` | `Overlay` | Centered (up to 4 visible `148×112` cards) | `0` | `OnDemand` | On-demand |
| `brisa-snap-layouts` | `Overlay` | Top + Left (anchored beneath Maximize button, `280×148`) | `0` | `OnDemand` | On-demand |
| `brisa-task-view` | `Overlay` | All edges (full output) | `-1` | `Exclusive` | On-demand |
| Lock / Login surface | `ext-session-lock-v1` | Full output (`ext_session_lock_surface_v1`) | — | Exclusive lock | On-demand / `--login` |

### Wayland Protocols

1. **`zwlr_layer_shell_v1`:** anchors background, taskbar, flyouts, and overlays above/below normal `xdg_toplevel` windows and reserves the `48 px` bottom work area (`exclusive_zone = 48`).
2. **`zbrisa_shell_v1` ([`protocols/brisa-shell-v1.xml`](../protocols/brisa-shell-v1.xml), [ADR 0013](decisions/0013-client-protocol.md)):** streams `toplevel_state` (ID, title, `app_id`, `activated`/`minimized`/`maximized`/`fullscreen` flags, `output_id`, `workspace_id`), `toplevel_closed`, `hotkey`, `snap_hover`, and `show_desktop_changed` events, and accepts `activate_toplevel`, `set_minimized`, `set_maximized`, `close_toplevel`, `set_show_desktop`, `snap_toplevel`, and `move_toplevel_workspace` requests.
3. **`ext-foreign-toplevel-list-v1`:** bound alongside `zbrisa_shell_v1` to expose standard foreign toplevel identifiers (`wl-<id>-<gen>`), titles, and `app_id`s.
4. **`ext-session-lock-v1`:** locks all outputs atomically through `ext_session_lock_manager_v1` until the user authenticates and `unlock_and_destroy` is sent.
5. **`ext-workspace-v1` ([ADR 0018](decisions/0018-virtual-desktops.md)):** discovers the shared `ext_workspace_group_handle_v1` and individual `ext_workspace_handle_v1` desktops for creating, activating, and removing workspaces.

### Idle CPU & Process Lifecycle

- **Minute-aligned clock timer:** [`src/desktop/main.cpp`](../src/desktop/main.cpp) arms a `timerfd` for `ms_until_next_minute()` and repeats every `60,000 ms`, updating both `TaskbarView` and `SessionLockClient` without a 1 Hz polling wake.
- **Demand-driven toast expiration:** `sync_notifications()` arms a single one-shot timer for the earliest `expire_ms` across active toasts and cancels it when no timed toasts remain.
- **Child launching, signals & reaping:** `desktop-shell` ignores `SIGPIPE` at startup so abruptly disconnected socket peers cannot terminate the shell ([BUG-071](../BUGS.md)). Launching an app forks, clears blocked signals, restores `SIGPIPE` to `SIG_DFL`, starts a new session (`setsid()`), and runs `/bin/sh -c <cmd>`. `SIGCHLD` is monitored through `signalfd` so exited applications are reaped via `waitpid(-1, ..., WNOHANG)` with zero zombies.

---

## Desktop, Wallpaper & Icons (`wallpaper.hpp`, `desktop_view.hpp`)

[`src/desktop/wallpaper.hpp`](../src/desktop/wallpaper.hpp) and [`src/desktop/desktop_view.hpp`](../src/desktop/desktop_view.hpp) form the `Layer::Background` surface (`brisa-desktop`):

- **Wallpaper loading & modes:** `Wallpaper` accepts custom PNG, JPEG, or SVG files (`--wallpaper PATH`), or resolves theme defaults from `/usr/share/wallpapers/brisa-bloom-light.svg` and `brisa-bloom-dark.svg` (falling back to a procedural radial Fluent bloom gradient when SVG assets are absent, and solid `#000000` in High Contrast). Five scaling modes are supported (`--wallpaper-mode`): `fill` (default cover crop), `fit` (letterboxed), `stretch`, `center`, and `solid`.
- **Physical pixel cache:** `Wallpaper` pre-renders an opaque `phys_w × phys_h` image (`cache_img_`) and blits only the intersected dirty rectangle during partial repaints.
- **Desktop icon grid:** `DesktopView` displays `.app` entries marked `desktop_icon = true` in a column-first grid of `88×92` logical tiles (reserving `56 px` at the bottom above the taskbar). Single-clicking selects a tile, double-clicking or pressing `Enter`/`Space` launches it, arrow keys move selection, `Esc` clears selection, and right-clicking opens a `ui::ContextMenu` to show/hide icons, toggle Light/Dark themes, or quick-launch up to four desktop apps. Passing `--no-icons` hides the grid.

---

## Taskbar & Pinning (`taskbar.hpp`, `shell_client.hpp`)

[`src/desktop/taskbar.hpp`](../src/desktop/taskbar.hpp) implements the `48 px`-tall Windows 11-inspired bottom bar (`TaskbarView`):

- **Centered dock:** arranges `40×40` buttons (`4 px` gap) for **Start** (displaying the full-color `brisa-logo` PNG emblem), **Task View**, and merged pinned/running application slots (full-color `app-*` PNG icons at `24×24`, monochrome fallback glyphs at `20×20`) filtered to the active virtual desktop (`filter_active_toplevels()`).
- **Indicators & interactions:** running apps display a bottom pill indicator (`16 px` wide when active, `6 px` when inactive/minimized); clicking a pinned-only slot launches its app; clicking a running slot activates or minimizes its window; right-clicking opens a `ui::ContextMenu` with Open/Activate/Minimize, Close window, and Pin/Unpin actions.
- **System tray & Show Desktop:** the right side hosts clickable **Quick Settings** (network, volume/mute, and battery percentage icons when `/sys/class/power_supply` reports a battery), **Notification Center** bell (with unread badge count), `HH:MM` / `YYYY-MM-DD` clock, and a `10 px` far-right **Show Desktop** strip (`zbrisa_shell_v1.set_show_desktop`).
- **Pin persistence (`PinStore`):** stores pinned app IDs one per line in `$XDG_RUNTIME_DIR/desktop-pins.conf` (fallback `/tmp/brisa-pins.conf`). When the file does not yet exist, `PinStore` seeds initial pins from `.app` descriptors with `pinned = true`.

---

## Start Menu & App Launcher Registry (`start_menu.hpp`, `app_registry.hpp`)

### App Launcher Registry (`app_registry.hpp`)

[`src/desktop/app_registry.hpp`](../src/desktop/app_registry.hpp) scans INI-style `key = value` descriptors (`*.app`) sorted lexicographically from `/usr/share/apps` (falling back to `share/apps`) and `$HOME/.local/share/apps` (user files override system descriptors with the same `id`):

```ini
id = terminal
name = Terminal
name_es = Terminal
icon = app-terminal
exec = /bin/havoc /bin/sh
app_id = havoc
category = System
mime_types = application/x-shellscript
extensions = sh
pinned = true
desktop_icon = true
```

Shipped descriptors under [`share/apps/`](../share/apps/): `explorer.app`, `gfxdemo.app`, `settings.app`, `terminal.app`, and `ui-gallery.app`. `AppDescriptor::format_exec(file_path)` expands `%f`/`%u` placeholders with POSIX single-quote shell escaping, and `AppRegistry` exposes `find_by_id`, `find_by_app_id`, `find_for_mime`, `find_for_file`, and case-insensitive `search`.

### Start Menu (`start_menu.hpp`)

[`src/desktop/start_menu.hpp`](../src/desktop/start_menu.hpp) renders the centered `520×488` Start panel:

- **Search & modes:** focuses a top `ui::TextBox` on open, switching automatically from the 4-column **Pinned** grid (`86 px` tiles) to a scrollable alphabetical **All Apps** / filtered search list (`44 px` rows).
- **Keyboard & context menu:** `Up`/`Down`/`Left`/`Right` navigate tiles or rows, `Enter` launches the selected item, `Esc` dismisses the power popover or closes Start, and right-clicking any entry toggles its pin state in sync with `TaskbarView` and `PinStore`.
- **Footer & Power options:** displays the active username and a Power popover executing `execute_power_action(PowerAction)`:
  - `Lock` → opens `SessionLockClient` in `LockMode::Lock`
  - `Sleep` → writes `"mem\n"` to `/sys/power/state`
  - `Restart` → sends `SIGUSR2` to PID 1 (`init`)
  - `ShutDown` → sends `SIGUSR1` to PID 1 (`init`)

---

## Global Shortcuts, Alt+Tab & Window Snapping (`alt_tab.hpp`, `snap_layouts.hpp`)

### Global Keyboard Shortcuts

The compositor intercepts desktop-wide shortcuts in [`src/compositor/compositor.cpp`](../src/compositor/compositor.cpp) and [`src/compositor/xdg_wm.cpp`](../src/compositor/xdg_wm.cpp), executing window/workspace actions directly and broadcasting `zbrisa_shell_v1.hotkey` events to `desktop-shell`:

| Shortcut | Action |
| :--- | :--- |
| `Win` (tap) | Toggle Start menu |
| `Win+E` | Launch File Explorer (`/bin/explorer`, falling back to Terminal if absent) |
| `Win+D` | Toggle Show Desktop (minimize active desktop windows and restore them in their original stacking order) |
| `Win+L` | Lock session (`ext-session-lock-v1`) |
| `Win+Tab` | Toggle full-screen Task View overlay |
| `Win+Ctrl+Left` / `Win+Ctrl+Right` | Switch to previous / next virtual desktop |
| `Win+Ctrl+D` | Create a new virtual desktop |
| `Win+Ctrl+F4` | Close current virtual desktop (migrates its windows; retains at least 1) |
| `Alt+Tab` / `Alt+Shift+Tab` | Open and cycle `AltTabView` switcher; releasing `Alt` commits, `Esc` cancels |
| `Alt+F4` | Close focused toplevel window |
| `Win+Left` / `Win+Right` / `Win+Up` / `Win+Down` | Snap focused window (left/right half, quadrant/maximize, restore/minimize) |

### Alt+Tab Switcher (`alt_tab.hpp`)

[`src/desktop/alt_tab.hpp`](../src/desktop/alt_tab.hpp) populates `AltTabView` in MRU order (`ToplevelInfo::mru_seq`) filtered to the active workspace, displaying up to 4 `148×112` cards with app icon, title, and minimized indicator in a sliding viewport.

### Window Snapping & Snap Layouts (`snap_layouts.hpp`)

- **Edge & corner drag snapping ([`src/compositor/snap.hpp`](../src/compositor/snap.hpp)):** dragging a toplevel within `SNAP_EDGE_THRESHOLD` (`12 px`) of the left/right/top edges or `SNAP_CORNER_THRESHOLD` (`64 px`) of corners previews and snaps into `LeftHalf`, `RightHalf`, `TopLeft`, `TopRight`, `BottomLeft`, `BottomRight`, or `Maximize` within the `work_area` above the taskbar.
- **Snap Layouts flyout ([`src/desktop/snap_layouts.hpp`](../src/desktop/snap_layouts.hpp)):** hovering over a window's SSD Maximize button triggers `zbrisa_shell_v1.snap_hover`, opening `SnapLayoutsView` (`280×148`) with 4 visual templates (11 clickable zone tiles: `50/50`, `67/33`, `1/3 + 1/3 + 1/3`, and 4 quadrants). Clicking a tile sends `zbrisa_shell_v1.snap_toplevel(toplevel_id, zone)`, while `Esc` or leaving the flyout closes it.

---

## Notifications (`notify_store.hpp`, `notify_ui.hpp`, `notify-send`)

- **`NotificationStore` ([`src/desktop/notify_store.hpp`](../src/desktop/notify_store.hpp)):** keeps up to `64` notifications (`MAX_HISTORY`) with `Low`/`Normal`/`Critical` urgency, unread tracking, Do Not Disturb (`dnd` suppresses popups while retaining history), and `5000 ms` default auto-dismiss (`0` disables auto-dismiss).
- **`NotifyServer` & `/bin/notify-send`:** listens on a non-blocking `AF_UNIX` stream socket at `$XDG_RUNTIME_DIR/notify.sock` (mode `0600`, fallback `/tmp/brisa-notify.sock`), writing replies with `MSG_NOSIGNAL` so clients that disconnect early cannot trigger `SIGPIPE` ([BUG-071](../BUGS.md)), accepting line-oriented commands:
  - `NOTIFY <low|normal|critical> <timeout_ms> <app>\t<icon>\t<summary>\t<body>` → `OK <id>`
  - `CLOSE <id>` → `OK` / `ERR not_found`
  - `CLEAR` → `OK`
  - `COUNT` → `OK <total> <unread>`
  [`src/utils/notify-send.c`](../src/utils/notify-send.c) provides the CLI client (`notify-send [-u low|normal|critical] [-t MS] [-a APP] [-i ICON] [-s SOCKET] SUMMARY [BODY]`).
- **Toast & Center views ([`src/desktop/notify_ui.hpp`](../src/desktop/notify_ui.hpp)):** `ToastPopupView` stacks up to 3 `340×84` bottom-right cards (clicking dismisses and opens the Notification Center; clicking `×` dismisses the toast only). `NotificationCenterView` (`360×468`) provides a Do Not Disturb toggle, Clear All button, per-item close buttons, and wheel scrolling.

---

## Quick Settings & System Controls (`quick_settings.hpp`, `sys_controls.hpp`)

- **`QuickSettingsView` ([`src/desktop/quick_settings.hpp`](../src/desktop/quick_settings.hpp)):** `340×316` flyout containing a 2×2 grid of toggle tiles (**Network**, **Dark Mode**, **Do Not Disturb**, **High Contrast**), **Brightness** and **Volume** `ui::Slider` controls with mute toggle, a battery/AC status footer, and a Settings launcher button (`/bin/settings`).
- **`SystemControls` ([`src/desktop/sys_controls.hpp`](../src/desktop/sys_controls.hpp)):**
  - **Network:** sends `STATUS`, `UP <iface>`, and `DOWN <iface>` to `netd` over `/run/net/ctl` ([`docs/11-networking.md`](11-networking.md)).
  - **Battery:** scans `/sys/class/power_supply/*/type == "Battery"` for `capacity` (`0..100`) and `status`.
  - **Backlight:** reads and writes `/sys/class/backlight/*/brightness` scaled against `max_brightness`.
  - **Runtime persistence:** saves software brightness fallback, audio (`volume`, `muted`), and active theme mode (`light`/`dark`/`hc`) to `$XDG_RUNTIME_DIR/{display.conf,audio.conf,theme.conf}`.

---

## Login Screen, Lock Screen & Authentication (`auth.hpp`, `lock_screen.hpp`)

- **`AuthBackend` & `LocalAuthBackend` ([`src/desktop/auth.hpp`](../src/desktop/auth.hpp)):** reads `username:display_name:salt:sha256_hex` entries from `/etc/brisa-auth.conf` (or `--auth-file PATH`), verifying salted passwords (`salt:password`) with an inline SHA-256 implementation and constant-time comparison (`ct_str_eq`). When no auth file is present, it defaults to a single passwordless local account (`brisa` / `BrisaOS User`) until Phase 12 (`12.1`) introduces `/etc/shadow` and multi-user sessions.
- **`LockScreenView` & `SessionLockClient` ([`src/desktop/lock_screen.hpp`](../src/desktop/lock_screen.hpp)):** binds `ext_session_lock_manager_v1` to display a full-screen lock/login surface across `LockMode::Lock` and `LockMode::Login` (`--login`). The view renders the themed wallpaper, large `HH:MM` / `YYYY-MM-DD` clock, clickable multi-user switcher pills, a masked password `ui::TextBox`, Unlock/Sign In button, High Contrast toggle, and Restart/Shut Down power menu.

---

## Virtual Desktops & Task View (`task_view.hpp`, ADR 0018)

Per [ADR 0018](decisions/0018-virtual-desktops.md):

- **Compositor workspace state ([`src/compositor/workspace.cpp`](../src/compositor/workspace.cpp)):** manages up to 16 virtual desktops (minimum 1 always retained) over `ext-workspace-v1`. Each `xdg_toplevel` carries an integer `workspace_id` and is filtered in `is_surface_visible()` without allocating extra per-desktop framebuffers. Removing a workspace migrates its windows to an adjacent surviving desktop, and activating a window on another desktop switches to it automatically.
- **`WorkspaceClient` & `TaskView` ([`src/desktop/task_view.hpp`](../src/desktop/task_view.hpp)):** `TaskView` (`Win+Tab` or taskbar button) displays window cards (`180×118`) for the active desktop—each with Activate (card click), Close (`×`), and Move-to-next-desktop (`→`) actions—above a bottom desktop switcher strip (`152×76` cards plus `+ New desktop`). `TaskbarView` and `AltTabView` automatically scope their window lists to the active desktop.

---

## Running & Verification

### CLI Invocation

```bash
desktop-shell [--theme light|dark|hc] [--lang en|es] \
              [--wallpaper PATH] [--wallpaper-mode fill|fit|stretch|center|solid] \
              [--no-icons] [--login] [--auth-file PATH] [--wait-ms MS] [-v]
```

By default, `init` starts `/bin/desktop-shell` automatically via `/etc/services.d/desktop.conf` once `/bin/compositor` is ready (`--wait-ms 4000` polls for `$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY`).

### Automated Verification

- **Host C++ unit & protocol tests (`make unit-test` → [`tests/test_desktop.cpp`](../tests/test_desktop.cpp)):** runs 14 test suites against `comp::Compositor` + `HeadlessOutput`:
  - `test_wallpaper_modes_and_rendering`
  - `test_desktop_view_icons_and_interaction`
  - `test_layer_shell_protocol_and_work_area`
  - `test_pin_store_and_taskbar_view`
  - `test_foreign_toplevel_and_shell_protocol`
  - `test_start_menu_and_power_actions`
  - `test_app_registry`
  - `test_alt_tab_and_win_shortcuts`
  - `test_window_snapping_and_snap_layouts`
  - `test_notifications_and_center`
  - `test_quick_settings_and_system_controls`
  - `test_session_lock_and_auth`
  - `test_virtual_desktops_and_task_view`
  - `test_live_config_sync`
- **Live runtime reload (`src/desktop/live_sync.{hpp,cpp}`, [ADR 0020](decisions/0020-settings-live-sync.md)):** `LiveConfigWatcher` monitors `$XDG_RUNTIME_DIR` (`theme.conf`, `wallpaper.conf`, `desktop-pins.conf`, `display.conf`, `brisa-settings.conf`), `/etc/brisa-auth.conf`, and `$HOME/.local/share/apps` via non-blocking `inotify` attached to `ui::EventLoop::add_fd()`, applying changes immediately when written atomically by `/bin/settings`.
- **Headless QEMU integration test (`make screenshot-test` / `scripts/test-desktop.sh`):** boots BrisaOS with `virtio-gpu`, runs `/bin/compositor` and `/bin/desktop-shell`, captures QEMU `screendump`s to verify Light wallpaper + desktop icons + taskbar (`800×600`), Dark mode (`--no-icons`), Start menu open/close via click, `Escape`, and `Win` key tap, `notify-send` bottom-right toast (`340×84`), `Win+L` session lock / `Enter` unlock, and `Win+Tab` / `Win+Ctrl+D` / `Win+Ctrl+F4` virtual desktop creation and removal.
