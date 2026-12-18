#!/usr/bin/env bash
# Boots the system headless over the serial console, runs shell commands and
# checks their output. The full serial output is saved to build/boot-test.log.
# Exit status: 0 if every check passed; 1 on a failed check, a timeout, a
# kernel panic or QEMU exiting early.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LOG="$PROJECT_ROOT/build/boot-test.log"
BOOT_TIMEOUT=180   # seconds; generous because software emulation (no KVM) is slow
STEP_TIMEOUT=30    # seconds for each command after boot

: > "$LOG"
HTTP_DIR="$(mktemp -d)"
printf 'brisa_http_ok\n' > "$HTTP_DIR/hello.txt"
openssl req -x509 -newkey rsa:2048 -nodes -days 1 \
    -keyout "$HTTP_DIR/key.pem" -out "$HTTP_DIR/cert.pem" \
    -subj "/CN=10.0.2.2" -addext "subjectAltName=IP:10.0.2.2" 2>/dev/null
HTTP_PORT_FILE="$HTTP_DIR/ports"
python3 - "$HTTP_DIR" "$HTTP_PORT_FILE" "$HTTP_DIR/cert.pem" "$HTTP_DIR/key.pem" <<'EOF' &
import http.server, socketserver, ssl, sys, os, threading
os.chdir(sys.argv[1])
class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, format, *args):
        pass
httpd = socketserver.TCPServer(("127.0.0.1", 0), QuietHandler)
httpsd = socketserver.TCPServer(("127.0.0.1", 0), QuietHandler)
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.load_cert_chain(certfile=sys.argv[3], keyfile=sys.argv[4])
httpsd.socket = ctx.wrap_socket(httpsd.socket, server_side=True)
with open(sys.argv[2], "w") as f:
    f.write(f"{httpd.server_address[1]} {httpsd.server_address[1]}\n")
threading.Thread(target=httpd.serve_forever, daemon=True).start()
httpsd.serve_forever()
EOF
HTTP_PID=$!
for _ in $(seq 50); do
    [ -s "$HTTP_PORT_FILE" ] && break
    sleep 0.1
done
read -r HTTP_PORT HTTPS_PORT < "$HTTP_PORT_FILE"

coproc QEMU { exec bash "$PROJECT_ROOT/scripts/run-qemu.sh" serial 2>&1; }
VM_PID=$QEMU_PID
# Keep our own copies: bash unsets the coproc variables and descriptors when it exits.
exec {QOUT}<&"${QEMU[0]}" {QIN}>&"${QEMU[1]}"
cleanup() {
    [ -n "${VM_PID:-}" ] && kill "$VM_PID" 2>/dev/null || true
    [ -n "${HTTP_PID:-}" ] && kill "$HTTP_PID" 2>/dev/null || true
    rm -rf "$HTTP_DIR"
}
trap cleanup EXIT

BUF=""

fail() {
    echo "[FAIL] $1 (serial log: $LOG)"
    exit 1
}

