#include "sys_controls.hpp"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace desktop {

namespace {

int32_t clamp_pct(int32_t v) {
    if (v < 0) return 0;
    if (v > 100) return 100;
    return v;
}

bool read_first_line(const char *path, char *buf, size_t sz) {
    if (!path || !buf || sz == 0) {
        return false;
    }
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }
    bool ok = (fgets(buf, static_cast<int>(sz), f) != nullptr);
    fclose(f);
    if (!ok) {
        buf[0] = '\0';
        return false;
    }
    size_t len = strlen(buf);
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r' || buf[len - 1] == ' ')) {
        buf[--len] = '\0';
    }
    return true;
}

bool write_int_file(const char *path, int32_t val) {
    FILE *f = fopen(path, "w");
    if (!f) {
        return false;
    }
    int n = fprintf(f, "%d\n", val);
    fclose(f);
    return n > 0;
}

} // namespace

SystemControls::SystemControls()
    : net_sock_path_("/run/net/ctl"),
      power_dir_("/sys/class/power_supply"),
      backlight_dir_("/sys/class/backlight"),
      brightness_(80),
      has_hw_backlight_(false),
      backlight_max_(100),
      volume_(70),
      muted_(false) {
    const char *rt = getenv("XDG_RUNTIME_DIR");
    state_dir_ = (rt && rt[0]) ? rt : "/tmp";
}

void SystemControls::refresh_all() {
    refresh_network();
    refresh_battery();
    refresh_brightness();
    load_audio_state();
}

bool SystemControls::send_net_cmd(const char *cmd, ui::String *out_resp) const {
    if (!cmd || !cmd[0] || net_sock_path_.empty()) {
        return false;
    }
    struct sockaddr_un un;
    memset(&un, 0, sizeof(un));
    if (net_sock_path_.size() >= sizeof(un.sun_path)) {
        return false;
    }
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    un.sun_family = AF_UNIX;
    snprintf(un.sun_path, sizeof(un.sun_path), "%s", net_sock_path_.c_str());
    if (connect(fd, reinterpret_cast<struct sockaddr *>(&un), sizeof(un)) < 0) {
        close(fd);
        return false;
    }
    size_t len = strlen(cmd);
    if (send(fd, cmd, len, MSG_NOSIGNAL) != static_cast<ssize_t>(len)) {
        close(fd);
        return false;
    }
    if (out_resp) {
        out_resp->clear();
    }
    char buf[512];
    ssize_t n = 0;
    while ((n = read(fd, buf, sizeof(buf) - 1)) > 0) {
        buf[n] = '\0';
        if (out_resp) {
            out_resp->append(buf, static_cast<size_t>(n));
        }
    }
    close(fd);
    return true;
}

bool SystemControls::refresh_network() {
    ui::String resp;
    net_.daemon_reachable = false;
    net_.online = false;
    net_.primary_iface.clear();
    net_.ip_cidr.clear();

    if (!send_net_cmd("STATUS\n", &resp)) {
        return false;
    }
    net_.daemon_reachable = true;

    const char *p = resp.c_str();
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? static_cast<size_t>(nl - p) : strlen(p);
        char line[256];
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = '\0';

        if (strncmp(line, "connectivity=", 13) == 0) {
            net_.online = (strncmp(line + 13, "online", 6) == 0);
        } else if (len > 0 && strncmp(line, "lo", 2) != 0) {
            /* Format from net_format_summary: "<iface>  <state>  <ip> ..." */
            char ifname[32] = {};
            char st[32] = {};
            char ip[48] = {};
            int matched = sscanf(line, "%31s %31s %47s", ifname, st, ip);
            if (matched >= 2 && strcmp(ifname, "lo") != 0 &&
                strncmp(ifname, "connectivity", 12) != 0 && net_.primary_iface.empty()) {
                net_.primary_iface = ifname;
                if (matched >= 3 && ip[0] != '-') {
                    net_.ip_cidr = ip;
                }
            }
        }
        p = nl ? (nl + 1) : (p + len);
    }
    return true;
}

bool SystemControls::toggle_network() {
    refresh_network();
    if (!net_.daemon_reachable) {
        return false;
    }
    const char *iface = net_.primary_iface.empty() ? "eth0" : net_.primary_iface.c_str();
    ui::String cmd = ui::String::format("%s %s\n", net_.online ? "DOWN" : "UP", iface);
    ui::String resp;
    bool ok = send_net_cmd(cmd.c_str(), &resp);
    if (ok) {
        refresh_network();
    }
    return ok && strncmp(resp.c_str(), "ERR ", 4) != 0;
}

bool SystemControls::refresh_battery() {
    bat_.present = false;
    bat_.percent = -1;
    bat_.charging = false;
    bat_.status_text.clear();

    if (power_dir_.empty()) {
        return false;
    }
    DIR *dir = opendir(power_dir_.c_str());
    if (!dir) {
        return false;
    }
    struct dirent *ent = nullptr;
    while ((ent = readdir(dir)) != nullptr) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        ui::String type_path = ui::String::format("%s/%s/type", power_dir_.c_str(), ent->d_name);
        char tbuf[64] = {};
        if (!read_first_line(type_path.c_str(), tbuf, sizeof(tbuf)) ||
            strcmp(tbuf, "Battery") != 0) {
            continue;
        }
        ui::String cap_path = ui::String::format("%s/%s/capacity", power_dir_.c_str(), ent->d_name);
        char cbuf[32] = {};
        if (!read_first_line(cap_path.c_str(), cbuf, sizeof(cbuf))) {
            continue;
        }
        bat_.present = true;
        bat_.percent = clamp_pct(atoi(cbuf));

        ui::String st_path = ui::String::format("%s/%s/status", power_dir_.c_str(), ent->d_name);
        char sbuf[64] = {};
        if (read_first_line(st_path.c_str(), sbuf, sizeof(sbuf))) {
            bat_.status_text = sbuf;
            bat_.charging = (strcmp(sbuf, "Charging") == 0);
        }
        break;
    }
    closedir(dir);
    return bat_.present;
}

