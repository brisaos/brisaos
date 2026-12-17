# Core Utilities (`/bin`)

Per [ADR 0003](decisions/0003-c-library.md) and [ADR 0004](decisions/0004-core-utilities.md), BrisaOS provides its own minimal C core utilities under [`src/utils/`](../src/utils/), statically linked against `musl` and installed into `/bin/` inside the `initramfs`.

---

## Build and Static Analysis

- [`scripts/build-initramfs.sh`](../scripts/build-initramfs.sh) compiles every utility listed in `UTILS` and `SBIN_UTILS` with `musl-gcc -static -Wall -Wextra -Werror -O2` and installs it to `/bin/<name>` or `/sbin/<name>` (`0755`).
- [`Makefile`](../Makefile) includes `src/utils/*.c` in `C_SOURCES` so `make check` runs `musl-gcc -fanalyzer` across all utilities on every build and CI run.

---

## Utility Reference

### File and Directory Operations

| Utility | Source | Supported Flags / Behavior |
| :--- | :--- | :--- |
| `ls` | [`ls.c`](../src/utils/ls.c) | `ls [-a] [-l] [-1] [PATH...]`: sorted listing; directories end in `/`, `-l` prints mode/links/size |
| `cat` | [`cat.c`](../src/utils/cat.c) | `cat [-n] [FILE...]`: prints files or `stdin` (`-`), `-n` numbers output lines |
| `mkdir` | [`mkdir.c`](../src/utils/mkdir.c) | `mkdir [-p] [-m MODE] DIR...`: creates directories (`-p` creates parents) |
| `rmdir` | [`rmdir.c`](../src/utils/rmdir.c) | `rmdir [-p] DIR...`: removes empty directories (`-p` removes each empty parent once, even with repeated slashes) |
| `rm` | [`rm.c`](../src/utils/rm.c) | `rm [-r\|-R] [-f] PATH...`: removes files or recursive directory trees |
| `cp` | [`cp.c`](../src/utils/cp.c) | `cp [-r\|-R] [-f] SRC... DST`: copies files, symlinks, and directories |
| `mv` | [`mv.c`](../src/utils/mv.c) | `mv [-f] SRC... DST`: `rename()` with cross-filesystem copy+unlink fallback (`EXDEV`) |
| `touch` | [`touch.c`](../src/utils/touch.c) | `touch [-c] FILE...`: updates timestamps via `utimensat()` or creates empty files |
| `ln` | [`ln.c`](../src/utils/ln.c) | `ln [-s] [-f] TARGET... LINK`: creates hard links or symbolic links (`-s`) |
| `chmod` | [`chmod.c`](../src/utils/chmod.c) | `chmod OCTAL_MODE FILE...`: updates file permissions |

### Text Processing

| Utility | Source | Supported Flags / Behavior |
| :--- | :--- | :--- |
| `echo` | [`echo.c`](../src/utils/echo.c) | `echo [-n] [ARG...]`: prints arguments separated by spaces (`-n` omits newline) |
| `head` | [`head.c`](../src/utils/head.c) | `head [-n N] [FILE...]`: prints first `N` lines (default `10`) |
| `tail` | [`tail.c`](../src/utils/tail.c) | `tail [-n N] [FILE...]`: prints last `N` lines (default `10`) using a ring buffer |
| `grep` | [`grep.c`](../src/utils/grep.c) | `grep [-ivncqEF] PATTERN [FILE...]`: POSIX regex or fixed-string (`-F`) line matching |
| `wc` | [`wc.c`](../src/utils/wc.c) | `wc [-l] [-w] [-c] [FILE...]`: counts lines, words, and bytes |

### Process, Memory, Filesystem, and System Info

