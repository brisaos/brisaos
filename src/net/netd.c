#define _GNU_SOURCE

#include "netstate.h"
#include "nl.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/if_arp.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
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

#define DHCPC_PATH "/sbin/dhcpc"

struct managed_iface {
    struct net_iface_status status;
    pid_t dhcp_pid;
    int admin_disabled;
    long long last_dhcp_start_ms;
};

static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_sigchld = 0;

static struct managed_iface g_ifaces[NET_MAX_IFACES];
static size_t g_iface_count = 0;

static void handle_sigterm(int sig) {
    (void)sig;
    g_stop = 1;
}

static void handle_sigchld(int sig) {
    (void)sig;
    g_sigchld = 1;
}

static long long monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) {
        return 0;
    }
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

static void read_lease_meta(const char *ifname, char *gw, size_t gw_sz,
                            char *dns, size_t dns_sz) {
    gw[0] = '\0';
    dns[0] = '\0';
    char path[128];
    snprintf(path, sizeof(path), "/run/dhcp-%s.lease", ifname);
    FILE *f = fopen(path, "r");
    if (!f) {
        return;
    }
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (strncmp(line, "router=", 7) == 0 && gw[0] == '\0') {
            snprintf(gw, gw_sz, "%.*s", (int)(gw_sz - 1), line + 7);
        } else if (strncmp(line, "dns=", 4) == 0 && dns[0] == '\0') {
            snprintf(dns, dns_sz, "%.*s", (int)(dns_sz - 1), line + 4);
        }
    }
    fclose(f);
}

static void write_text_atomic(const char *path, const char *text) {
    char tmp[192];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) {
        return;
    }
    fputs(text, f);
    if (fclose(f) == 0) {
        rename(tmp, path);
    } else {
        remove(tmp);
    }
}

static void sync_run_net_files(void) {
    mkdir(NET_RUN_DIR, 0755);

    struct net_iface_status list[NET_MAX_IFACES];
    for (size_t i = 0; i < g_iface_count; i++) {
        list[i] = g_ifaces[i].status;
        char path[128], buf[512];
        snprintf(path, sizeof(path), "%s/%s", NET_RUN_DIR, list[i].name);
        if (net_format_iface_file(&list[i], buf, sizeof(buf)) > 0) {
            write_text_atomic(path, buf);
        }
    }

    char summary[2048];
    if (net_format_summary(list, g_iface_count, summary, sizeof(summary)) > 0) {
        write_text_atomic(NET_RUN_DIR "/state", summary);
    }
}

static struct managed_iface *find_iface_by_index(int ifindex) {
    for (size_t i = 0; i < g_iface_count; i++) {
        if (g_ifaces[i].status.ifindex == ifindex) {
            return &g_ifaces[i];
        }
    }
    return NULL;
}

static struct managed_iface *find_iface_by_name(const char *name) {
    for (size_t i = 0; i < g_iface_count; i++) {
        if (strcmp(g_ifaces[i].status.name, name) == 0) {
            return &g_ifaces[i];
        }
    }
    return NULL;
}

static void stop_dhcp(struct managed_iface *m) {
    if (m->dhcp_pid > 0) {
        kill(m->dhcp_pid, SIGTERM);
        int status = 0;
        waitpid(m->dhcp_pid, &status, 0);
        m->dhcp_pid = -1;
    }
}

static void start_dhcp(struct managed_iface *m) {
    if (m->dhcp_pid > 0 || m->status.is_loopback || m->admin_disabled) {
        return;
    }
    long long now = monotonic_ms();
    if (m->last_dhcp_start_ms > 0 && now - m->last_dhcp_start_ms < 2000) {
        return;
    }
    m->last_dhcp_start_ms = now;

    pid_t pid = fork();
    if (pid < 0) {
        printf("[ERR] netd: fork for dhcpc failed: %s\n", strerror(errno));
        return;
    }
    if (pid == 0) {
        execl(DHCPC_PATH, "dhcpc", "-i", m->status.name, (char *)NULL);
        _exit(127);
    }
    m->dhcp_pid = pid;
    printf("[OK] netd: started dhcpc for %s (PID %d)\n", m->status.name, (int)pid);
}

