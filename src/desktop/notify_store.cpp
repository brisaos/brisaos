#include "notify_store.hpp"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace desktop {

namespace {

NotifyUrgency parse_urgency(const char *s) {
    if (!s) return NotifyUrgency::Normal;
    if (strcmp(s, "low") == 0 || strcmp(s, "0") == 0) return NotifyUrgency::Low;
    if (strcmp(s, "critical") == 0 || strcmp(s, "2") == 0) return NotifyUrgency::Critical;
    return NotifyUrgency::Normal;
}

} // namespace

NotificationStore::NotificationStore() : next_id_(1), dnd_(false) {}

uint32_t NotificationStore::push(const char *app_name, const char *icon_name, const char *summary,
                                 const char *body, NotifyUrgency urgency, int32_t timeout_ms,
                                 uint64_t now_ms) {
    if (!summary || !summary[0]) {
        return 0;
    }
    Notification n;
    n.id = next_id_++;
    n.app_name = (app_name && app_name[0]) ? app_name : "System";
    n.icon_name = (icon_name && icon_name[0]) ? icon_name : "bell";
    n.summary = summary;
    n.body = body ? body : "";
    n.urgency = urgency;
    n.created_ms = now_ms;
    n.created_epoch = time(nullptr);
    n.read = false;

    bool show_toast = (!dnd_ || urgency == NotifyUrgency::Critical);
    n.toast_visible = show_toast;
    if (show_toast) {
        if (timeout_ms < 0) {
            n.expire_ms = 0;
        } else if (timeout_ms > 0) {
            n.expire_ms = now_ms + static_cast<uint64_t>(timeout_ms);
        } else {
            /* Default timeout: Critical stays until dismissed, others 5s. */
            n.expire_ms =
                (urgency == NotifyUrgency::Critical) ? 0 : (now_ms + DEFAULT_TIMEOUT_MS);
        }
    } else {
        n.expire_ms = 0;
    }

    if (items_.size() >= MAX_HISTORY) {
        items_.erase(0);
    }
    items_.push_back(ui::move(n));
    uint32_t assigned = items_[items_.size() - 1].id;
    if (on_changed) {
        on_changed();
    }
    return assigned;
}

bool NotificationStore::dismiss_toast(uint32_t id) {
    for (size_t i = 0; i < items_.size(); i++) {
        if (items_[i].id == id) {
            if (!items_[i].toast_visible) {
                return false;
            }
            items_[i].toast_visible = false;
            items_[i].expire_ms = 0;
            if (on_changed) on_changed();
            return true;
        }
    }
    return false;
}

bool NotificationStore::remove(uint32_t id) {
    for (size_t i = 0; i < items_.size(); i++) {
        if (items_[i].id == id) {
            items_.erase(i);
            if (on_changed) on_changed();
            return true;
        }
    }
    return false;
}

void NotificationStore::clear_all() {
    if (items_.empty()) {
        return;
    }
    items_.clear();
    if (on_changed) on_changed();
}

void NotificationStore::mark_all_read() {
    bool changed = false;
    for (size_t i = 0; i < items_.size(); i++) {
        if (!items_[i].read) {
            items_[i].read = true;
            changed = true;
        }
    }
    if (changed && on_changed) {
        on_changed();
    }
}

bool NotificationStore::expire_due(uint64_t now_ms) {
    bool changed = false;
    for (size_t i = 0; i < items_.size(); i++) {
        if (items_[i].toast_visible && items_[i].expire_ms > 0 && now_ms >= items_[i].expire_ms) {
            items_[i].toast_visible = false;
            items_[i].expire_ms = 0;
            changed = true;
        }
    }
    if (changed && on_changed) {
        on_changed();
    }
    return changed;
}

uint64_t NotificationStore::next_expire_ms() const {
    uint64_t earliest = 0;
    for (size_t i = 0; i < items_.size(); i++) {
        if (items_[i].toast_visible && items_[i].expire_ms > 0) {
            if (earliest == 0 || items_[i].expire_ms < earliest) {
                earliest = items_[i].expire_ms;
            }
        }
    }
    return earliest;
}

void NotificationStore::set_dnd(bool dnd) {
    if (dnd_ == dnd) {
        return;
    }
    dnd_ = dnd;
    if (on_changed) on_changed();
}

int32_t NotificationStore::unread_count() const {
    int32_t c = 0;
    for (size_t i = 0; i < items_.size(); i++) {
        if (!items_[i].read) {
            c++;
        }
    }
    return c;
}

size_t NotificationStore::active_toast_count() const {
    size_t c = 0;
    for (size_t i = 0; i < items_.size(); i++) {
        if (items_[i].toast_visible) {
            c++;
        }
    }
    return c;
}

/* ---------------- NotifyServer ---------------- */

