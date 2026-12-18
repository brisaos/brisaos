# Known and Resolved Bugs

Bugs discovered during BrisaOS development and testing.

## BUG-001: Missing command in `PATH` returned exit code 126 instead of 127 when a `PATH` directory returned `EACCES`/`ENOTDIR`

- **Found in:** Phase 3 (`3.4`), `tests/test_shell_exec.c` (`test_exec_external_status`) on WSL
- **Symptom:** Running a non-existent command (`definitely_missing_brisa_cmd`) returned `126` (`[ERR] Permission denied`) instead of `127` (`[ERR] Command not found`).
- **Cause:** `check_executable()` in `src/shell/exec.c` treated `stat()` failures with `EACCES` or `ENOTDIR` during `PATH` traversal as if the target binary existed without execute permissions. On WSL, `PATH` contains Windows directories where `stat()` can return `EACCES`.
- **Fix:** Only treat `S_ISDIR` or `access(..., X_OK)` failure after a successful `stat()` (or `EACCES` on an explicit `/`-containing path) as exit code `126`; skip inaccessible/non-directory `PATH` entries so missing commands return `127`.
- **Status:** Fixed (`3.4`)

## BUG-002: Non-interactive `sh script.sh` stopped on `SIGTTOU` after running a child command

- **Found in:** Phase 3 (`3.10`), `scripts/boot-test.sh` inside QEMU
- **Symptom:** Running `sh /tmp/s.sh world` from the interactive shell printed `script_arg:world`, then hung permanently before returning to the `brisa> ` prompt.
- **Cause:** `sh_exec_pipeline_ex()` in `src/shell/exec.c` checked `isatty(STDIN_FILENO)` to decide whether to call `tcsetpgrp()`. When `sh script.sh` ran non-interactively on a TTY, it did not run `setup_shell_signals()` (so `SIGTTOU` remained `SIG_DFL`), yet `sh_exec_pipeline_ex()` saw `isatty(STDIN_FILENO) == 1`, handed the TTY foreground process group to its child (`echo`), and then got stopped with `SIGTTOU` when calling `tcsetpgrp()` to reclaim the TTY.
- **Fix:** Pass an explicit `job_control` flag into `sh_exec_pipeline_ex()` enabled only when the shell is running interactively with `setup_shell_signals()` active.
- **Status:** Fixed (`3.10`)

## BUG-003: GCC 13 `-fanalyzer` on CI (`ubuntu-24.04`) failed in `src/shell/lineedit.c` (`lb_insert`)

- **Found in:** GitHub Actions CI (`ubuntu-24.04`, runs `45872169470`..`45875524483`) after Phase 3 (`3.9`)
- **Symptom:** `make check` failed with `[-Werror=analyzer-null-argument]` in `lb_insert()` (`memmove(lb->data + ...)`), even though GCC 15 locally in WSL passed.
- **Cause:** `sh_readline_fd()` ignored the return value of `lb_ensure(&lb, 64)` and `lb_ensure()` checked `needed <= lb->cap` without checking `lb->data != NULL`, allowing GCC 13's static analyzer to trace an unchecked OOM path with `lb.data == NULL` into `lb_insert()`.
- **Fix:** Check `lb_ensure(&lb, 64)` failure early in `sh_readline_fd()`, require `lb->data != NULL` in `lb_ensure()` fast path, and guard `!lb->data` in `lb_set()`, `lb_insert()`, and `lb_delete_range()`.
- **Status:** Fixed

## BUG-004: GCC 13 `-fanalyzer` on CI (`ubuntu-24.04`) reported `analyzer-file-leak` on `f != stdin` in `tail.c`

