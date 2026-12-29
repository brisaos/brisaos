#define _GNU_SOURCE

#include "dhcp.h"
#include "fwrule.h"
#include "http.h"
#include "netstate.h"

#include <arpa/inet.h>
#include <assert.h>
#include <linux/netfilter/nf_tables.h>
#include <linux/netfilter/nfnetlink.h>
#include <linux/netlink.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int tests_run = 0;

#define RUN_TEST(fn)                                                                               \
    do {                                                                                           \
        fn();                                                                                      \
        tests_run++;                                                                               \
        printf("[PASS] %s\n", #fn);                                                                \
    } while (0)

static void test_mask_to_prefix(void) {
    struct in_addr m;
    assert(inet_pton(AF_INET, "255.255.255.0", &m) == 1);
    assert(dhcp_mask_to_prefix(m) == 24);
    assert(inet_pton(AF_INET, "255.255.0.0", &m) == 1);
    assert(dhcp_mask_to_prefix(m) == 16);
    assert(inet_pton(AF_INET, "255.0.0.0", &m) == 1);
    assert(dhcp_mask_to_prefix(m) == 8);
    assert(inet_pton(AF_INET, "255.255.255.252", &m) == 1);
    assert(dhcp_mask_to_prefix(m) == 30);
    m.s_addr = 0;
    assert(dhcp_mask_to_prefix(m) == 24);
}

static void test_discover_and_request_packets(void) {
    const uint8_t mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
    uint8_t buf[512];

    int len = dhcp_build_discover(0x11223344U, mac, "brisa", buf, sizeof(buf));
    assert(len >= 300);
    assert(buf[0] == 1 && buf[1] == 1 && buf[2] == 6);
    assert(memcmp(buf + 28, mac, 6) == 0);
    assert(buf[236] == 0x63 && buf[237] == 0x82 && buf[238] == 0x53 && buf[239] == 0x63);
    assert(buf[240] == 53 && buf[241] == 1 && buf[242] == DHCP_MSG_DISCOVER);

    struct in_addr req_ip, srv_id, zero = {0};
    assert(inet_pton(AF_INET, "10.0.2.15", &req_ip) == 1);
    assert(inet_pton(AF_INET, "10.0.2.2", &srv_id) == 1);
    len = dhcp_build_request(0x11223344U, mac, req_ip, srv_id, zero, 1, "brisa",
                             buf, sizeof(buf));
    assert(len >= 300);
    assert(buf[240] == 53 && buf[241] == 1 && buf[242] == DHCP_MSG_REQUEST);
}

static void test_parse_reply_and_udp_wrap(void) {
    const uint8_t mac[6] = {0x52, 0x54, 0x00, 0xab, 0xcd, 0xef};
    uint8_t pkt[360];
    memset(pkt, 0, sizeof(pkt));

    pkt[0] = 2; /* BOOTREPLY */
    pkt[1] = 1;
    pkt[2] = 6;
    uint32_t xid = htonl(0xdeadbeefU);
    memcpy(pkt + 4, &xid, 4);
    struct in_addr yi, mask, gw, dns, srv;
    assert(inet_pton(AF_INET, "10.0.2.15", &yi) == 1);
    assert(inet_pton(AF_INET, "255.255.255.0", &mask) == 1);
    assert(inet_pton(AF_INET, "10.0.2.2", &gw) == 1);
    assert(inet_pton(AF_INET, "10.0.2.3", &dns) == 1);
    assert(inet_pton(AF_INET, "10.0.2.2", &srv) == 1);
    memcpy(pkt + 16, &yi.s_addr, 4);
    memcpy(pkt + 28, mac, 6);

    uint32_t cookie = htonl(DHCP_MAGIC_COOKIE);
    memcpy(pkt + 236, &cookie, 4);
    size_t p = 240;
    pkt[p++] = 53; pkt[p++] = 1; pkt[p++] = DHCP_MSG_ACK;
    pkt[p++] = 1;  pkt[p++] = 4; memcpy(pkt + p, &mask.s_addr, 4); p += 4;
    pkt[p++] = 3;  pkt[p++] = 4; memcpy(pkt + p, &gw.s_addr, 4);   p += 4;
    pkt[p++] = 6;  pkt[p++] = 4; memcpy(pkt + p, &dns.s_addr, 4);  p += 4;
    pkt[p++] = 54; pkt[p++] = 4; memcpy(pkt + p, &srv.s_addr, 4);  p += 4;
    uint32_t lt = htonl(86400U);
    pkt[p++] = 51; pkt[p++] = 4; memcpy(pkt + p, &lt, 4);          p += 4;
    pkt[p++] = 255;

    uint8_t frame[512];
    struct in_addr bcast;
    bcast.s_addr = htonl(INADDR_BROADCAST);
    int flen = dhcp_wrap_udp_ip(srv, DHCP_SERVER_PORT, bcast, DHCP_CLIENT_PORT,
                                pkt, p, frame, sizeof(frame));
    assert(flen == (int)(20 + 8 + p));

    const uint8_t *unwrapped = NULL;
    size_t ulen = 0;
    assert(dhcp_unwrap_udp_ip(frame, (size_t)flen, DHCP_CLIENT_PORT, &unwrapped, &ulen) == 0);
    assert(ulen == p);

    struct dhcp_lease lease;
    assert(dhcp_parse_reply(unwrapped, ulen, 0xdeadbeefU, mac, &lease) == 0);
    assert(lease.msg_type == DHCP_MSG_ACK);
    assert(lease.yiaddr.s_addr == yi.s_addr);
    assert(lease.prefix_len == 24);
    assert(lease.has_router && lease.router.s_addr == gw.s_addr);
    assert(lease.dns_count == 1 && lease.dns[0].s_addr == dns.s_addr);
    assert(lease.server_id.s_addr == srv.s_addr);
    assert(lease.lease_time == 86400U);
    assert(lease.t1 == 43200U);

    /* Wrong XID must be rejected. */
    assert(dhcp_parse_reply(unwrapped, ulen, 0x12345678U, mac, &lease) < 0);
    /* Wrong destination port must be rejected. */
    assert(dhcp_unwrap_udp_ip(frame, (size_t)flen, 9999, &unwrapped, &ulen) < 0);
}

static void test_write_resolv_conf(void) {
    char path[] = "/tmp/brisa_resolv_XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0);
    close(fd);

    struct in_addr dns[2];
    assert(inet_pton(AF_INET, "10.0.2.3", &dns[0]) == 1);
    assert(inet_pton(AF_INET, "1.1.1.1", &dns[1]) == 1);
    assert(dhcp_write_resolv_conf(path, "eth0", dns, 2) == 0);

    FILE *f = fopen(path, "r");
    assert(f != NULL);
    char buf[256];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    assert(strstr(buf, "nameserver 10.0.2.3\n") != NULL);
    assert(strstr(buf, "nameserver 1.1.1.1\n") != NULL);
    unlink(path);
}

static void test_http_url_and_headers(void) {
    struct http_url u;
    assert(http_parse_url("http://10.0.2.2:8080/hello.txt", &u) == 0);
    assert(u.is_https == 0);
    assert(strcmp(u.host, "10.0.2.2") == 0);
    assert(strcmp(u.port, "8080") == 0);
    assert(strcmp(u.path, "/hello.txt") == 0);

    assert(http_parse_url("https://example.org", &u) == 0);
    assert(u.is_https == 1);
    assert(strcmp(u.host, "example.org") == 0);
    assert(strcmp(u.port, "443") == 0);
    assert(strcmp(u.path, "/") == 0);

    assert(http_parse_url("ftp://example.org/a", &u) < 0);
    assert(http_parse_url("http:///bad", &u) < 0);

    assert(http_parse_url("http://example.com?x=1", &u) == 0);
    assert(strcmp(u.host, "example.com") == 0);
    assert(strcmp(u.path, "/?x=1") == 0);

    assert(http_parse_url("http://example.com/a#frag", &u) == 0);
    assert(strcmp(u.host, "example.com") == 0);
    assert(strcmp(u.path, "/a") == 0);

    assert(http_parse_url("HTTP://example.com/", &u) == 0);
    assert(u.is_https == 0);
    assert(strcmp(u.host, "example.com") == 0);
    assert(strcmp(u.path, "/") == 0);

    assert(http_parse_url("HTTPS://EXAMPLE.org/path", &u) == 0);
    assert(u.is_https == 1);
    assert(strcmp(u.host, "EXAMPLE.org") == 0);
    assert(strcmp(u.path, "/path") == 0);

    const char *hdr =
        "HTTP/1.1 200 OK\r\n"
        "Content-Length: 17\r\n"
        "Content-Type: text/plain\r\n"
        "\r\n";
    struct http_response_meta meta;
    assert(http_parse_headers(hdr, strlen(hdr), &meta) == 0);
    assert(meta.status_code == 200);
    assert(meta.content_length == 17);
    assert(meta.chunked == 0);

    const char *redir =
        "HTTP/1.1 302 Found\r\n"
        "Location: /v2/file.txt\r\n"
        "Transfer-Encoding: chunked\r\n"
        "\r\n";
    assert(http_parse_headers(redir, strlen(redir), &meta) == 0);
    assert(meta.status_code == 302);
    assert(meta.chunked == 1);
    assert(http_parse_url("https://example.org", &u) == 0);
    char next_url[256];
    assert(http_resolve_redirect(&u, meta.location, next_url, sizeof(next_url)) == 0);
    assert(strcmp(next_url, "https://example.org/v2/file.txt") == 0);
}

static void test_netstate_and_ctl_parse(void) {
    assert(net_compute_state(1, 1, 1, 1) == NET_STATE_ONLINE);
    assert(net_compute_state(0, 0, 0, 0) == NET_STATE_DOWN);
    assert(net_compute_state(0, 1, 0, 0) == NET_STATE_NO_CARRIER);
    assert(net_compute_state(0, 1, 1, 0) == NET_STATE_CONFIGURING);
    assert(net_compute_state(0, 1, 1, 1) == NET_STATE_ONLINE);

    struct net_iface_status st;
    memset(&st, 0, sizeof(st));
    st.ifindex = 2;
    snprintf(st.name, sizeof(st.name), "eth0");
    st.admin_up = 1;
    st.carrier = 1;
    st.state = NET_STATE_ONLINE;
    st.mtu = 1500;
    st.has_mac = 1;
    st.mac[0] = 0x52;
    st.mac[1] = 0x54;
    snprintf(st.ip_cidr, sizeof(st.ip_cidr), "10.0.2.15/24");
    snprintf(st.gateway, sizeof(st.gateway), "10.0.2.2");
    snprintf(st.dns, sizeof(st.dns), "10.0.2.3");

    char buf[512];
    assert(net_format_iface_file(&st, buf, sizeof(buf)) > 0);
    assert(strstr(buf, "state=online\n") != NULL);
    assert(strstr(buf, "ip=10.0.2.15/24\n") != NULL);

    char sum[512];
    assert(net_format_summary(&st, 1, sum, sizeof(sum)) > 0);
    assert(strstr(sum, "connectivity=online\n") != NULL);
    assert(strstr(sum, "eth0") != NULL);

    char cmd[16], ifn[16];
    assert(net_parse_ctl_cmd("STATUS\n", cmd, sizeof(cmd), ifn, sizeof(ifn)) == 0);
    assert(strcmp(cmd, "STATUS") == 0);
    assert(net_parse_ctl_cmd("DOWN eth0\n", cmd, sizeof(cmd), ifn, sizeof(ifn)) == 0);
    assert(strcmp(cmd, "DOWN") == 0 && strcmp(ifn, "eth0") == 0);
    assert(net_parse_ctl_cmd("UP\n", cmd, sizeof(cmd), ifn, sizeof(ifn)) < 0);
    assert(net_parse_ctl_cmd("BOGUS eth0\n", cmd, sizeof(cmd), ifn, sizeof(ifn)) < 0);
}

static void test_fwrule_batches(void) {
    uint8_t buf[FW_BATCH_BUF_SIZE];
    uint32_t seq = 1;
    int len = fw_build_default_batch(buf, sizeof(buf), &seq);
    assert(len > 0 && seq > 5);

    const struct nlmsghdr *h = (const struct nlmsghdr *)buf;
    int rem = len;
    int count = 0;
    uint16_t first_type = 0, last_type = 0;
    for (; NLMSG_OK(h, rem); h = NLMSG_NEXT(h, rem)) {
        if (count == 0) {
            first_type = h->nlmsg_type;
        }
        last_type = h->nlmsg_type;
        count++;
    }
    assert(rem == 0);
    assert(first_type == NFNL_MSG_BATCH_BEGIN);
    assert(last_type == NFNL_MSG_BATCH_END);
    assert(count == 9); /* begin + table + 3 chains + 3 rules + end */

    /* Too-small buffer must fail cleanly. */
    assert(fw_build_default_batch(buf, 32, &seq) < 0);

    int dlen = fw_build_delete_batch(buf, sizeof(buf), &seq);
    assert(dlen > 0);
}

int main(void) {
    RUN_TEST(test_mask_to_prefix);
    RUN_TEST(test_discover_and_request_packets);
    RUN_TEST(test_parse_reply_and_udp_wrap);
    RUN_TEST(test_write_resolv_conf);
    RUN_TEST(test_http_url_and_headers);
    RUN_TEST(test_netstate_and_ctl_parse);
    RUN_TEST(test_fwrule_batches);

    printf("All %d net unit tests passed.\n", tests_run);
    return 0;
}