NotifyServer::NotifyServer() : listen_fd_(-1) {}

NotifyServer::~NotifyServer() {
    close();
}

bool NotifyServer::listen(const char *socket_path) {
    close();
    if (!socket_path || !socket_path[0]) {
        return false;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    if (strlen(socket_path) >= sizeof(addr.sun_path)) {
        return false;
    }

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    unlink(socket_path);
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", socket_path);
    if (bind(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return false;
    }
    chmod(socket_path, 0600);
    if (::listen(fd, 8) < 0) {
        ::close(fd);
        unlink(socket_path);
        return false;
    }
    listen_fd_ = fd;
    sock_path_ = socket_path;
    return true;
}

void NotifyServer::close() {
    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
    if (!sock_path_.empty()) {
        unlink(sock_path_.c_str());
        sock_path_.clear();
    }
}

ui::String NotifyServer::execute_line(const char *line, NotificationStore &store, uint64_t now_ms) {
    if (!line || !line[0]) {
        return ui::String("ERR empty\n");
    }
    char buf[1024];
    snprintf(buf, sizeof(buf), "%s", line);
    size_t len = strlen(buf);
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
        buf[--len] = '\0';
    }

    if (strcmp(buf, "CLEAR") == 0) {
        store.clear_all();
        return ui::String("OK\n");
    }
    if (strcmp(buf, "COUNT") == 0) {
        return ui::String::format("OK %zu %d\n", store.count(), store.unread_count());
    }
    if (strncmp(buf, "CLOSE ", 6) == 0) {
        uint32_t id = static_cast<uint32_t>(strtoul(buf + 6, nullptr, 10));
        bool ok = store.remove(id);
        return ui::String(ok ? "OK\n" : "ERR not_found\n");
    }
    if (strncmp(buf, "NOTIFY ", 7) == 0) {
        char *p = buf + 7;
        char *sp1 = strchr(p, ' ');
        if (!sp1) {
            return ui::String("ERR syntax\n");
        }
        *sp1 = '\0';
        NotifyUrgency urg = parse_urgency(p);

        char *p2 = sp1 + 1;
        char *sp2 = strchr(p2, ' ');
        if (!sp2) {
            return ui::String("ERR syntax\n");
        }
        *sp2 = '\0';
        int32_t timeout_ms = atoi(p2);

        /* Payload fields separated by TAB: app\ticon\tsummary\tbody */
        char *app = sp2 + 1;
        char *t1 = strchr(app, '\t');
        if (!t1) {
            return ui::String("ERR syntax\n");
        }
        *t1 = '\0';
        char *icon = t1 + 1;
        char *t2 = strchr(icon, '\t');
        if (!t2) {
            return ui::String("ERR syntax\n");
        }
        *t2 = '\0';
        char *summary = t2 + 1;
        char *t3 = strchr(summary, '\t');
        const char *body = "";
        if (t3) {
            *t3 = '\0';
            body = t3 + 1;
        }
        uint32_t id = store.push(app, icon, summary, body, urg, timeout_ms, now_ms);
        if (id == 0) {
            return ui::String("ERR empty_summary\n");
        }
        return ui::String::format("OK %u\n", id);
    }
    return ui::String("ERR unknown\n");
}

size_t NotifyServer::handle_readable(NotificationStore &store, uint64_t now_ms) {
    if (listen_fd_ < 0) {
        return 0;
    }
    size_t handled = 0;
    for (int iter = 0; iter < 16; iter++) {
        int cfd = accept4(listen_fd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (cfd < 0) {
            break;
        }
        char req[1024];
        size_t total = 0;
        struct pollfd pfd;
        pfd.fd = cfd;
        pfd.events = POLLIN;
        for (int tries = 0; tries < 5 && total + 1 < sizeof(req); tries++) {
            ssize_t n = read(cfd, req + total, sizeof(req) - 1 - total);
            if (n > 0) {
                total += static_cast<size_t>(n);
                req[total] = '\0';
                if (strchr(req, '\n') != nullptr) {
                    break;
                }
            } else if (n == 0) {
                break;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                if (poll(&pfd, 1, 20) <= 0) {
                    break;
                }
            } else {
                break;
            }
        }
        req[total] = '\0';
        ui::String resp = execute_line(req, store, now_ms);
        ssize_t wr = send(cfd, resp.c_str(), resp.size(), MSG_NOSIGNAL);
        (void)wr;
        ::close(cfd);
        handled++;
    }
    return handled;
}

ui::String default_notify_socket_path() {
    const char *rt = getenv("XDG_RUNTIME_DIR");
    if (rt && rt[0]) {
        return ui::String::format("%s/notify.sock", rt);
    }
    return ui::String("/tmp/brisa-notify.sock");
}

} // namespace desktop