# Reads QEMU output until it contains the fixed string $1, waiting at most $2
# seconds. Output up to and including the match is consumed.
wait_for() {
    local pattern=$1 deadline=$((SECONDS + $2)) chunk rc
    while [[ $BUF != *"$pattern"* ]]; do
        [[ $BUF == *"Kernel panic"* ]] && fail "kernel panic"
        (( SECONDS >= deadline )) && fail "timed out waiting for '$pattern'"
        chunk=""
        IFS= read -r -t 1 -N 4096 chunk <&"$QOUT"
        rc=$?
        BUF+=$chunk
        printf '%s' "$chunk" >> "$LOG"
        # rc 1 = end of output (QEMU exited); rc > 128 = read timeout, keep waiting.
        (( rc == 1 )) && [[ -z $chunk && $BUF != *"$pattern"* ]] && fail "QEMU exited while waiting for '$pattern'"
    done
    BUF=${BUF#*"$pattern"}
}

# Reads QEMU output until it contains both $1 and $2 in either order, then consumes
# through whichever matched last.
wait_for_pair() {
    local a=$1 b=$2 deadline=$((SECONDS + $3)) chunk rc
    while [[ $BUF != *"$a"* || $BUF != *"$b"* ]]; do
        [[ $BUF == *"Kernel panic"* ]] && fail "kernel panic"
        (( SECONDS >= deadline )) && fail "timed out waiting for '$a' and '$b'"
        chunk=""
        IFS= read -r -t 1 -N 4096 chunk <&"$QOUT"
        rc=$?
        BUF+=$chunk
        printf '%s' "$chunk" >> "$LOG"
        (( rc == 1 )) && [[ -z $chunk ]] && fail "QEMU exited while waiting for '$a' and '$b'"
    done
    local after_a=${BUF#*"$a"}
    local after_b=${BUF#*"$b"}
    if (( ${#after_a} < ${#after_b} )); then
        BUF=$after_a
    else
        BUF=$after_b
    fi
}

# Sends command $1 to the shell, checks its output contains $2, then waits for the next prompt.
check_command() {
    printf '%s\n' "$1" >&"$QIN"
    wait_for "$2" "$STEP_TIMEOUT"
    wait_for "brisa> " "$STEP_TIMEOUT"
    echo "[PASS] '$1' printed '$2'"
}

wait_for "Boot Successful" "$BOOT_TIMEOUT"
echo "[PASS] init started"
wait_for "[OK] Mounted proc on /proc" "$STEP_TIMEOUT"
echo "[PASS] /proc mounted"
wait_for "[INIT] Started service 'tty1'" "$STEP_TIMEOUT"
wait_for "[INIT] Started service 'tty2'" "$STEP_TIMEOUT"
wait_for "[INIT] Started service 'tty3'" "$STEP_TIMEOUT"
wait_for_pair "[INIT] Started service 'ttyS0'" "brisa> " "$STEP_TIMEOUT"
echo "[PASS] tty1..tty3 and ttyS0 services started"
echo "[PASS] shell prompt"

check_command "help" "These shell commands are defined internally"
check_command "echo \$BASH_VERSION" "5.3."
check_command "free" "Mem:"
check_command "uptime" "up "
check_command "mem" "mem: command not found"
check_command "ls /proc" "meminfo"
check_command "ls \"/proc\"" "meminfo"
check_command "cat '/proc/sys/kernel/hostname'" "brisa"
check_command "cat /proc/mounts" "/dev/pts devpts"
check_command "cat /proc/mounts" "/tmp tmpfs"
check_command "cat /proc/mounts" "/run tmpfs"
check_command "cat /proc/mounts" "/dev/shm tmpfs"
check_command "cat /proc/mounts" "/var/tmp tmpfs"
check_command "ls /dev" "stdin"
check_command "cat /proc/sys/kernel/hostname" "brisa"
check_command "/bin/echo hi" "hi"
check_command "echo hi" "hi"
check_command "echo \$?" "0"
check_command "nonexistent_cmd_xyz" "nonexistent_cmd_xyz: command not found"
check_command "echo \$?" "127"
check_command "export TEST_VAR=brisa_ok" ""
check_command "echo \$TEST_VAR" "brisa_ok"
check_command "echo '\${TEST_VAR}'" "\${TEST_VAR}"
check_command "echo \"\${TEST_VAR}_2\"" "brisa_ok_2"
check_command "env" "TEST_VAR=brisa_ok"
check_command "env BRISA_E=env_\$((2 + 3)) sh -c 'echo got_\$BRISA_E'" "got_env_5"
check_command "unset TEST_VAR" ""
check_command "echo \"after:\$TEST_VAR:\"" "after::"
check_command "cat /proc/meminfo | grep Mem > /tmp/m" ""
check_command "cat /tmp/m" "MemTotal:"
check_command "echo pipe_append >> /tmp/m" ""
check_command "cat /tmp/m" "pipe_append"
check_command "cat < /etc/hostname" "brisa"
check_command "nonexistent_cmd_xyz 2> /tmp/err" ""
check_command "cat /tmp/err" "nonexistent_cmd_xyz: command not found"
check_command "cd /tmp && pwd" "/tmp"
check_command "cd - && pwd" "/"
check_command "echo first; nonexistent_cmd_xyz && echo NO || echo FALLBACK" "FALLBACK"
check_command "history" "FALLBACK"
check_command "sleep 1 &" "[1]"
check_command "echo bg_ok" "bg_ok"

printf 'sleep 30\n' >&"$QIN"
sleep 0.5
printf '\003' >&"$QIN"
wait_for "brisa> " "$STEP_TIMEOUT"
echo "[PASS] Ctrl+C interrupted foreground sleep"
check_command "echo \$?" "130"
check_command "echo after_sigint" "after_sigint"

check_command "echo hist_nav_1" "hist_nav_1"
check_command "echo hist_nav_2" "hist_nav_2"
printf '\x1b[A\x1b[A\r' >&"$QIN"
wait_for "hist_nav_1" "$STEP_TIMEOUT"
wait_for "brisa> " "$STEP_TIMEOUT"
echo "[PASS] Up-arrow history navigation"

printf 'echo abc\x1b[D\x1b[DX\r' >&"$QIN"
wait_for "aXbc" "$STEP_TIMEOUT"
wait_for "brisa> " "$STEP_TIMEOUT"
echo "[PASS] Left-arrow line editing"

printf 'ec\thi_tab\r' >&"$QIN"
wait_for "hi_tab" "$STEP_TIMEOUT"
wait_for "brisa> " "$STEP_TIMEOUT"
echo "[PASS] Tab completion for commands"

printf 'cat /etc/hostn\t\r' >&"$QIN"
wait_for "brisa" "$STEP_TIMEOUT"
wait_for "brisa> " "$STEP_TIMEOUT"
echo "[PASS] Tab completion for paths"

check_command "echo 'echo script_arg:\$1' > /tmp/s.sh && sh /tmp/s.sh world" "script_arg:world"
check_command "echo '#!/bin/sh' > /tmp/sb.sh && echo 'echo shebang_ok:\$1' >> /tmp/sb.sh && chmod 755 /tmp/sb.sh && /tmp/sb.sh win" "shebang_ok:win"
check_command "sh -c 'echo dash_c_ok'" "dash_c_ok"
check_command "if [ -d /proc ]; then r=ok; else r=bad; fi; echo if_\$r" "if_ok"
check_command "for i in 1 2 3; do printf 'n%s' \$i; done; echo" "n1n2n3"
check_command "n=0; while [ \$n -lt 3 ]; do n=\$((n + 1)); done; echo while:\$n" "while:3"
check_command "case brisa in br*) r=matched;; *) r=none;; esac; echo case_\$r" "case_matched"
check_command "greet() { echo hello_\$1; }; greet fn" "hello_fn"
check_command "echo subst:\$(uname -s)" "subst:Linux"
check_command "echo /etc/host*" "/etc/hostname /etc/hosts"
check_command "[ -L /bin/sh ] && [ /bin/sh -ef /bin/bash ] && echo sh_is_bash_\$((6 * 7))" "sh_is_bash_42"
check_command "cat /usr/share/licenses/bash/COPYING | head -n 1" "GNU GENERAL PUBLIC LICENSE"
check_command "ls /sbin" "poweroff"
check_command "ls /sbin" "reboot"
check_command "/bin/ls /proc" "meminfo"
check_command "/bin/cat /etc/hostname" "brisa"
check_command "/usr/bin/echo fhs_merged_usr_ok" "fhs_merged_usr_ok"
check_command "ls /var" "log/"
check_command "ls /var/log" "init.log"
check_command "ls /var/log" "kern.log"
check_command "cat /var/log/init.log" "[INIT]"
check_command "ls /usr" "bin"
check_command "mkdir -p /tmp/utest && touch /tmp/utest/f1 && cp /tmp/utest/f1 /tmp/utest/f2 && mv /tmp/utest/f2 /tmp/utest/f3 && ln -s /tmp/utest/f3 /tmp/utest/lnk && ls /tmp/utest" "lnk"
check_command "echo a > /tmp/utest/t && echo b >> /tmp/utest/t && head -n 1 /tmp/utest/t && tail -n 1 /tmp/utest/t && wc -l /tmp/utest/t" "2 /tmp/utest/t"
check_command "du -s /tmp/utest && rm -rf /tmp/utest && mkdir /tmp/utest2 && rmdir /tmp/utest2 && echo clean_ok" "clean_ok"
check_command "(cd /tmp && mkdir -p parent/child && rmdir -p parent//child; echo rmdir_\$?)" "rmdir_0"
check_command "free" "Mem:"
check_command "cat /proc/swaps" "/dev/zram0"
check_command "df" "/tmp"
check_command "ps" "/init"
check_command "dmesg | grep INIT | head -n 1" "[INIT]"
check_command "uname -s" "Linux"
check_command "date +%Y" "20"
check_command "mkdir /tmp/mnt_t && mount -t tmpfs tmpfs /tmp/mnt_t && mount | grep mnt_t" "/tmp/mnt_t"
check_command "umount /tmp/mnt_t && rmdir /tmp/mnt_t && echo umount_ok" "umount_ok"
check_command "ls /run" "tty1.pid"
check_command "ls /run" "tty2.pid"
check_command "ls /run" "tty3.pid"
check_command "ls /run" "ttyS0.pid"
check_command "ls /run" "devd.pid"
check_command "ps" "/sbin/devd"
check_command "ls /run" "netd.pid"
check_command "ps" "/sbin/netd"
check_command "ip link show lo" "LOOPBACK,UP"
check_command "ip addr show lo" "127.0.0.1/8"
check_command "ip link show eth0" "UP"
check_command "cat /run/dhcp-eth0.lease 2>/dev/null || sleep 2 && cat /run/dhcp-eth0.lease" "ip=10.0.2."
check_command "ip addr show eth0" "10.0.2.15/24"
check_command "ip route show" "default via 10.0.2.2 dev eth0"
check_command "cat /etc/resolv.conf" "nameserver 10.0.2.3"
check_command "nslookup localhost" "127.0.0.1"
check_command "nslookup 10.0.2.2" "10.0.2.2"
check_command "ping -c 1 127.0.0.1" "1 packets received"
check_command "ping -c 1 10.0.2.2" "1 packets received"
check_command "fetch -o /tmp/hello.txt http://10.0.2.2:$HTTP_PORT/hello.txt && cat /tmp/hello.txt" "brisa_http_ok"
check_command "fetch -o /tmp/ca.pem http://10.0.2.2:$HTTP_PORT/cert.pem && fetch -C /tmp/ca.pem -o /tmp/https.txt https://10.0.2.2:$HTTPS_PORT/hello.txt && cat /tmp/https.txt" "brisa_http_ok"
check_command "fetch -o /tmp/bad.txt https://10.0.2.2:$HTTPS_PORT/hello.txt || echo tls_verify_rejected" "tls_verify_rejected"
check_command "netctl status" "connectivity=online"
check_command '(set -- $(grep "^SigIgn:" /proc/$(cat /run/netd.pid)/status); echo sigpipe_$(( (16#$2 & 0x1000) != 0 )))' "sigpipe_1"
check_command "cat /run/net/eth0" "state=online"
check_command "netctl down eth0 && netctl status" "connectivity=offline"
check_command "netctl up eth0 && sleep 2 && netctl status" "connectivity=online"
check_command "fwctl status" "policy=drop"
check_command "fwctl status" "iifname lo accept"
check_command "ip addr add 10.0.2.99/24 dev eth0 && ip addr show eth0" "10.0.2.99/24"
check_command "ip addr del 10.0.2.99/24 dev eth0 && ip addr show eth0" "10.0.2.15/24"
check_command "lsinput" "AT Translated Set 2 keyboard"
check_command "echo \$XDG_RUNTIME_DIR" "/run/user/0"
check_command "ls /run | grep compositor || echo no_compositor_in_text_mode" "no_compositor_in_text_mode"
check_command "echo \"wd:\$WAYLAND_DISPLAY:\"" "wd::"
check_command "ls /bin/compositor" "compositor"
check_command "compositor -h" "Restart after a crash, keeping the Wayland socket open"
check_command "compositor -h | grep -- -B" "auto|gpu|sw"
check_command "ls /bin/desktop-shell" "desktop-shell"
check_command "desktop-shell -h" "Custom PNG, JPEG, or SVG wallpaper path"
check_command "ls /usr/share/wallpapers/brisa-bloom-light.svg" "brisa-bloom-light.svg"
check_command "ls /usr/share/apps/terminal.app" "terminal.app"
check_command "notify-send -h" "Usage: notify-send"
check_command "ls /lib/libEGL.so.1" "libEGL.so.1"
check_command "havoc -v" "havoc 0.7.0-"
check_command "modprobe 8139too && lsmod" "8139too"
check_command "modprobe no_such_module_xyz" "modprobe: module 'no_such_module_xyz' not found"

printf 'exit\n' >&"$QIN"
wait_for "[INIT] Service 'ttyS0'" "$STEP_TIMEOUT"
wait_for "brisa> " "$STEP_TIMEOUT"
echo "[PASS] exiting ttyS0 restarts supervised service"

printf 'exit 42\n' >&"$QIN"
wait_for "status 10752" "$STEP_TIMEOUT"
wait_for "brisa> " "$STEP_TIMEOUT"
echo "[PASS] exit 42 reports exit status 42 to init"

printf 'poweroff\n' >&"$QIN"
wait_for "[INIT] Stopping service" "$STEP_TIMEOUT"
wait_for "[INIT] Sending SIGTERM to all processes..." "$STEP_TIMEOUT"
wait_for "[INIT] Unmounted /proc" "$STEP_TIMEOUT"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
for _ in $(seq "$STEP_TIMEOUT"); do
    kill -0 "$VM_PID" 2>/dev/null || break
    sleep 1
done
kill -0 "$VM_PID" 2>/dev/null && fail "QEMU did not exit after poweroff"
echo "[PASS] poweroff"

echo "Boot test passed."