static void refresh_interfaces(int nl_fd) {
    struct net_link_info links[NET_MAX_LINKS];
    int count = nl_list_links(nl_fd, links, NET_MAX_LINKS);
    if (count < 0) {
        return;
    }

    /* Drop interfaces that disappeared from the kernel. */
    for (size_t i = 0; i < g_iface_count;) {
        int still_there = 0;
        for (int j = 0; j < count; j++) {
            if (links[j].index == g_ifaces[i].status.ifindex) {
                still_there = 1;
                break;
            }
        }
        if (!still_there) {
            char old_path[128];
            snprintf(old_path, sizeof(old_path), "%s/%s", NET_RUN_DIR, g_ifaces[i].status.name);
            remove(old_path);
            stop_dhcp(&g_ifaces[i]);
            g_ifaces[i] = g_ifaces[g_iface_count - 1];
            g_iface_count--;
        } else {
            i++;
        }
    }

    for (int j = 0; j < count; j++) {
        const struct net_link_info *lnk = &links[j];
        int is_lo = (lnk->flags & IFF_LOOPBACK) != 0;
        if (!is_lo && lnk->type != ARPHRD_ETHER) {
            continue;
        }

        struct managed_iface *m = find_iface_by_index(lnk->index);
        if (!m) {
            if (g_iface_count >= NET_MAX_IFACES) {
                continue;
            }
            m = &g_ifaces[g_iface_count++];
            memset(m, 0, sizeof(*m));
            m->dhcp_pid = -1;
            if (!(lnk->flags & IFF_UP)) {
                nl_link_set_up(nl_fd, lnk->index, 1);
            }
        }

        int admin_up = (lnk->flags & IFF_UP) != 0;
        int carrier = is_lo ? admin_up : ((lnk->flags & IFF_LOWER_UP) != 0);

        m->status.ifindex = lnk->index;
        snprintf(m->status.name, sizeof(m->status.name), "%s", lnk->name);
        m->status.is_loopback = is_lo;
        m->status.admin_up = admin_up;
        m->status.carrier = carrier;
        m->status.mtu = lnk->mtu;
        m->status.has_mac = lnk->has_mac;
        if (lnk->has_mac) {
            memcpy(m->status.mac, lnk->mac, 6);
        }

        struct net_ipv4_addr addrs[NET_MAX_ADDRS];
        int acount = nl_get_ipv4_addrs(nl_fd, lnk->index, addrs, NET_MAX_ADDRS);
        int has_ip = (acount > 0);
        if (has_ip) {
            char ip[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &addrs[0].addr, ip, sizeof(ip));
            snprintf(m->status.ip_cidr, sizeof(m->status.ip_cidr), "%s/%u", ip, addrs[0].prefix);
        } else {
            m->status.ip_cidr[0] = '\0';
        }

        if (!is_lo && has_ip) {
            read_lease_meta(lnk->name, m->status.gateway, sizeof(m->status.gateway),
                            m->status.dns, sizeof(m->status.dns));
        } else {
            m->status.gateway[0] = '\0';
            m->status.dns[0] = '\0';
        }

        enum net_iface_state prev_state = m->status.state;
        m->status.state = net_compute_state(is_lo, admin_up, carrier, has_ip);
        if (prev_state != m->status.state && !is_lo) {
            printf("[OK] netd: %s -> %s%s%s\n", m->status.name,
                   net_state_name(m->status.state),
                   has_ip ? " " : "", has_ip ? m->status.ip_cidr : "");
        }

        if (!is_lo && !m->admin_disabled) {
            if (admin_up && carrier) {
                start_dhcp(m);
            } else {
                stop_dhcp(m);
            }
        }
    }

    sync_run_net_files();
}

static void reap_dhcp_children(void) {
    g_sigchld = 0;
    while (1) {
        int st = 0;
        pid_t p = waitpid(-1, &st, WNOHANG);
        if (p <= 0) {
            break;
        }
        for (size_t i = 0; i < g_iface_count; i++) {
            if (g_ifaces[i].dhcp_pid == p) {
                g_ifaces[i].dhcp_pid = -1;
                break;
            }
        }
    }
}

static int open_netlink_events(void) {
    int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_ROUTE);
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_nl sa;
    memset(&sa, 0, sizeof(sa));
    sa.nl_family = AF_NETLINK;
    sa.nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR | RTMGRP_IPV4_ROUTE;
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int open_ctl_socket(void) {
    mkdir(NET_RUN_DIR, 0755);
    unlink(NET_CTL_SOCK);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_un un;
    memset(&un, 0, sizeof(un));
    un.sun_family = AF_UNIX;
    snprintf(un.sun_path, sizeof(un.sun_path), "%s", NET_CTL_SOCK);
    if (bind(fd, (struct sockaddr *)&un, sizeof(un)) < 0 || listen(fd, 8) < 0) {
        close(fd);
        return -1;
    }
    chmod(NET_CTL_SOCK, 0660);
    return fd;
}

