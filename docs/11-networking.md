# Networking

This document describes how BrisaOS configures and manages networking (roadmap Phase 6, milestone `v0.7`): interface setup, DHCPv4, DNS resolution, network diagnostics and HTTP/HTTPS transfer, TLS trust, the network manager daemon, and the default `nf_tables` firewall.

---

## Overview

| Component | Installed as | Configuration / State | Purpose |
| :--- | :--- | :--- | :--- |
| Netlink CLI | `/bin/ip` | kernel `NETLINK_ROUTE` | Links, IPv4 addresses, routes |
| Network manager | `/sbin/netd` (service `netd`) | `/run/net/state`, `/run/net/<iface>`, `/run/net/ctl` | Brings up interfaces, supervises `dhcpc`, tracks link/IP state |
| Manager CLI | `/bin/netctl` | connects to `/run/net/ctl` | Queries status or brings interfaces up/down/renew |
| DHCPv4 client | `/sbin/dhcpc` | `/run/dhcp-<iface>.lease`, `/run/resolv.conf` | Obtains and renews IPv4 leases via `AF_PACKET` + UDP |
| DNS resolver | `musl` + `/bin/nslookup` | `/etc/hosts`, `/etc/resolv.conf` → `/run/resolv.conf` | Hostname and DNS resolution via `getaddrinfo()` |
| Diagnostics & HTTP(S) | `/bin/ping`, `/bin/fetch` | `/etc/ssl/certs/ca-certificates.crt` | ICMP Echo and HTTP/1.1 + HTTPS (`mbedTLS`) downloads |
| Firewall loader | `/sbin/fwctl` (service `firewall`) | kernel `NETLINK_NETFILTER` (`inet filter`) | Applies default `nf_tables` policy at boot |

### Boot Sequence

1. `kernel` boots with `CONFIG_VIRTIO_NET=y` (in QEMU `scripts/run-qemu.sh` passes `-netdev user,id=net0 -device virtio-net-pci,netdev=net0`) and `CONFIG_NF_TABLES=y`. Physical NIC modules (`e1000`, `e1000e`, `r8169`, etc.) are autoloaded by `devd` coldplug.
2. `init` starts `devd`, `firewall`, `keymap`, and `netd` (with `after=devd`):
   * `firewall` (`restart=never`) runs `/sbin/fwctl apply` once to install the default `inet filter` table (`input` policy `drop`, `output` policy `accept`).
   * `netd` (`restart=always`) brings up `lo` (`127.0.0.1/8`) and Ethernet links (`eth0`), starts `/sbin/dhcpc -i eth0`, and listens for kernel `RTMGRP_LINK` / `RTMGRP_IPV4_*` events.
3. `dhcpc` runs a `DHCPDISCOVER`/`DHCPOFFER`/`DHCPREQUEST`/`DHCPACK` exchange, applies the IPv4 address (`10.0.2.15/24` in QEMU SLIRP) and default gateway (`10.0.2.2`), writes `/run/dhcp-eth0.lease`, and writes DNS nameservers (`10.0.2.3`) to `/run/resolv.conf`.
4. `netd` observes the address update, sets `eth0` state to `online`, and updates `/run/net/eth0` and `/run/net/state`.

---

## Interface and Route Tooling (`/bin/ip`)

[`src/utils/ip.c`](../src/utils/ip.c) is a standalone static utility communicating directly with the kernel over `AF_NETLINK` (`NETLINK_ROUTE`), following [ADR 0004](decisions/0004-core-utilities.md):

```bash
ip link [show [IFACE]]
ip link set [dev] IFACE up|down
ip addr [show [IFACE]]
ip addr add|del IP/PREFIX dev IFACE
ip addr flush [dev] IFACE
ip route [show]
ip route add|replace|del default|DST/PREFIX [via GW] [dev IFACE]
```

Shared netlink operations used by `dhcpc` and `netd` live in [`src/net/nl.h`](../src/net/nl.h) / [`src/net/nl.c`](../src/net/nl.c).

---

## DHCPv4 Client (`/sbin/dhcpc`)

Per [ADR 0007](decisions/0007-dhcp-client.md), BrisaOS implements its own minimal RFC 2131 DHCPv4 client in [`src/net/dhcp.c`](../src/net/dhcp.c) (packet encoding/decoding and UDP/IPv4 framing) and [`src/net/dhcpc.c`](../src/net/dhcpc.c) (state machine and daemon).