- **Found in:** GitHub Actions CI (`ubuntu-24.04`, run `45876608202`)
- **Symptom:** `make check` failed with `[-Werror=analyzer-file-leak]` at `if (f != stdin) fclose(f);` in `src/utils/tail.c`.
- **Cause:** Because musl defines `stdin` as an external symbol (`extern FILE *const stdin`), GCC 13 `-fanalyzer` did not prove `fopen(...) != stdin` and assumed the `fclose(f)` branch could be skipped.
- **Fix:** Replaced `f == stdin ? stdin : fopen(...)` / `if (f != stdin)` in `tail.c`, `head.c`, `grep.c`, and `wc.c` with explicit `stdin` vs `fopen(...)` + unconditional `fclose(f)` branches.
- **Status:** Fixed

## BUG-005: GCC 13 `-fanalyzer` on CI flagged `analyzer-malloc-leak` across `assert()` in `tests/test_shell_lineedit.c`

- **Found in:** GitHub Actions CI (`ubuntu-24.04`, run `45877288857`)
- **Symptom:** `make check` failed at `assert(line3 != NULL && strcmp(line3, "clear ") == 0);` reporting a leak of `saved_path` allocated via `strdup()` before the `assert()`.
- **Cause:** On musl (`assert()` invokes `__assert_fail()`), GCC 13's static analyzer traced the false branch of `assert()` before `free(saved_path)` was reached.
- **Fix:** Replaced heap `strdup()` in `tests/test_shell_lineedit.c` with a fixed stack buffer `saved_path[4096]`.
- **Status:** Fixed

## BUG-006: `scripts/boot-test.sh` timed out when `ttyS0`'s shell printed `brisa> ` before `init` logged `Started service 'ttyS0'`

- **Found in:** GitHub Actions CI (`ubuntu-24.04`, run `45867585405` in `3.1`) and locally in WSL (`task-493`)
- **Symptom:** `boot-test.sh` reported `[PASS] tty1..tty3 and ttyS0 services started` and then `[FAIL] timed out waiting for 'brisa> '`.
- **Cause:** Because `musl`-linked `/bin/sh` starts very quickly after `fork()`, the child `ttyS0` shell occasionally printed `brisa> ` before PID 1 logged `[INIT] Started service 'ttyS0'`. `wait_for "[INIT] Started service 'ttyS0'"` trimmed `BUF` past the match, consuming the already-printed `brisa> ` prompt and causing the subsequent `wait_for "brisa> "` to hang.
- **Fix:** Added `wait_for_pair()` in `scripts/boot-test.sh` to wait until both `[INIT] Started service 'ttyS0'` and `brisa> ` have appeared in either order and advance past whichever arrived last.
- **Status:** Fixed

## BUG-007: Interactive shell dropped non-ASCII (UTF-8) input such as `ñ`, `é` or `€`

- **Found in:** Phase 5 (`5.5`), `scripts/test-keymap.sh` inside QEMU
- **Symptom:** With the `es` keymap loaded, typing `echo ñé > /tmp/k` on tty1 wrote an empty line to `/tmp/k`: the redirection worked but the accented characters never reached the command line.
- **Cause:** `sh_readline_fd()` in `src/shell/lineedit.c` only inserted bytes in `0x20..0x7e`, so every byte of a multi-byte UTF-8 character was discarded. Cursor movement, Backspace and Delete also worked on single bytes, which would have split multi-byte characters.
- **Fix:** Accept bytes `>= 0x80`; Left/Right, Backspace and Delete move over a whole UTF-8 character (skipping continuation bytes), and `redraw_line()` counts characters instead of bytes when repositioning the cursor. Covered by `tests/test_shell_lineedit.c` and `scripts/test-keymap.sh`.
- **Status:** Fixed (`5.5`)

## BUG-008: `netctl up eth0` hung waiting for EOF because `dhcpc` inherited the accepted control socket