static void handle_ctl_client(int ctl_fd, int nl_fd) {
    int cfd = accept4(ctl_fd, NULL, NULL, SOCK_CLOEXEC);
    if (cfd < 0) {
        return;
    }
    char req[128];
    ssize_t n = read(cfd, req, sizeof(req) - 1);
    if (n > 0) {
        req[n] = '\0';
        char cmd[32], ifname[IFNAMSIZ];
        if (net_parse_ctl_cmd(req, cmd, sizeof(cmd), ifname, sizeof(ifname)) == 0) {
            if (strcmp(cmd, "STATUS") == 0) {
                refresh_interfaces(nl_fd);
                struct net_iface_status list[NET_MAX_IFACES];
                for (size_t i = 0; i < g_iface_count; i++) {
                    list[i] = g_ifaces[i].status;
                }
                char out[2048];
                int olen = net_format_summary(list, g_iface_count, out, sizeof(out));
                if (olen > 0) {
                    ssize_t w = write(cfd, out, (size_t)olen);
                    (void)w;
                }
            } else {
                struct managed_iface *m = find_iface_by_name(ifname);
                if (!m) {
                    static const char nf[] = "ERR interface not found\n";
                    ssize_t w = write(cfd, nf, sizeof(nf) - 1);
                    (void)w;
                } else if (strcmp(cmd, "DOWN") == 0) {
                    m->admin_disabled = 1;
                    stop_dhcp(m);
                    nl_addr_flush_ipv4(nl_fd, m->status.ifindex);
                    nl_link_set_up(nl_fd, m->status.ifindex, 0);
                    refresh_interfaces(nl_fd);
                    static const char ok[] = "OK\n";
                    ssize_t w = write(cfd, ok, sizeof(ok) - 1);
                    (void)w;
                } else if (strcmp(cmd, "UP") == 0) {
                    m->admin_disabled = 0;
                    nl_link_set_up(nl_fd, m->status.ifindex, 1);
                    refresh_interfaces(nl_fd);
                    static const char ok[] = "OK\n";
                    ssize_t w = write(cfd, ok, sizeof(ok) - 1);
                    (void)w;
                } else if (strcmp(cmd, "RENEW") == 0) {
                    if (m->dhcp_pid > 0) {
                        kill(m->dhcp_pid, SIGUSR1);
                    } else if (!m->status.is_loopback && !m->admin_disabled) {
                        start_dhcp(m);
                    }
                    static const char ok[] = "OK\n";
                    ssize_t w = write(cfd, ok, sizeof(ok) - 1);
                    (void)w;
                }
            }
        } else {
            static const char bad[] = "ERR invalid command\n";
            ssize_t w = write(cfd, bad, sizeof(bad) - 1);
            (void)w;
        }
    }
    close(cfd);
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigterm;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sa.sa_handler = handle_sigchld;
    sa.sa_flags = SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sa, NULL);
    /* Disconnected control clients must not kill netd with SIGPIPE */
    signal(SIGPIPE, SIG_IGN);

    int nl_fd = nl_open_route();
    int ev_fd = open_netlink_events();
    int ctl_fd = open_ctl_socket();
    if (nl_fd < 0 || ev_fd < 0 || ctl_fd < 0) {
        fprintf(stderr, "[ERR] netd: failed to initialize sockets: %s\n", strerror(errno));
        return 1;
    }

    refresh_interfaces(nl_fd);
    printf("[OK] netd: Network manager ready (%zu interfaces)\n", g_iface_count);

    while (!g_stop) {
        if (g_sigchld) {
            reap_dhcp_children();
        }

        struct pollfd pfds[2] = {
            {.fd = ev_fd, .events = POLLIN},
            {.fd = ctl_fd, .events = POLLIN},
        };
        int prc = poll(pfds, 2, 1000);
        if (prc > 0) {
            if (pfds[0].revents & POLLIN) {
                char drain[4096];
                while (recv(ev_fd, drain, sizeof(drain), 0) > 0) {
                }
                refresh_interfaces(nl_fd);
            }
            if (pfds[1].revents & POLLIN) {
                handle_ctl_client(ctl_fd, nl_fd);
            }
        } else if (prc == 0) {
            refresh_interfaces(nl_fd);
        }
    }

    for (size_t i = 0; i < g_iface_count; i++) {
        stop_dhcp(&g_ifaces[i]);
    }
    unlink(NET_CTL_SOCK);
    close(ctl_fd);
    close(ev_fd);
    close(nl_fd);
    return 0;
}