| Utility | Source | Supported Flags / Behavior |
| :--- | :--- | :--- |
| `ps` | [`ps.c`](../src/utils/ps.c) | Lists processes from `/proc/<pid>/stat` and `/proc/<pid>/cmdline` (`PID PPID STAT CMD`) |
| `kill` | [`kill.c`](../src/utils/kill.c) | `kill [-l \| -s SIG \| -SIG] PID...`: sends signals by number or name (default `SIGTERM`) |
| `free` | [`free.c`](../src/utils/free.c) | `free [-b\|-k\|-m\|-h]`: reports memory and swap usage from `/proc/meminfo` |
| `uptime` | [`uptime.c`](../src/utils/uptime.c) | Prints boot duration from `/proc/uptime` and load averages from `/proc/loadavg` |
| `df` | [`df.c`](../src/utils/df.c) | `df [-h] [-a] [PATH...]`: reports mounted filesystem usage from `/proc/mounts` and `statvfs()` |
| `du` | [`du.c`](../src/utils/du.c) | `du [-s] [-a] [-h] [PATH...]`: sums disk block usage recursively (`lstat()`) |
| `mount` | [`mount.c`](../src/utils/mount.c) | `mount` (lists `/proc/mounts`) or `mount [-t TYPE] [-o OPTS] [-rw] SRC TARGET` |
| `umount` | [`umount.c`](../src/utils/umount.c) | `umount [-f] [-l] TARGET...`: unmounts filesystems via `umount2()` |
| `dmesg` | [`dmesg.c`](../src/utils/dmesg.c) | `dmesg [-c] [-n LEVEL]`: reads/clears the kernel ring buffer via `klogctl()` |
| `uname` | [`uname.c`](../src/utils/uname.c) | `uname [-asnrvm]`: prints system/kernel identification via `uname()` |
| `date` | [`date.c`](../src/utils/date.c) | `date [-u] [+FORMAT]`: prints local time (zone from `/etc/localtime` or `TZ`) or UTC (`-u`) via `strftime()` |
| `sleep` | [`sleep.c`](../src/utils/sleep.c) | `sleep SECONDS`: sleeps (fractional seconds supported) via `nanosleep()` |
| `clear` | [`clear.c`](../src/utils/clear.c) | Clears the terminal (`\033[2J\033[H`) |
| `env` | [`env.c`](../src/utils/env.c) | `env [NAME=VALUE]... [COMMAND [ARG]...]`: prints the environment, or runs `COMMAND` with the added variables (`#!/usr/bin/env` scripts) |
| `reboot` (`/sbin`) | [`reboot.c`](../src/utils/reboot.c) | Asks `init` for a clean reboot (`SIGUSR2` to PID 1, see [`docs/07`](07-init-services.md#clean-shutdown-sequence)) |
| `poweroff` (`/sbin`) | [`poweroff.c`](../src/utils/poweroff.c) | Asks `init` for a clean poweroff (`SIGTERM` to PID 1) |

### Devices and Kernel Modules

| Utility | Source | Supported Flags / Behavior |
| :--- | :--- | :--- |
| `lsinput` | [`lsinput.c`](../src/utils/lsinput.c) | `lsinput [DIR]`: lists `/dev/input/event*` devices with type (keyboard, mouse, touchpad...), name and capabilities (see [`docs/10`](10-devices.md#input-devices)) |
| `loadkeys` | [`loadkeys.c`](../src/utils/loadkeys.c) | `loadkeys [-t] [NAME\|FILE]`, `loadkeys -d KEYCODE`: loads a console keyboard layout (default from `/etc/keymap`) or prints one key's entry (see [`docs/10`](10-devices.md#keyboard-layouts-text-console)) |
| `lsmod` | [`lsmod.c`](../src/utils/lsmod.c) | Lists loaded modules from `/proc/modules` (`Module Size Used by`) |
| `modprobe` (`/sbin`) | [`modprobe.c`](../src/utils/modprobe.c) | `modprobe [-q] [-n] [-v] [-d MODDIR] NAME\|ALIAS...`: loads modules and their dependencies (see [`docs/10`](10-devices.md#kernel-modules)) |

### Networking

| Utility | Source | Supported Flags / Behavior |
| :--- | :--- | :--- |
| `ip` | [`ip.c`](../src/utils/ip.c) | `ip link [show\|set]`, `ip addr [show\|add\|del\|flush]`, `ip route [show\|add\|replace\|del]` via `NETLINK_ROUTE` |
| `nslookup` | [`nslookup.c`](../src/utils/nslookup.c) | `nslookup HOST`: resolves hostnames via `musl`'s `getaddrinfo()` (`/etc/hosts` and `/etc/resolv.conf`) |
| `ping` | [`ping.c`](../src/utils/ping.c) | `ping [-c COUNT] [-W TIMEOUT] HOST`: sends ICMP Echo Requests via `SOCK_RAW` and reports RTT |
| `fetch` | [`fetch.c`](../src/utils/fetch.c) | `fetch [-k] [-C CAFILE] [-o FILE] URL`: minimal HTTP/1.1 & HTTPS (mbedTLS) client with redirects and chunked decoding |
| `netctl` | [`netctl.c`](../src/net/netctl.c) | `netctl [status \| up IFACE \| down IFACE \| renew IFACE]`: queries and controls the network manager (`/sbin/netd`) |
| `fwctl` (`/sbin`) | [`fwctl.c`](../src/net/fwctl.c) | `fwctl [apply \| flush \| status]`: configures default `nf_tables` (`inet filter`) firewall policy via `NETLINK_NETFILTER` |

### Graphics

| Utility | Source | Supported Flags / Behavior |
| :--- | :--- | :--- |
| `drmtest` | [`drmtest.c`](../src/gfx/drmtest.c) | `drmtest [-d DEV] [-l] [-m WxH[@HZ]] [-r WxH[@HZ]] [-c RRGGBB] [-f FRAMES] [-P sw\|hw\|auto] [-t SECONDS]`: direct DRM/KMS mode listing, resolution switching, solid-fill, cursor plane, and vblank-synced page-flip utility (see [`docs/12`](12-graphics.md)) |
| `inputtest` | [`inputtest.c`](../src/gfx/inputtest.c) | `inputtest [-k KEYMAP] [-n MAX_EVENTS] [-t TIMEOUT_MS]`: polls `/dev/input/event*` and prints normalized keyboard and pointer events (see [`docs/12`](12-graphics.md)) |
| `gfxdemo` | [`gfxdemo.cpp`](../src/gfx/gfxdemo.cpp) | `gfxdemo [-d DEV] [-m WxH[@HZ]] [-P auto\|sw\|hw] [-k KEYMAP] [-x X] [-y Y] [-t SECONDS] [-v]`: interactive vblank-synced graphics demo following the pointer (see [`docs/12`](12-graphics.md)) |

---

## Testing

- Host unit tests in [`tests/test_utils.c`](../tests/test_utils.c) verify file, text, process, and system utilities directly against the compiled `./build/<util>` binaries.
- Kernel/root-privileged utilities (`mount`, `umount`, `dmesg`) and live `/proc`/`/sys` interactions are verified inside QEMU by [`scripts/boot-test.sh`](../scripts/boot-test.sh).