- **Found in:** Phase 6 (`6.6`), `scripts/boot-test.sh` inside QEMU
- **Symptom:** `netctl up eth0` printed `OK` and `netd` started `dhcpc`, which leased `10.0.2.15/24`, but `netctl up eth0` never exited back to the shell prompt.
- **Cause:** `handle_ctl_client()` in `src/net/netd.c` opened client connections with `accept()` (without `SOCK_CLOEXEC`) and called `refresh_interfaces()` → `start_dhcp()` → `fork()` + `execl("/sbin/dhcpc", ...)` while `cfd` was still open. Because `dhcpc` runs as a daemon, it kept the inherited `cfd` open across `exec`, preventing `netctl` from ever seeing EOF on the Unix socket.
- **Fix:** Accept control clients with `accept4(ctl_fd, NULL, NULL, SOCK_CLOEXEC)` so `cfd` closes automatically when `dhcpc` execs.
- **Status:** Fixed (`6.6`)

## BUG-009: Committing a cursor `wl_surface` before `wl_pointer.set_cursor` mapped it as a window and stranded keyboard focus

- **Found in:** Phase 8 (`8.11`), `tests/test_compositor.cpp` (`test_third_party_havoc_client`) running unmodified `havoc`
- **Symptom:** After `havoc` received `wl_pointer.enter` and committed its cursor `wl_surface` before calling `wl_pointer.set_cursor`, the compositor deactivated `havoc`'s `xdg_toplevel` and moved keyboard focus onto the cursor surface. Pressing `Alt+F4` then failed to send `xdg_toplevel.close` because `keyboard_focus_` pointed at the roleless cursor surface instead of `havoc`'s toplevel.
- **Cause:** `import_surface_buffer()` in `src/compositor/compositor.cpp` mapped any roleless `wl_surface` (legacy bare-surface compatibility for pre-XDG tests) and gave it keyboard focus. When `pointer_set_cursor()` subsequently marked the surface `is_cursor = true` and cleared `mapped`, it neither prevented roleless surfaces on XDG clients from mapping nor restored `keyboard_focus_`/`pointer_focus_`.
- **Fix:** In `import_surface_buffer()`, cache the SHM cursor sprite without mapping or stealing focus when a roleless `wl_surface` belongs to a client that already owns an `xdg_surface`; in `pointer_set_cursor()`, reject surfaces that already have an `xdg_surface` role (`WL_POINTER_ERROR_ROLE`) and restore keyboard/pointer focus if a legacy non-XDG surface was mapped before becoming a cursor.
- **Status:** Fixed (`8.11`)

## BUG-010: Closing an SSD window left its titlebar and 1 px border visible over the wallpaper

- **Found in:** Desktop session testing (apps launched from taskbar/shell and closed via titlebar `×` or `xdg_toplevel.close`)
- **Symptom:** After closing an SSD application (`ui-gallery`, `havoc`, etc.), the client content area was repainted with the desktop wallpaper, but the 32 px SSD titlebar (including the hovered red `×` close button) and the 1 px window border remained stranded on screen.
- **Cause:** Compliant clients destroy `xdg_toplevel` and `xdg_surface` before `wl_surface`. `on_xdg_toplevel_destroy()` and `on_xdg_surface_destroy()` in `src/compositor/xdg_wm.cpp` cleared `xdg_surface->toplevel` and `surface->xdg_surface` without calling `unmap_surface(surf)`. When `on_surface_resource_destroy()` subsequently ran `unmap_surface(surf)`, `has_ssd(surf)` returned `false` because the role pointers were already `nullptr`, so `window_frame_rect(surf)` only returned the client content rect and omitted the titlebar and 1 px border from damage.
- **Fix:** Call `unmap_surface(surf)` in `on_xdg_toplevel_destroy()` and `on_xdg_surface_destroy()` before clearing the role pointers, matching `on_xdg_popup_destroy()` and `on_layer_surface_destroy()`, so `window_frame_rect(surf)` includes the full SSD frame when queueing damage.
- **Status:** Fixed

## BUG-011: `gfxdemo` and `ui-gallery` screenshot references still contained pre-rename `"WinLinux"` strings

