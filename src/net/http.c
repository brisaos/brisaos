#define _POSIX_C_SOURCE 200809L

#include "http.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

int http_parse_url(const char *url, struct http_url *out) {
    if (!url || !out) {
        return -1;
    }
    memset(out, 0, sizeof(*out));

    const char *p = NULL;
    if (strncasecmp(url, "http://", 7) == 0) {
        out->is_https = 0;
        snprintf(out->port, sizeof(out->port), "80");
        p = url + 7;
    } else if (strncasecmp(url, "https://", 8) == 0) {
        out->is_https = 1;
        snprintf(out->port, sizeof(out->port), "443");
        p = url + 8;
    } else {
        return -1;
    }

    if (*p == '\0' || *p == '/') {
        return -1;
    }

    const char *frag = strchr(p, '#');
    const char *host_end = p + strlen(p);
    for (const char *c = p; *c != '\0'; c++) {
        if (*c == '/' || *c == '?' || *c == '#') {
            host_end = c;
            break;
        }
    }
    size_t auth_len = (size_t)(host_end - p);
    if (auth_len == 0 || auth_len >= sizeof(out->host)) {
        return -1;
    }

    char auth[256];
    memcpy(auth, p, auth_len);
    auth[auth_len] = '\0';

    if (auth[0] == '[') {
        char *rb = strchr(auth, ']');
        if (!rb || rb == auth + 1) {
            return -1;
        }
        size_t hlen = (size_t)(rb - (auth + 1));
        memcpy(out->host, auth + 1, hlen);
        out->host[hlen] = '\0';
        if (rb[1] == ':') {
            if (rb[2] == '\0' || strlen(rb + 2) >= sizeof(out->port)) {
                return -1;
            }
            snprintf(out->port, sizeof(out->port), "%s", rb + 2);
        } else if (rb[1] != '\0') {
            return -1;
        }
    } else {
        char *colon = strchr(auth, ':');
        if (colon) {
            *colon = '\0';
            const char *port_str = colon + 1;
            if (auth[0] == '\0' || port_str[0] == '\0' || strlen(port_str) >= sizeof(out->port)) {
                return -1;
            }
            for (const char *c = port_str; *c != '\0'; c++) {
                if (!isdigit((unsigned char)*c)) {
                    return -1;
                }
            }
            long port_num = strtol(port_str, NULL, 10);
            if (port_num <= 0 || port_num > 65535) {
                return -1;
            }
            snprintf(out->port, sizeof(out->port), "%s", port_str);
        }
        if (auth[0] == '\0') {
            return -1;
        }
        snprintf(out->host, sizeof(out->host), "%s", auth);
    }

    if (*host_end == '/') {
        size_t plen = frag ? (size_t)(frag - host_end) : strlen(host_end);
        if (plen == 0 || plen >= sizeof(out->path)) {
            return -1;
        }
        memcpy(out->path, host_end, plen);
        out->path[plen] = '\0';
    } else if (*host_end == '?') {
        size_t qlen = frag ? (size_t)(frag - host_end) : strlen(host_end);
        if (qlen + 1 >= sizeof(out->path)) {
            return -1;
        }
        out->path[0] = '/';
        memcpy(out->path + 1, host_end, qlen);
        out->path[1 + qlen] = '\0';
    } else {
        snprintf(out->path, sizeof(out->path), "/");
    }
    return 0;
}

int http_parse_headers(const char *buf, size_t len, struct http_response_meta *out) {
    if (!buf || !out || len == 0) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->content_length = -1;

    const char *end = buf + len;
    const char *line_end = memchr(buf, '\n', len);
    if (!line_end) {
        return -1;
    }

    /* Status line: HTTP/1.x NNN ... */
    if (strncmp(buf, "HTTP/1.", 7) != 0) {
        return -1;
    }
    const char *sp = memchr(buf, ' ', (size_t)(line_end - buf));
    if (!sp) {
        return -1;
    }
    while (sp < line_end && *sp == ' ') {
        sp++;
    }
    if (sp + 3 > line_end || !isdigit((unsigned char)sp[0]) ||
        !isdigit((unsigned char)sp[1]) || !isdigit((unsigned char)sp[2])) {
        return -1;
    }
    out->status_code = (sp[0] - '0') * 100 + (sp[1] - '0') * 10 + (sp[2] - '0');

    const char *cur = line_end + 1;
    while (cur < end) {
        const char *nl = memchr(cur, '\n', (size_t)(end - cur));
        size_t l = nl ? (size_t)(nl - cur) : (size_t)(end - cur);
        if (l > 0 && cur[l - 1] == '\r') {
            l--;
        }
        if (l == 0) {
            break;
        }

        const char *colon = memchr(cur, ':', l);
        if (colon) {
            size_t klen = (size_t)(colon - cur);
            const char *val = colon + 1;
            size_t vlen = l - klen - 1;
            while (vlen > 0 && (*val == ' ' || *val == '\t')) {
                val++;
                vlen--;
            }
            while (vlen > 0 && (val[vlen - 1] == ' ' || val[vlen - 1] == '\t')) {
                vlen--;
            }

            if (klen == 14 && strncasecmp(cur, "Content-Length", 14) == 0 && vlen > 0 && vlen < 32) {
                char num[32];
                memcpy(num, val, vlen);
                num[vlen] = '\0';
                char *ep = NULL;
                long long cl = strtoll(num, &ep, 10);
                if (ep && *ep == '\0' && cl >= 0) {
                    out->content_length = cl;
                }
            } else if (klen == 17 && strncasecmp(cur, "Transfer-Encoding", 17) == 0) {
                if (vlen >= 7 && strncasecmp(val + vlen - 7, "chunked", 7) == 0) {
                    out->chunked = 1;
                }
            } else if (klen == 8 && strncasecmp(cur, "Location", 8) == 0 &&
                       vlen > 0 && vlen < sizeof(out->location)) {
                memcpy(out->location, val, vlen);
                out->location[vlen] = '\0';
            }
        }
        cur = nl ? nl + 1 : end;
    }

    return 0;
}

int http_resolve_redirect(const struct http_url *base, const char *location,
                          char *out, size_t out_sz) {
    if (!base || !location || !out || out_sz == 0 || location[0] == '\0') {
        return -1;
    }
    if (strncmp(location, "http://", 7) == 0 || strncmp(location, "https://", 8) == 0) {
        if (strlen(location) >= out_sz) {
            return -1;
        }
        snprintf(out, out_sz, "%s", location);
        return 0;
    }
    const char *scheme = base->is_https ? "https" : "http";
    const char *def_port = base->is_https ? "443" : "80";
    int show_port = strcmp(base->port, def_port) != 0;
    const char *sep = location[0] == '/' ? "" : "/";
    int n;
    if (show_port) {
        n = snprintf(out, out_sz, "%s://%s:%s%s%s", scheme, base->host, base->port, sep, location);
    } else {
        n = snprintf(out, out_sz, "%s://%s%s%s", scheme, base->host, sep, location);
    }
    return (n > 0 && (size_t)n < out_sz) ? 0 : -1;
}