bool SystemControls::refresh_brightness() {
    has_hw_backlight_ = false;
    backlight_dev_path_.clear();
    backlight_max_ = 100;

    if (!backlight_dir_.empty()) {
        DIR *dir = opendir(backlight_dir_.c_str());
        if (dir) {
            struct dirent *ent = nullptr;
            while ((ent = readdir(dir)) != nullptr) {
                if (ent->d_name[0] == '.') {
                    continue;
                }
                ui::String dev = ui::String::format("%s/%s", backlight_dir_.c_str(), ent->d_name);
                ui::String max_p = ui::String::format("%s/max_brightness", dev.c_str());
                ui::String cur_p = ui::String::format("%s/brightness", dev.c_str());
                char mbuf[32] = {};
                char cbuf[32] = {};
                if (read_first_line(max_p.c_str(), mbuf, sizeof(mbuf)) &&
                    read_first_line(cur_p.c_str(), cbuf, sizeof(cbuf))) {
                    int32_t max_v = atoi(mbuf);
                    int32_t cur_v = atoi(cbuf);
                    if (max_v > 0) {
                        has_hw_backlight_ = true;
                        backlight_dev_path_ = dev;
                        backlight_max_ = max_v;
                        brightness_ = clamp_pct((cur_v * 100 + max_v / 2) / max_v);
                        break;
                    }
                }
            }
            closedir(dir);
        }
    }
    if (!has_hw_backlight_) {
        load_brightness_state();
    }
    return has_hw_backlight_;
}

bool SystemControls::set_brightness(int32_t percent) {
    brightness_ = clamp_pct(percent);
    if (has_hw_backlight_ && !backlight_dev_path_.empty() && backlight_max_ > 0) {
        int32_t raw = (brightness_ * backlight_max_ + 50) / 100;
        if (raw < 1 && brightness_ > 0) raw = 1;
        ui::String cur_p = ui::String::format("%s/brightness", backlight_dev_path_.c_str());
        if (write_int_file(cur_p.c_str(), raw)) {
            return true;
        }
    }
    save_brightness_state();
    return true;
}

void SystemControls::save_brightness_state() const {
    if (state_dir_.empty()) return;
    ui::String p = ui::String::format("%s/display.conf", state_dir_.c_str());
    FILE *f = fopen(p.c_str(), "w");
    if (f) {
        fprintf(f, "brightness=%d\n", brightness_);
        fclose(f);
    }
}

void SystemControls::load_brightness_state() {
    if (state_dir_.empty()) return;
    ui::String p = ui::String::format("%s/display.conf", state_dir_.c_str());
    char buf[64] = {};
    if (read_first_line(p.c_str(), buf, sizeof(buf)) && strncmp(buf, "brightness=", 11) == 0) {
        brightness_ = clamp_pct(atoi(buf + 11));
    }
}

void SystemControls::load_audio_state() {
    if (state_dir_.empty()) return;
    ui::String p = ui::String::format("%s/audio.conf", state_dir_.c_str());
    FILE *f = fopen(p.c_str(), "r");
    if (!f) return;
    char line[64];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "volume=", 7) == 0) {
            volume_ = clamp_pct(atoi(line + 7));
        } else if (strncmp(line, "muted=", 6) == 0) {
            muted_ = (atoi(line + 6) != 0);
        }
    }
    fclose(f);
}

void SystemControls::save_audio_state() const {
    if (state_dir_.empty()) return;
    ui::String p = ui::String::format("%s/audio.conf", state_dir_.c_str());
    FILE *f = fopen(p.c_str(), "w");
    if (f) {
        fprintf(f, "volume=%d\nmuted=%d\n", volume_, muted_ ? 1 : 0);
        fclose(f);
    }
}

bool SystemControls::set_volume(int32_t percent) {
    volume_ = clamp_pct(percent);
    if (volume_ > 0 && muted_) {
        muted_ = false;
    }
    save_audio_state();
    return true;
}

bool SystemControls::set_volume_muted(bool muted) {
    muted_ = muted;
    save_audio_state();
    return true;
}

bool SystemControls::save_theme_mode(ui::ThemeMode mode) const {
    if (state_dir_.empty()) return false;
    ui::String p = ui::String::format("%s/theme.conf", state_dir_.c_str());
    FILE *f = fopen(p.c_str(), "w");
    if (!f) return false;
    const char *m = (mode == ui::ThemeMode::Dark)
                        ? "dark"
                        : (mode == ui::ThemeMode::HighContrast ? "hc" : "light");
    fprintf(f, "%s\n", m);
    fclose(f);
    return true;
}

} // namespace desktop