- **Discovery (`DORA`):** uses `AF_PACKET` (`SOCK_DGRAM`, `ETH_P_IP`) bound to the target `ifindex` so discovery and lease selection work before an IP address or `255.255.255.255` route exists on the interface, and without interfering with other interfaces.
- **Renewal:** sleeps until `T1` (defaulting to 50% of lease time; `SIGUSR1` triggers immediate renewal), sends unicast `DHCPREQUEST` to `server_id`, and falls back to full `DORA` if renewal fails.
- **Configuration:** applies the IPv4 address, prefix length, and default gateway via `NETLINK_ROUTE`, records lease metadata in `/run/dhcp-<iface>.lease`, and writes DNS servers to `/run/resolv.conf`.
- **One-shot mode:** `dhcpc -1 [-q] [-i IFACE]` acquires one lease and exits.

---

## DNS Resolution

- [`etc/hosts`](../etc/hosts) provides static `localhost` (`127.0.0.1`, `::1`) and `brisa` mappings so local resolution works offline.
- `/etc/resolv.conf` is a symlink to `/run/resolv.conf` (writable `tmpfs`), allowing `dhcpc` to update DNS configuration even if `/` is mounted read-only during recovery.
- `musl`'s `getaddrinfo()` reads `/etc/hosts` and up to 3 `nameserver` entries from `/etc/resolv.conf` ([ADR 0003](decisions/0003-c-library.md)).
- [`src/utils/nslookup.c`](../src/utils/nslookup.c) (`/bin/nslookup HOST`) resolves hostnames through `getaddrinfo()` and prints every IPv4/IPv6 address returned.

---

## Network Utilities (`ping`, `fetch`) and TLS (`mbedTLS`)

- **`/bin/ping`** ([`src/utils/ping.c`](../src/utils/ping.c)): `ping [-c COUNT] [-W TIMEOUT] HOST` resolves `HOST`, sends ICMP Echo Requests over `SOCK_RAW` (`IPPROTO_ICMP`), validates replies by PID identifier and sequence number, and prints RTT statistics.
- **`/bin/fetch`** ([`src/utils/fetch.c`](../src/utils/fetch.c), [`src/net/http.c`](../src/net/http.c)): `fetch [-k] [-C CAFILE] [-o FILE] URL` performs HTTP/1.1 and HTTPS `GET` requests, handles `Content-Length`, `Transfer-Encoding: chunked`, and up to 5 HTTP redirects (`301`/`302`/`303`/`307`/`308`).
- **TLS (`mbedTLS 3.6 LTS`)**: per [ADR 0008](decisions/0008-tls-library.md), [`scripts/build-mbedtls.sh`](../scripts/build-mbedtls.sh) downloads the pinned `mbedtls-3.6.8` archive, verifies its SHA-256 checksum, compiles `libmbedtls.a`, `libmbedx509.a`, and `libmbedcrypto.a` statically with `musl-gcc`, and installs them into `build/mbedtls/` (cached in CI). Root CA certificates from the host's `ca-certificates` package are installed at `/etc/ssl/certs/ca-certificates.crt`. By default `fetch` enforces X.509 chain and hostname/IP verification (`-C CAFILE` overrides the CA bundle; `-k` disables verification).

---

## Network Manager Service (`netd` and `netctl`)

[`src/net/netd.c`](../src/net/netd.c) (`/sbin/netd`, unit [`etc/services.d/netd.conf`](../etc/services.d/netd.conf)) monitors interfaces via `NETLINK_ROUTE` multicast groups (`RTMGRP_LINK | RTMGRP_IPV4_IFADDR | RTMGRP_IPV4_ROUTE`):

- Automatically brings up `lo` and `ARPHRD_ETHER` interfaces, launches and reaps `dhcpc` per active interface with carrier (`IFF_LOWER_UP`), and stops `dhcpc` on carrier loss or administrative `down`.
- Computes per-interface state (`down`, `no-carrier`, `configuring`, `online`) in [`src/net/netstate.c`](../src/net/netstate.c) and publishes atomic state files for future desktop/Settings components:
  * `/run/net/state`: global `connectivity=online|offline` and summary table.
  * `/run/net/<iface>`: `key=value` fields (`iface`, `type`, `state`, `link`, `carrier`, `mtu`, `mac`, `ip`, `gateway`, `dns`).