- **Found in:** Running `scripts/test-screenshots.sh` and `scripts/test-ui-gallery.sh` after commit `bd9f4d8` (`chore: rename the project from WinLinux to BrisaOS`)
- **Symptom:** The `gfxdemo_*.png` and `ui_gallery_*.png` reference comparisons failed (~0.32%–1.09% pixel diff) solely on the strings renamed from `"WinLinux"` to `"BrisaOS"` (`gfxdemo` taskbar badge/window title and `ui-gallery` titlebar, header, textbox sample text, and tree root label).
- **Cause:** Commit `bd9f4d8` updated the UI strings to `"BrisaOS"` without regenerating `tests/screenshots/*.png` via `make update-screenshots`.
- **Fix:** Regenerated and reviewed the screenshot reference PNGs with `make update-screenshots`.
- **Status:** Fixed

## BUG-012: bash 5.3 prompt `brisa> ` split by other console output

- **Found in:** Replacing the own shell with GNU bash (ADR 0019), `scripts/boot-test.sh`
- **Symptom:** The boot test timed out waiting for `brisa> ` on `ttyS0`: the serial log showed `br`, then `dhcpc`/`netd` messages, then `isa> `.
- **Cause:** Readline 8.3 (bundled with bash 5.3) draws the prompt and the edited line one character per `write()` on bash's unbuffered `stderr` (7 writes for `brisa> `). Messages that daemons and the kernel write to the same console could land between the characters.
- **Fix:** `scripts/patches/bash-stderr-linebuf.patch` makes bash's `stderr` line-buffered. Readline ends every redisplay with `fflush()`, so the prompt is one `write()` (checked by counting `syscw` in `/proc/<pid>/io` on a PTY).
- **Status:** Fixed

## BUG-013: Mouse cursor disappeared over `libui.a` windows on WSLg / standard Wayland compositors

- **Found in:** Host preview testing (`make run-app APP=settings` on WSLg/Weston)
- **Symptom:** Moving the mouse pointer over a `ui::App` window (`settings`, `explorer`, `ui-gallery`) hid the mouse cursor.
- **Cause:** `ui::App::on_pointer_enter()` in `src/ui/app.cpp` never called `wl_pointer_set_cursor()`. While BrisaOS's own compositor keeps a default arrow cursor until overridden, standard Wayland compositors (including Weston/WSLg) leave the pointer cursor hidden/undefined until the client attaches a cursor `wl_surface` in response to `wl_pointer.enter`.
- **Fix:** Lazily allocate a 24×24 premultiplied `WL_SHM_FORMAT_ARGB8888` arrow cursor `wl_surface` in `ui::App::ensure_default_cursor()`, bind it via `wl_pointer_set_cursor()` on `wl_pointer.enter`, and clean it up in `App::disconnect()`.
- **Status:** Fixed

## BUG-014: Partial repaints hide sibling/child controls when `PaintContext::push_clip()` returns `false`