- Ignores `SIGPIPE` and serves control commands (`STATUS`, `UP <iface>`, `DOWN <iface>`, `RENEW <iface>`) over the Unix stream socket `/run/net/ctl` (accepted with `SOCK_CLOEXEC` so spawned `dhcpc` children do not hold client sockets open; see [BUG-008](../BUGS.md) and [BUG-045](../BUGS.md)), so a client that disconnects early cannot terminate the daemon.
- [`src/net/netctl.c`](../src/net/netctl.c) (`/bin/netctl`) provides the CLI interface (`netctl status`, `netctl up IFACE`, `netctl down IFACE`, `netctl renew IFACE`).

---

## Default Firewall (`fwctl` and `nf_tables`)

BrisaOS enables `CONFIG_NF_TABLES`, `CONFIG_NF_TABLES_INET`, `CONFIG_NFT_CT`, `CONFIG_NFT_REJECT`, and `CONFIG_NFT_REJECT_INET` in [`kernel/minimal.config`](../kernel/minimal.config). Instead of bundling external `nftables`/`libnftnl` packages, [`src/net/fwrule.c`](../src/net/fwrule.c) and [`src/net/fwctl.c`](../src/net/fwctl.c) (`/sbin/fwctl`) talk directly to `NETLINK_NETFILTER` (`NFNL_SUBSYS_NFTABLES`) using atomic netlink batches.

At boot, [`etc/services.d/firewall.conf`](../etc/services.d/firewall.conf) runs `/sbin/fwctl apply`, creating the `inet` table `filter`:

| Chain | Hook | Priority | Default Policy | Rules |
| :--- | :--- | ---: | :--- | :--- |
| `input` | `NF_INET_LOCAL_IN` | `0` | `drop` | 1. `iifname "lo"` → `counter accept`<br>2. `ct state established,related` → `counter accept`<br>3. `counter drop` |
| `forward` | `NF_INET_FORWARD` | `0` | `drop` | none |
| `output` | `NF_INET_LOCAL_OUT` | `0` | `accept` | none |

Commands:
- `fwctl apply`: atomically resets and installs the default `inet filter` ruleset.
- `fwctl flush`: removes the `inet filter` table.
- `fwctl status`: dumps chains, policies, and per-rule packet/byte counters.

---

## Testing

- **Host unit tests (`make unit-test`):** [`tests/test_net.c`](../tests/test_net.c) covers subnet-mask conversion, DHCP packet construction/parsing and IPv4/UDP checksum framing, `/etc/resolv.conf` generation, HTTP URL/header/redirect parsing, `netd` state transitions and control command parsing, and `nf_tables` batch construction; [`tests/test_utils.c`](../tests/test_utils.c) tests `ip` against `lo` and invalid arguments.
- **Main QEMU boot test ([`scripts/boot-test.sh`](../scripts/boot-test.sh)):** checks `netd.pid`, `lo` and `eth0` up, DHCP lease (`10.0.2.15/24`, gateway `10.0.2.2`), `/etc/resolv.conf` (`10.0.2.3`), `nslookup`, `ping` (`127.0.0.1` and `10.0.2.2`), HTTP & HTTPS `fetch` against ephemeral local Python servers (including rejecting untrusted certificates), `netctl down`/`up` transitions, and `fwctl status`.
- **DNS integration test ([`scripts/test-dns.sh`](../scripts/test-dns.sh), [`tests/test_dns.c`](../tests/test_dns.c)):** runs an in-guest mock UDP DNS server on `127.0.0.1:53` and verifies `musl`'s `getaddrinfo()` resolves both `/etc/hosts` (`localhost`) and `/etc/resolv.conf` queries (`10.20.30.40`).
- **Firewall integration test ([`scripts/test-firewall.sh`](../scripts/test-firewall.sh)):** boots QEMU with SLIRP `hostfwd`, confirms outgoing pings and loopback work, sends an unsolicited incoming TCP SYN from the host and verifies `fwctl status` records a non-zero `drop` counter, then exercises `fwctl flush` and `fwctl apply`.

---

## Known Limitations and Future Work

- **IPv4-only auto-configuration:** `dhcpc` and `netd` configure IPv4 only; IPv6 SLAAC/DHCPv6 is not yet implemented.
- **Single-homed / wired focus:** `netd` manages wired/VirtIO Ethernet links today; Wi-Fi (`cfg80211`/`mac80211` modules + `iwd`/supplicant) arrives in Phase 15.
- **Static firewall rules:** `fwctl` applies a hardcoded secure desktop default (`input=drop`, `output=accept`); user-editable rules and per-port openings will be added alongside Settings/Security in Phases 11–13.
- **Time synchronization:** NTP clock sync (and writing back to the RTC) is deferred to Phase 12.