- **Found in:** Hovering closed `ComboBox` controls inside `SettingCard` rows in Brisa Settings (`make run-app APP=settings`)
- **Symptom:** Moving the mouse pointer over a dropdown (`ComboBox`) inside a card triggered a partial damage repaint around the dropdown, causing the entire control to vanish into the card background.
- **Cause:** `PaintContext::push_clip()` in `src/ui/widget.cpp` pushed the old clip onto the stack, incremented `clip_depth_`, and overwrote `clip_logical_` and `canvas_.clip()` with an empty intersection *before* checking `!canvas_.clip().empty()`. Every caller skips `pop_clip()` when `push_clip()` returns `false`, so a disjoint sub-clip (such as a card's left-side text clip during a right-side control hover repaint) left the active logical and physical clips empty and skipped `paint_children(ctx)`.
- **Fix:** Check that both `clip_logical_.intersect(logical_rect)` and `canvas_.clip().intersect(to_phys_rect(logical_rect))` are non-empty before pushing onto the clip stack or mutating the active clip in `PaintContext::push_clip()`.
- **Status:** Fixed

## BUG-015: `scripts/test-explorer.sh` sends `F3` instead of `Ctrl+Shift+D` for split toggle

- **Found in:** Running `make test` during Brisa Notepad (11.4) verification with sibling `brisa-apps/explorer` (Stage 5) checked out
- **Symptom:** `scripts/test-explorer.sh` fails at step 3 (`AssertionError: F3 dual-to-single split toggle: expected >= 4000 changed pixels, got 0`).
- **Cause:** `brisa-apps/explorer` Stage 5.3 reassigned `F3` to Total Commander *View* and moved the dual/single split toggle to `Ctrl+Shift+D`, while `scripts/test-explorer.sh` on `main` still sends `f3`.
- **Fix:** Toggle the split with `Ctrl+Shift+D` and create the folder with `F7`, following the explorer's current key map.
- **Status:** Fixed ([#117](https://github.com/brisaos/brisaos/issues/117))

## BUG-016 to BUG-084: audit of `main` at `4968fb3`

- **Found in:** Code audit on 2026-12-15. `Reproduced` means the affected code was run on a Linux host (WSL), not in a booted image; `Code review` means it still has to be confirmed.
- **Status:** Open unless the entry says otherwise. Symptom, steps and affected code are in each linked issue.

| Bug | Issue | Component | Summary | Priority | Evidence | Status |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| BUG-016 | [#47](https://github.com/brisaos/brisaos/issues/47) | Core utilities | cp: copying a file onto itself truncates it to zero bytes | high | Reproduced | Open |
| BUG-017 | [#48](https://github.com/brisaos/brisaos/issues/48) | Core utilities | cp -r: copying a directory into itself recurses until the path limit | high | Reproduced | Open |
| BUG-018 | [#49](https://github.com/brisaos/brisaos/issues/49) | Core utilities | ln -f: destination is deleted even when the link cannot be created | high | Reproduced | Open |
| BUG-019 | [#50](https://github.com/brisaos/brisaos/issues/50) | Core utilities | cp/mv: trailing slash on a source directory gives the wrong destination | high | Reproduced | Open |
| BUG-020 | [#51](https://github.com/brisaos/brisaos/issues/51) | Core utilities | rm/cp/mv/du/ls: deep trees fail because of 1024-byte path buffers | medium | Reproduced | Open |
| BUG-021 | [#52](https://github.com/brisaos/brisaos/issues/52) | Core utilities | cp: hangs on a FIFO instead of rejecting it | medium | Reproduced | Open |
| BUG-022 | [#53](https://github.com/brisaos/brisaos/issues/53) | Core utilities | cp: a symlink given on the command line is copied as a link | low | Reproduced | Open |
| BUG-023 | [#54](https://github.com/brisaos/brisaos/issues/54) | Core utilities | mv: moving across filesystems does not preserve file metadata | medium | Reproduced | Open |
| BUG-024 | [#55](https://github.com/brisaos/brisaos/issues/55) | Core utilities | head, tail, wc, grep and ls exit 0 when writing to stdout fails | medium | Reproduced | Open |
| BUG-025 | [#56](https://github.com/brisaos/brisaos/issues/56) | Core utilities | cat, head, tail, wc and grep fail silently when given a directory | low | Reproduced | Open |
| BUG-026 | [#57](https://github.com/brisaos/brisaos/issues/57) | Core utilities | grep: -i is ignored when combined with -F | medium | Reproduced | Open |
| BUG-027 | [#58](https://github.com/brisaos/brisaos/issues/58) | Core utilities | tail: -n +N is treated as -n N, and huge counts fail silently | medium | Reproduced | Open |
| BUG-028 | [#59](https://github.com/brisaos/brisaos/issues/59) | Core utilities | mkdir -m: mode is filtered by the umask and an empty mode is accepted | low | Reproduced | Open |
| BUG-029 | [#60](https://github.com/brisaos/brisaos/issues/60) | Core utilities | ls -l: file types, special bits and symlink targets are missing | low | Reproduced | Open |
| BUG-030 | [#61](https://github.com/brisaos/brisaos/issues/61) | Core utilities | kill: out-of-range PIDs are truncated to 32 bits and signal another process | high | Reproduced | Open |
| BUG-031 | [#62](https://github.com/brisaos/brisaos/issues/62) | Core utilities | rm -rf . deletes the directory contents instead of refusing | medium | Reproduced | Open |
| BUG-032 | [#63](https://github.com/brisaos/brisaos/issues/63) | Core utilities | rmdir -p: repeated slashes cause a spurious failure | low | Reproduced | Fixed |
| BUG-033 | [#64](https://github.com/brisaos/brisaos/issues/64) | Core utilities | sleep: very large durations return immediately | low | Reproduced | Open |
| BUG-034 | [#65](https://github.com/brisaos/brisaos/issues/65) | Core utilities | du: hard-linked files are counted more than once | low | Reproduced | Open |
| BUG-035 | [#66](https://github.com/brisaos/brisaos/issues/66) | Core utilities | loadkeys: keymap path is truncated to 63 characters | low | Code review | Open |
| BUG-036 | [#67](https://github.com/brisaos/brisaos/issues/67) | Core utilities | df and init do not decode escaped mount points from /proc/mounts | low | Code review | Open |
| BUG-037 | [#68](https://github.com/brisaos/brisaos/issues/68) | Core utilities | mount/fstab: common options such as noatime are passed to the filesystem as data | medium | Reproduced | Open |
| BUG-038 | [#69](https://github.com/brisaos/brisaos/issues/69) | init | init: one malformed line in /etc/fstab prevents all mounts | high | Reproduced | Open |
| BUG-039 | [#70](https://github.com/brisaos/brisaos/issues/70) | init | init: fsck exit status 3 is treated as a failure | medium | Code review | Open |
| BUG-040 | [#71](https://github.com/brisaos/brisaos/issues/71) | init | init: invalid or excess service units are skipped without a message | medium | Code review | Open |
| BUG-041 | [#73](https://github.com/brisaos/brisaos/issues/73) | devd | devd: restarting the daemon mounts removable drives a second time | medium | Code review | Open |
| BUG-042 | [#74](https://github.com/brisaos/brisaos/issues/74) | devd | devd: change uevents are ignored, so media changes are not detected | medium | Code review | Open |
| BUG-043 | [#75](https://github.com/brisaos/brisaos/issues/75) | devd | devd: invalid lines in devd.rules are ignored without a message | low | Code review | Open |
| BUG-044 | [#76](https://github.com/brisaos/brisaos/issues/76) | Networking | netd: one idle client blocks the whole daemon | high | Reproduced | Open |
| BUG-045 | [#77](https://github.com/brisaos/brisaos/issues/77) | Networking | netd: dies with SIGPIPE when a client disconnects early | high | Reproduced | Fixed |
| BUG-046 | [#78](https://github.com/brisaos/brisaos/issues/78) | Networking | dhcpc: lease renewal reads an uninitialised struct | high | Code review | Open |
| BUG-047 | [#79](https://github.com/brisaos/brisaos/issues/79) | Networking | dhcpc: address stays configured after the lease expires | medium | Code review | Open |
| BUG-048 | [#80](https://github.com/brisaos/brisaos/issues/80) | Networking | dhcpc: applying a lease deletes other IPv4 addresses on the interface | low | Code review | Open |
| BUG-049 | [#81](https://github.com/brisaos/brisaos/issues/81) | Networking | Firewall: default policy drops ICMPv6, including neighbour discovery | medium | Code review | Open |
| BUG-050 | [#82](https://github.com/brisaos/brisaos/issues/82) | Networking | fwctl status: reports an inactive firewall when the query fails | medium | Code review | Open |
| BUG-051 | [#83](https://github.com/brisaos/brisaos/issues/83) | Networking | http: relative redirects are resolved incorrectly | high | Reproduced | Open |
| BUG-052 | [#84](https://github.com/brisaos/brisaos/issues/84) | Networking | http: URL parser mishandles queries, fragments and scheme case | medium | Reproduced | Open |
| BUG-053 | [#85](https://github.com/brisaos/brisaos/issues/85) | Networking | fetch: no timeouts, partial output files and a non-standard Host header | medium | Code review | Open |
| BUG-054 | [#86](https://github.com/brisaos/brisaos/issues/86) | Graphics/input | Touchpad: slow finger movement does not move the pointer | high | Reproduced | Open |
| BUG-055 | [#87](https://github.com/brisaos/brisaos/issues/87) | Graphics/input | Touchpad: a second finger makes the pointer jump | high | Reproduced | Open |
| BUG-056 | [#88](https://github.com/brisaos/brisaos/issues/88) | Graphics/input | Touchscreen: taps never produce a click | high | Reproduced | Open |
| BUG-057 | [#89](https://github.com/brisaos/brisaos/issues/89) | Graphics/input | Input: SYN_DROPPED is ignored, leaving keys stuck | medium | Reproduced | Open |
| BUG-058 | [#90](https://github.com/brisaos/brisaos/issues/90) | Graphics/input | Input: unplugging a keyboard with a key held leaves it pressed | medium | Code review | Open |
| BUG-059 | [#91](https://github.com/brisaos/brisaos/issues/91) | Graphics/input | Keymap: dead keys produce control characters and lose accents | low | Code review | Open |
| BUG-060 | [#92](https://github.com/brisaos/brisaos/issues/92) | Compositor | Show Desktop: only one window comes back when it is turned off | high | Reproduced | Fixed |
| BUG-061 | [#93](https://github.com/brisaos/brisaos/issues/93) | Compositor | Leaving fullscreen from a maximized window restores the wrong size | high | Reproduced | Fixed |
| BUG-062 | [#94](https://github.com/brisaos/brisaos/issues/94) | Compositor | Keyboard: NumLock has no effect in Wayland applications | medium | Code review | Open |
| BUG-063 | [#95](https://github.com/brisaos/brisaos/issues/95) | Compositor | Keyboard: Print, Pause, Menu and media keys are missing from the keymap | medium | Code review | Open |
| BUG-064 | [#96](https://github.com/brisaos/brisaos/issues/96) | Compositor | Keyboard: Right Alt does not work as Alt on the US layout | low | Code review | Open |
| BUG-065 | [#97](https://github.com/brisaos/brisaos/issues/97) | UI toolkit | UI: removing a widget leaves dangling pointers in WidgetHost | high | Reproduced | Fixed |
| BUG-066 | [#98](https://github.com/brisaos/brisaos/issues/98) | UI toolkit | UI: pointer capture survives closing a panel, so the next click goes to the wrong widget | high | Reproduced | Open |
| BUG-067 | [#99](https://github.com/brisaos/brisaos/issues/99) | UI toolkit | UI: keypad Enter does not activate most controls | medium | Reproduced | Open |
| BUG-068 | [#100](https://github.com/brisaos/brisaos/issues/100) | UI toolkit | UI: multiline TextBox does not scroll | medium | Code review | Open |
| BUG-069 | [#101](https://github.com/brisaos/brisaos/issues/101) | UI toolkit | UI: long drop-down lists and context menus cannot be scrolled | medium | Code review | Open |
| BUG-070 | [#102](https://github.com/brisaos/brisaos/issues/102) | UI toolkit | UI: TreeView does not scroll to the selected node | medium | Code review | Open |
| BUG-071 | [#103](https://github.com/brisaos/brisaos/issues/103) | Desktop shell | Desktop shell dies when a notification client disconnects early | high | Reproduced | Fixed |
| BUG-072 | [#104](https://github.com/brisaos/brisaos/issues/104) | Desktop shell | Desktop shell freezes while waiting for netd or a slow notification client | medium | Code review | Open |
| BUG-073 | [#105](https://github.com/brisaos/brisaos/issues/105) | Desktop shell | Notifications: visible critical notifications can be dropped from a full history | low | Code review | Open |
| BUG-074 | [#106](https://github.com/brisaos/brisaos/issues/106) | Desktop shell | notify-send: default socket path does not match the server | medium | Code review | Open |
| BUG-075 | [#107](https://github.com/brisaos/brisaos/issues/107) | Desktop shell | Quick Settings: brightness at 0% can turn the screen off | medium | Code review | Open |
| BUG-076 | [#108](https://github.com/brisaos/brisaos/issues/108) | Desktop shell | Quick Settings: network tile only controls the first interface | low | Code review | Open |
| BUG-077 | [#109](https://github.com/brisaos/brisaos/issues/109) | Desktop shell | Taskbar: any application whose ID contains "sh" gets the terminal icon | low | Code review | Open |
| BUG-078 | [#110](https://github.com/brisaos/brisaos/issues/110) | Desktop shell | Taskbar: with many applications the buttons run over the tray and clock | medium | Code review | Open |
| BUG-079 | [#112](https://github.com/brisaos/brisaos/issues/112) | Desktop shell | Taskbar: pinning an application without a .app file leaves a dead icon | low | Code review | Open |
| BUG-080 | [#113](https://github.com/brisaos/brisaos/issues/113) | Desktop shell | Start menu: some tiles of the pinned grid are unreachable by keyboard | medium | Code review | Open |
| BUG-081 | [#114](https://github.com/brisaos/brisaos/issues/114) | Desktop shell | Desktop shell: several controls cannot be used with the keyboard | medium | Code review | Open |
| BUG-082 | [#115](https://github.com/brisaos/brisaos/issues/115) | Desktop shell | Uninstalled user applications stay in the Start menu until restart | low | Code review | Open |
| BUG-083 | [#116](https://github.com/brisaos/brisaos/issues/116) | Desktop shell | Clock can be up to 59 seconds late after suspend or a time change | low | Code review | Open |
| BUG-084 | [#118](https://github.com/brisaos/brisaos/issues/118) | Networking | fwctl apply: replacing the rules is not atomic | low | Code review | Open |

## BUG-085: `make build-app` failed on a clean checkout because `libxkbcommon` was never built

- **Found in:** building the companion apps from fresh clones while preparing their repositories for public release
- **Symptom:** Without a previous full `make`, `make build-app APP=explorer` (and `make run-app`) stopped in `src/ui/app.cpp` with `fatal error: xkbcommon/xkbcommon.h: No such file or directory`.
- **Cause:** `ensure_client_deps()` in `scripts/run-app.sh` checked for `libxkbcommon.a` but did not run `scripts/build-havoc.sh`, the script that builds it. An already populated `build/` hid the problem.
- **Fix:** Run `scripts/build-havoc.sh` in `ensure_client_deps()` after the Wayland dependencies.
- **Status:** Fixed

## BUG-086: `scripts/test-hotplug.sh` timed out when a kernel message split the `devd` line it waits for

- **Found in:** GitHub Actions CI (run `49813334074`, first attempt); reproduced locally in 1 of a series of repeated runs
- **Symptom:** The test intermittently failed with `timed out waiting for '[OK] devd: Added /dev/input/event'`, although the USB mouse was detected.
- **Cause:** The kernel and `devd` write to the same serial console. The `hid-generic` message for the new mouse could land in the middle of the line, leaving `/dev/input/even` and `t3` on separate lines.
- **Fix:** Boot the test with `loglevel=4`, which keeps informational kernel messages off the console; errors and panics are still shown.
- **Status:** Fixed

## BUG-087: `scripts/test-compositor-service.sh` timed out when the shell prompt came before the `ttyS0` start message

- **Found in:** GitHub Actions CI (run `49813334074`, second and third attempts); reproduced locally in 1 of 25 runs with every CPU busy
- **Symptom:** The test intermittently failed with `timed out waiting for '[INIT] Started service 'compositor'' and 'brisa> '`, although the system booted normally.
- **Cause:** bash can print `brisa> ` before `init` logs `Started service 'ttyS0'`. The test waited for that message first, which discarded the earlier prompt, and then waited for another one that never came.
- **Fix:** Wait for the `compositor` message and the prompt in either order, and check the `ttyS0` message in the serial log.
- **Status:** Fixed
