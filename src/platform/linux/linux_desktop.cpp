// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include "platform/linux/linux_desktop.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <regex>
#include <set>
#include <sstream>
#include <thread>

#include <arpa/inet.h>
#include <cerrno>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusVariant>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRandomGenerator>
#include <QStandardPaths>

#include "core/types.h"

namespace wup {

namespace {

constexpr const char* kTouchDevName = "Wii U GamePad Touch (wup-stream)";
constexpr const char* kVirtualName = "WUP-GamePad";
constexpr const char* kSinkName = "wup_gamepad";
constexpr const char* kGnomeTouchSchema = "org.gnome.desktop.peripherals.touchscreen:/org/gnome/desktop/peripherals/touchscreens/057e:0300/";

std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

struct CmdResult {
    bool ok = false;
    int exit_code = -1;
    std::string out;
    std::string err;
};

bool has_exe(const char* name) {
    return !QStandardPaths::findExecutable(QString::fromUtf8(name)).isEmpty();
}

CmdResult run_cmd(const std::vector<std::string>& argv, int timeout_ms = 4000) {
    CmdResult res;
    if (argv.empty()) return res;
    QProcess p;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("LC_ALL", "C");
    p.setProcessEnvironment(env);

    QStringList args;
    for (size_t i = 1; i < argv.size(); ++i) args << QString::fromStdString(argv[i]);
    p.start(QString::fromStdString(argv[0]), args);
    if (!p.waitForStarted(1500)) return res;
    if (!p.waitForFinished(timeout_ms)) {
        p.kill();
        p.waitForFinished(500);
        return res;
    }
    res.exit_code = p.exitCode();
    res.ok = (p.exitStatus() == QProcess::NormalExit && res.exit_code == 0);
    res.out = p.readAllStandardOutput().toStdString();
    res.err = p.readAllStandardError().toStdString();
    return res;
}

uint16_t pick_free_tcp_port() {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return 5912;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    uint16_t port = 5912;
    if (bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0) {
        socklen_t len = sizeof(a);
        if (getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len) == 0) {
            port = ntohs(a.sin_port);
        }
    }
    ::close(fd);
    return port;
}

std::string strip_ansi(const std::string& text) {
    static const std::regex kAnsi("\x1b\\[[0-9;]*m");
    return std::regex_replace(text, kAnsi, "");
}

} // namespace

LinuxEnvInfo detect_linux_environment(const std::map<std::string, std::string>* custom_env) {
    auto get_env = [&](const char* k) -> std::string {
        if (custom_env) {
            auto it = custom_env->find(k);
            return it == custom_env->end() ? std::string() : it->second;
        }
        const char* v = std::getenv(k);
        return v ? std::string(v) : std::string();
    };

    std::string stype = to_lower(trim(get_env("XDG_SESSION_TYPE")));
    if (stype != "wayland" && stype != "x11") {
        if (!get_env("WAYLAND_DISPLAY").empty()) stype = "wayland";
        else if (!get_env("DISPLAY").empty()) stype = "x11";
        else stype = "unknown";
    }

    std::string raw = trim(get_env("XDG_CURRENT_DESKTOP"));
    if (raw.empty()) raw = trim(get_env("DESKTOP_SESSION"));

    std::vector<std::string> tokens;
    {
        std::string cur;
        for (char c : raw) {
            if (c == ':' || c == ';' || c == '/' || c == ',' || std::isspace(static_cast<unsigned char>(c))) {
                if (!cur.empty()) { tokens.push_back(to_lower(cur)); cur.clear(); }
            } else {
                cur.push_back(c);
            }
        }
        if (!cur.empty()) tokens.push_back(to_lower(cur));
    }

    auto has_any = [&](std::initializer_list<const char*> vals) {
        for (const auto& t : tokens) {
            for (const char* v : vals) if (t == v) return true;
        }
        return false;
    };

    std::string desktop = "generic";
    if (has_any({"hyprland"}) || !get_env("HYPRLAND_INSTANCE_SIGNATURE").empty()) desktop = "hyprland";
    else if (has_any({"sway"}) || !get_env("SWAYSOCK").empty()) desktop = "sway";
    else if (has_any({"kde", "plasma", "plasmawayland", "plasmax11"}) || !get_env("KDE_FULL_SESSION").empty()) desktop = "kde";
    else if (has_any({"gnome", "ubuntu", "pop", "zorin", "budgie", "gnome-classic", "gnome-flashback"}) || !get_env("GNOME_DESKTOP_SESSION_ID").empty()) desktop = "gnome";
    else if (has_any({"cosmic"})) desktop = "cosmic";
    else if (has_any({"river", "niri", "labwc", "wayfire", "wlroots", "cage"})) desktop = "wlroots";
    else if (has_any({"xfce", "xfce4", "xubuntu"})) desktop = "xfce";
    else if (has_any({"cinnamon", "x-cinnamon"})) desktop = "cinnamon";
    else if (has_any({"mate"})) desktop = "mate";
    else if (has_any({"i3"})) desktop = "i3";

    static const std::map<std::string, std::string> kLabels = {
        {"kde", "KDE Plasma"}, {"gnome", "GNOME"}, {"hyprland", "Hyprland"},
        {"sway", "Sway"}, {"cosmic", "COSMIC"}, {"wlroots", "wlroots"},
        {"xfce", "XFCE"}, {"cinnamon", "Cinnamon"}, {"mate", "MATE"},
        {"i3", "i3"}, {"generic", "Linux"},
    };
    static const std::map<std::string, std::string> kPortals = {
        {"kde", "xdg-desktop-portal-kde"}, {"gnome", "xdg-desktop-portal-gnome"},
        {"hyprland", "xdg-desktop-portal-hyprland"}, {"sway", "xdg-desktop-portal-wlr"},
        {"wlroots", "xdg-desktop-portal-wlr"}, {"cosmic", "xdg-desktop-portal-cosmic"},
    };

    std::string de_name = kLabels.count(desktop) ? kLabels.at(desktop) : (raw.empty() ? "Linux" : raw);
    if (desktop == "generic" && !raw.empty()) de_name = raw;

    std::string label = de_name;
    if (stype == "wayland") label = (de_name != "Linux") ? ("Wayland (" + de_name + ")") : "Wayland";
    else if (stype == "x11") label = (de_name != "Linux") ? ("X11 (" + de_name + ")") : "X11";

    std::string portal = kPortals.count(desktop) ? kPortals.at(desktop) : "xdg-desktop-portal-gtk";
    return LinuxEnvInfo{stype, desktop, raw, label, portal};
}

std::vector<OutputInfo> parse_kscreen_output_infos(const std::string& text) {
    const std::string clean = strip_ansi(text);
    std::vector<OutputInfo> outputs;
    std::set<std::string> seen;

    struct Cur {
        bool active = false;
        OutputInfo info;
        bool disabled = false;
    } cur;

    auto flush = [&]() {
        if (!cur.active || cur.disabled || seen.count(cur.info.name)) return;
        seen.insert(cur.info.name);
        outputs.push_back(cur.info);
    };

    static const std::regex kOutRe(R"(^Output:\s+\d+\s+(\S+)(.*))");
    static const std::regex kGeomRe(R"(^Geometry:\s*(-?\d+),(-?\d+)\s+(\d+)x(\d+))");

    std::istringstream iss(clean);
    std::string line;
    while (std::getline(iss, line)) {
        std::smatch m;
        if (std::regex_search(line, m, kOutRe)) {
            flush();
            cur = Cur{};
            cur.active = true;
            cur.info.name = m[1].str();
            const std::string tail = to_lower(m[2].str());
            if (tail.find("priority 1") != std::string::npos) cur.info.primary = true;
            std::istringstream tss(tail);
            std::string tok;
            while (tss >> tok) if (tok == "disabled") cur.disabled = true;
            continue;
        }
        if (!cur.active) continue;
        const std::string s = trim(line);
        if (s == "disabled") {
            cur.disabled = true;
        } else if (s == "priority 1" || s.rfind("priority 1 ", 0) == 0) {
            cur.info.primary = true;
        } else if (std::regex_search(s, m, kGeomRe)) {
            cur.info.x = std::stoi(m[1].str());
            cur.info.y = std::stoi(m[2].str());
            cur.info.width = std::stoi(m[3].str());
            cur.info.height = std::stoi(m[4].str());
        }
    }
    flush();
    return outputs;
}

std::vector<OutputInfo> parse_hyprctl_monitors(const std::string& text) {
    std::vector<OutputInfo> outputs;
    const auto doc = QJsonDocument::fromJson(QByteArray::fromStdString(text));
    if (!doc.isArray()) return outputs;
    for (const auto& v : doc.array()) {
        if (!v.isObject()) continue;
        const auto o = v.toObject();
        if (o.value("disabled").toBool(false)) continue;
        const std::string name = o.value("name").toString().toStdString();
        if (name.empty()) continue;
        OutputInfo info;
        info.name = name;
        info.x = o.value("x").toInt(0);
        info.y = o.value("y").toInt(0);
        info.width = o.value("width").toInt(0);
        info.height = o.value("height").toInt(0);
        info.primary = o.value("focused").toBool(false) || (o.value("id").toInt(-1) == 0);
        outputs.push_back(info);
    }
    return outputs;
}

std::vector<OutputInfo> parse_sway_outputs(const std::string& text) {
    std::vector<OutputInfo> outputs;
    const auto doc = QJsonDocument::fromJson(QByteArray::fromStdString(text));
    if (!doc.isArray()) return outputs;
    for (const auto& v : doc.array()) {
        if (!v.isObject()) continue;
        const auto o = v.toObject();
        if (!o.value("active").toBool(true)) continue;
        const std::string name = o.value("name").toString().toStdString();
        if (name.empty()) continue;
        const auto rect = o.value("rect").toObject();
        OutputInfo info;
        info.name = name;
        info.x = rect.value("x").toInt(0);
        info.y = rect.value("y").toInt(0);
        info.width = rect.value("width").toInt(0);
        info.height = rect.value("height").toInt(0);
        info.primary = o.value("focused").toBool(false);
        outputs.push_back(info);
    }
    return outputs;
}

std::vector<OutputInfo> parse_wlr_randr(const std::string& text) {
    std::vector<OutputInfo> outputs;
    const std::string raw = trim(text);
    if (raw.empty()) return outputs;
    if (raw.front() == '[') {
        const auto doc = QJsonDocument::fromJson(QByteArray::fromStdString(raw));
        if (!doc.isArray()) return outputs;
        for (const auto& v : doc.array()) {
            if (!v.isObject()) continue;
            const auto o = v.toObject();
            if (!o.value("enabled").toBool(true)) continue;
            const std::string name = o.value("name").toString().toStdString();
            if (name.empty()) continue;
            OutputInfo info;
            info.name = name;
            const auto pos = o.value("position").toObject();
            info.x = pos.value("x").toInt(0);
            info.y = pos.value("y").toInt(0);
            for (const auto& mv : o.value("modes").toArray()) {
                const auto mo = mv.toObject();
                if (mo.value("current").toBool(false)) {
                    info.width = mo.value("width").toInt(0);
                    info.height = mo.value("height").toInt(0);
                    break;
                }
            }
            outputs.push_back(info);
        }
        return outputs;
    }

    static const std::regex kHeadRe(R"(^([A-Za-z0-9_.-]+)\s+\")");
    static const std::regex kModeRe(R"((\d+)x(\d+)\s+px.*\(current\))");
    static const std::regex kPosRe(R"(^Position:\s*(-?\d+),(-?\d+))");

    bool active = false;
    bool enabled = true;
    OutputInfo cur;
    auto flush = [&]() {
        if (active && enabled && !cur.name.empty()) outputs.push_back(cur);
    };

    std::istringstream iss(raw);
    std::string line;
    while (std::getline(iss, line)) {
        std::smatch m;
        if (!line.empty() && !std::isspace(static_cast<unsigned char>(line[0]))) {
            flush();
            active = false;
            enabled = true;
            cur = OutputInfo{};
            if (std::regex_search(line, m, kHeadRe)) {
                cur.name = m[1].str();
                active = true;
            }
            continue;
        }
        if (!active) continue;
        const std::string s = trim(line);
        if (s == "Enabled: no") enabled = false;
        else if (std::regex_search(s, m, kPosRe)) { cur.x = std::stoi(m[1].str()); cur.y = std::stoi(m[2].str()); }
        else if (std::regex_search(s, m, kModeRe)) { cur.width = std::stoi(m[1].str()); cur.height = std::stoi(m[2].str()); }
    }
    flush();
    return outputs;
}

std::vector<OutputInfo> parse_xrandr_outputs(const std::string& text) {
    std::vector<OutputInfo> outputs;
    static const std::regex kRe(R"(^(\S+)\s+connected\s+(primary\s+)?(\d+)x(\d+)\+(-?\d+)\+(-?\d+))");
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        std::smatch m;
        if (std::regex_search(line, m, kRe)) {
            OutputInfo info;
            info.name = m[1].str();
            info.primary = !m[2].str().empty();
            info.width = std::stoi(m[3].str());
            info.height = std::stoi(m[4].str());
            info.x = std::stoi(m[5].str());
            info.y = std::stoi(m[6].str());
            outputs.push_back(info);
        }
    }
    return outputs;
}

std::string parse_sway_touch_identifier(const std::string& text) {
    const auto doc = QJsonDocument::fromJson(QByteArray::fromStdString(text));
    if (!doc.isArray()) return {};
    for (const auto& v : doc.array()) {
        if (!v.isObject()) continue;
        const auto o = v.toObject();
        if (o.value("name").toString().toStdString() == kTouchDevName) {
            return o.value("identifier").toString().toStdString();
        }
        if (o.value("vendor").toInt(-1) == 0x057E && o.value("product").toInt(-1) == 0x0300 &&
            o.value("type").toString() == "touch") {
            return o.value("identifier").toString().toStdString();
        }
    }
    return {};
}

std::string parse_hyprctl_touch_device(const std::string& text) {
    const auto doc = QJsonDocument::fromJson(QByteArray::fromStdString(text));
    if (!doc.isObject()) return {};
    const auto root = doc.object();
    for (const char* sec : {"touch", "tablets", "mice"}) {
        for (const auto& v : root.value(sec).toArray()) {
            const std::string name = v.toObject().value("name").toString().toStdString();
            const std::string low = to_lower(name);
            if (low.find("wii-u-gamepad-touch") != std::string::npos ||
                low.find("wii u gamepad touch") != std::string::npos) {
                return name;
            }
        }
    }
    return {};
}

std::vector<std::pair<std::string, std::string>> parse_xinput_list(const std::string& text) {
    std::vector<std::pair<std::string, std::string>> out;
    static const std::regex kRe(R"(↳\s+(.+?)\s+id=(\d+)\s+\[)");
    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        std::smatch m;
        if (std::regex_search(line, m, kRe)) {
            out.emplace_back(m[2].str(), trim(m[1].str()));
        }
    }
    return out;
}

std::optional<uint64_t> parse_xwininfo_id(const std::string& text) {
    static const std::regex kRe(R"(Window id:\s+(0x[0-9a-fA-F]+|\d+))");
    std::smatch m;
    if (!std::regex_search(text, m, kRe)) return std::nullopt;
    try {
        return std::stoull(m[1].str(), nullptr, 0);
    } catch (...) {
        return std::nullopt;
    }
}

std::vector<AudioSourceInfo> parse_pactl_sources(const std::string& text) {
    std::vector<AudioSourceInfo> out;
    std::string cur_name, cur_desc;
    auto flush = [&]() {
        if (cur_name.empty()) return;
        AudioSourceInfo info;
        info.id = cur_name;
        info.description = cur_desc.empty() ? cur_name : cur_desc;
        info.is_monitor = (cur_name.size() >= 8 && cur_name.compare(cur_name.size() - 8, 8, ".monitor") == 0);
        out.push_back(info);
        cur_name.clear();
        cur_desc.clear();
    };

    std::istringstream iss(text);
    std::string line;
    while (std::getline(iss, line)) {
        const std::string s = trim(line);
        if (s.rfind("Source #", 0) == 0) {
            flush();
        } else if (s.rfind("Name:", 0) == 0) {
            cur_name = trim(s.substr(5));
        } else if (s.rfind("Description:", 0) == 0) {
            cur_desc = trim(s.substr(12));
        }
    }
    flush();
    return out;
}

bool firewalld_ports_cover(const std::string& ports_text) {
    auto covers = [&](int target) {
        std::istringstream iss(ports_text);
        std::string tok;
        while (iss >> tok) {
            const auto slash = tok.find('/');
            if (slash == std::string::npos) continue;
            if (to_lower(tok.substr(slash + 1)) != "udp") continue;
            const std::string range = tok.substr(0, slash);
            const auto dash = range.find('-');
            try {
                if (dash == std::string::npos) {
                    if (std::stoi(range) == target) return true;
                } else {
                    const int lo = std::stoi(range.substr(0, dash));
                    const int hi = std::stoi(range.substr(dash + 1));
                    if (target >= lo && target <= hi) return true;
                }
            } catch (...) {}
        }
        return false;
    };
    for (int p : {50010, 50020, 50021, 50022, 50023, 50024}) {
        if (!covers(p)) return false;
    }
    return true;
}

std::string match_output_by_geometry(const std::vector<OutputInfo>& outputs,
                                     std::optional<std::pair<int, int>> pos,
                                     std::optional<std::pair<int, int>> size) {
    if (outputs.empty()) return {};
    if (outputs.size() == 1) return outputs[0].name;

    if (pos && size) {
        for (const auto& o : outputs) {
            if (o.x == pos->first && o.y == pos->second && o.width == size->first && o.height == size->second) {
                return o.name;
            }
        }
    }
    if (pos) {
        for (const auto& o : outputs) {
            if (o.x == pos->first && o.y == pos->second) return o.name;
        }
    }
    if (size) {
        std::vector<std::string> matches;
        for (const auto& o : outputs) {
            if (o.width == size->first && o.height == size->second) matches.push_back(o.name);
        }
        if (matches.size() == 1) return matches[0];
    }
    return {};
}

// ------------------------------------------------------------------ Virtual monitor & audio sink

void LinuxVirtualMonitor::destroy() {
    if (destroyed) return;
    destroyed = true;
    if (backend == "krfb" && pid > 0) {
        const auto kpid = static_cast<pid_t>(pid);
        if (::kill(kpid, SIGTERM) == 0) {
            bool alive = true;
            for (int i = 0; i < 15; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                if (::kill(kpid, 0) != 0 && errno == ESRCH) {
                    alive = false;
                    break;
                }
            }
            if (alive) ::kill(kpid, SIGKILL);
        }
    } else if (backend == "sway" && !output_name.empty() && has_exe("swaymsg")) {
        run_cmd({"swaymsg", "output", output_name, "unplug"});
    } else if (backend == "hyprland" && !output_name.empty() && has_exe("hyprctl")) {
        run_cmd({"hyprctl", "output", "remove", output_name});
    }
}

std::unique_ptr<LinuxVirtualMonitor> create_linux_native_virtual_monitor(
    const LinuxEnvInfo& env, int width, int height, std::string& error) {
    auto de = create_linux_desktop_env();
    auto list_names = [&]() {
        std::set<std::string> names;
        for (const auto& o : de->list_outputs()) names.insert(o.name);
        return names;
    };

    if (env.desktop == "kde") {
        if (!has_exe("krfb-virtualmonitor")) {
            error = "Falta krfb-virtualmonitor (paquete krfb).";
            return nullptr;
        }
        const auto before = list_names();
        const uint16_t port = pick_free_tcp_port();
        const QString pwd = QString::number(QRandomGenerator::global()->generate64(), 16);
        const QString res = QString("%1x%2").arg(width).arg(height);

        qint64 pid = 0;
        const bool started = QProcess::startDetached(
            "krfb-virtualmonitor",
            {"--name", kVirtualName, "--resolution", res, "--scale", "1",
             "--password", pwd, "--port", QString::number(port)},
            QString(), &pid);
        if (!started || pid <= 0) {
            error = "No pude lanzar krfb-virtualmonitor.";
            return nullptr;
        }
        auto vm = std::make_unique<LinuxVirtualMonitor>();
        vm->backend = "krfb";
        vm->output_name = kVirtualName;
        vm->pid = pid;

        for (int i = 0; i < 16; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
            if (::kill(static_cast<pid_t>(pid), 0) != 0 && errno == ESRCH) {
                vm->destroyed = true;
                error = "krfb-virtualmonitor termino inesperadamente al crear el monitor virtual.";
                return nullptr;
            }
            const auto now_names = list_names();
            for (const auto& n : now_names) {
                if (!before.count(n)) {
                    vm->output_name = n;
                    return vm;
                }
            }
        }
        return vm;
    }

    if (env.desktop == "sway") {
        if (!has_exe("swaymsg")) { error = "Falta swaymsg."; return nullptr; }
        const auto before = list_names();
        const auto r = run_cmd({"swaymsg", "create_output"});
        if (!r.ok) { error = "swaymsg create_output fallo: " + r.err; return nullptr; }
        std::string found;
        for (int i = 0; i < 40 && found.empty(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            for (const auto& n : list_names()) {
                if (!before.count(n)) { found = n; break; }
            }
        }
        if (found.empty()) { error = "No aparecio la salida headless en Sway."; return nullptr; }
        run_cmd({"swaymsg", "output", found, "resolution", std::to_string(width) + "x" + std::to_string(height)});
        auto vm = std::make_unique<LinuxVirtualMonitor>();
        vm->backend = "sway";
        vm->output_name = found;
        return vm;
    }

    if (env.desktop == "hyprland") {
        if (!has_exe("hyprctl")) { error = "Falta hyprctl."; return nullptr; }
        run_cmd({"hyprctl", "output", "remove", kVirtualName});
        const auto r = run_cmd({"hyprctl", "output", "create", "headless", kVirtualName});
        if (!r.ok) { error = "hyprctl output create headless fallo: " + r.err; return nullptr; }
        run_cmd({"hyprctl", "keyword", "monitor",
                 std::string(kVirtualName) + "," + std::to_string(width) + "x" + std::to_string(height) + "@60,auto,1"});
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        auto vm = std::make_unique<LinuxVirtualMonitor>();
        vm->backend = "hyprland";
        vm->output_name = kVirtualName;
        return vm;
    }

    error = "Monitor virtual nativo externo no soportado en " + env.label + ".";
    return nullptr;
}

bool LinuxVirtualAudioSink::create(std::string& error) {
    if (!has_exe("pactl")) {
        error = "No encuentro pactl (pipewire-pulseaudio / pulseaudio-utils).";
        return false;
    }
    if (set_default) {
        const auto cur = run_cmd({"pactl", "get-default-sink"});
        if (cur.ok) prev_default = trim(cur.out);
    }
    const auto r = run_cmd({
        "pactl", "load-module", "module-null-sink",
        std::string("sink_name=") + kSinkName,
        "sink_properties=device.description=WUP-GamePad"
    });
    if (!r.ok) {
        error = "pactl load-module fallo: " + trim(r.err);
        return false;
    }
    module_id = trim(r.out);
    monitor_source = std::string(kSinkName) + ".monitor";
    if (set_default) {
        run_cmd({"pactl", "set-default-sink", kSinkName});
    }
    return true;
}

void LinuxVirtualAudioSink::destroy() {
    if (set_default && !prev_default.empty() && has_exe("pactl")) {
        run_cmd({"pactl", "set-default-sink", prev_default});
        prev_default.clear();
    }
    if (!module_id.empty() && has_exe("pactl")) {
        run_cmd({"pactl", "unload-module", module_id});
        module_id.clear();
    }
}

std::string linux_default_audio_monitor() {
    if (!has_exe("pactl")) return {};
    const auto r = run_cmd({"pactl", "get-default-sink"});
    if (!r.ok) return {};
    const std::string sink = trim(r.out);
    return sink.empty() ? std::string() : (sink + ".monitor");
}

std::optional<uint64_t> linux_pick_x11_window(std::string& error) {
    if (has_exe("xdotool")) {
        const auto r = run_cmd({"xdotool", "selectwindow"}, 60000);
        if (r.ok) {
            try { return std::stoull(trim(r.out)); } catch (...) {}
        }
        error = "Seleccion de ventana cancelada (xdotool).";
        return std::nullopt;
    }
    if (has_exe("xwininfo")) {
        const auto r = run_cmd({"xwininfo"}, 60000);
        if (r.ok) {
            if (auto id = parse_xwininfo_id(r.out)) return id;
        }
        error = "Seleccion de ventana cancelada (xwininfo).";
        return std::nullopt;
    }
    error = "En X11 hace falta 'xdotool' o 'xwininfo' para elegir una ventana (--window).";
    return std::nullopt;
}

// ------------------------------------------------------------------ LinuxDesktopEnv

namespace {

class LinuxDesktopEnv final : public IDesktopEnv {
public:
    LinuxDesktopEnv() : env_(detect_linux_environment()) {}

    DesktopCapabilities capabilities() const override {
        DesktopCapabilities c;
        c.os_name = "Linux";
        c.session_type = env_.session_type;
        c.desktop_name = env_.desktop;
        c.supports_virtual_monitor = (env_.session_type == "wayland");
        c.supports_native_virtual = (env_.desktop == "kde" || env_.desktop == "sway" || env_.desktop == "hyprland");
        c.supports_window_capture = true;
        c.supports_hw_scale = true;
        c.supports_audio_sink = has_exe("pactl");
        c.supports_per_app_audio = false;
        c.supports_touch_mapping = true;
        c.supports_remember_source = (env_.session_type == "wayland");
        return c;
    }

    std::vector<OutputInfo> list_outputs() override {
        if (env_.session_type == "x11") {
            if (has_exe("xrandr")) {
                const auto r = run_cmd({"xrandr", "--query"});
                if (r.ok) return parse_xrandr_outputs(r.out);
            }
            return {};
        }
        if (env_.desktop == "kde" && has_exe("kscreen-doctor")) {
            const auto r = run_cmd({"kscreen-doctor", "-o"});
            if (r.ok) return parse_kscreen_output_infos(r.out);
        }
        if (env_.desktop == "hyprland" && has_exe("hyprctl")) {
            const auto r = run_cmd({"hyprctl", "monitors", "-j"});
            if (r.ok) return parse_hyprctl_monitors(r.out);
        }
        if (env_.desktop == "sway" && has_exe("swaymsg")) {
            const auto r = run_cmd({"swaymsg", "-t", "get_outputs"});
            if (r.ok) return parse_sway_outputs(r.out);
        }
        if (has_exe("wlr-randr")) {
            auto r = run_cmd({"wlr-randr", "--json"});
            if (!r.ok) r = run_cmd({"wlr-randr"});
            if (r.ok) return parse_wlr_randr(r.out);
        }
        if (has_exe("xrandr")) {
            const auto r = run_cmd({"xrandr", "--query"});
            if (r.ok) return parse_xrandr_outputs(r.out);
        }
        return {};
    }

    std::vector<WindowInfo> list_windows() override {
        return {};
    }

    std::vector<AudioSourceInfo> list_audio_sources() override {
        if (!has_exe("pactl")) return {};
        const auto r = run_cmd({"pactl", "list", "sources"});
        if (!r.ok) return {};
        return parse_pactl_sources(r.out);
    }

    bool map_touch_to_output(const std::string& output_name,
                             const std::string& touch_dev_id,
                             std::string& message) override {
        if (output_name.empty()) {
            message = "No se conoce el nombre de la salida.";
            return false;
        }
        if (env_.session_type == "x11") {
            if (!has_exe("xinput")) { message = "xinput no instalado."; return false; }
            const auto lr = run_cmd({"xinput", "list", "--short"});
            if (!lr.ok) { message = "xinput list fallo."; return false; }
            std::string dev_id;
            for (const auto& [id, name] : parse_xinput_list(lr.out)) {
                if (name == kTouchDevName) { dev_id = id; break; }
            }
            if (dev_id.empty()) { message = "El tactil virtual aun no aparece en xinput."; return false; }
            const auto mr = run_cmd({"xinput", "map-to-output", dev_id, output_name});
            if (mr.ok) { message = "Tactil asignado a la salida " + output_name + " (X11 / xinput)."; return true; }
            message = "xinput map-to-output fallo.";
            return false;
        }
        if (env_.desktop == "kde") {
            if (touch_dev_id.empty()) { message = "Falta eventN del tactil para KWin."; return false; }
            QDBusMessage call = QDBusMessage::createMethodCall(
                "org.kde.KWin",
                QString("/org/kde/KWin/InputDevice/%1").arg(QString::fromStdString(touch_dev_id)),
                "org.freedesktop.DBus.Properties",
                "Set");
            call << QString("org.kde.KWin.InputDevice")
                 << QString("outputName")
                 << QVariant::fromValue(QDBusVariant(QString::fromStdString(output_name)));
            const QDBusMessage reply = QDBusConnection::sessionBus().call(call, QDBus::Block, 2000);
            if (reply.type() == QDBusMessage::ReplyMessage) {
                message = "Tactil asignado a la salida " + output_name + " (KWin).";
                return true;
            }
            message = reply.errorMessage().toStdString();
            return false;
        }
        if (env_.desktop == "sway" && has_exe("swaymsg")) {
            const auto r = run_cmd({"swaymsg", "-t", "get_inputs"});
            const std::string ident = r.ok ? parse_sway_touch_identifier(r.out) : std::string();
            if (ident.empty()) { message = "El tactil aun no aparece en Sway."; return false; }
            const auto m = run_cmd({"swaymsg", "input", ident, "map_to_output", output_name});
            if (m.ok) { message = "Tactil asignado a la salida " + output_name + " (Sway)."; return true; }
            message = "swaymsg map_to_output fallo.";
            return false;
        }
        if (env_.desktop == "hyprland" && has_exe("hyprctl")) {
            const auto r = run_cmd({"hyprctl", "devices", "-j"});
            const std::string dev = r.ok ? parse_hyprctl_touch_device(r.out) : std::string();
            if (dev.empty()) { message = "El tactil aun no aparece en Hyprland."; return false; }
            const auto m = run_cmd({"hyprctl", "keyword", "device[" + dev + "]:output", output_name});
            if (m.ok) { message = "Tactil asignado a la salida " + output_name + " (Hyprland)."; return true; }
            message = "hyprctl keyword fallo.";
            return false;
        }
        if (env_.desktop == "gnome" && has_exe("gsettings")) {
            const auto prev = run_cmd({"gsettings", "get", kGnomeTouchSchema, "output"});
            if (prev.ok) gnome_prev_touch_ = trim(prev.out);
            const std::string val = "['', '', '" + output_name + "']";
            const auto m = run_cmd({"gsettings", "set", kGnomeTouchSchema, "output", val});
            if (m.ok) { message = "Tactil asignado a la salida " + output_name + " (GNOME)."; return true; }
        }
        message = "Asignacion automatica del tactil no soportada en " + env_.label + ".";
        return false;
    }

    void unmap_touch() override {
        if (!gnome_prev_touch_.empty() && has_exe("gsettings")) {
            run_cmd({"gsettings", "set", kGnomeTouchSchema, "output", gnome_prev_touch_});
            gnome_prev_touch_.clear();
        }
    }

    std::string manual_touch_hint() const override {
        if (env_.session_type == "x11") {
            return std::string("Tactil: asignalo manualmente con: xinput map-to-output '") + kTouchDevName + "' <SALIDA>.";
        }
        if (env_.desktop == "kde") {
            return "Tactil: asignalo en Ajustes del sistema -> Dispositivos de entrada -> Pantalla tactil (o usa --touch-output NOMBRE).";
        }
        if (env_.desktop == "gnome") {
            return "Tactil: usa --touch-output NOMBRE o configuralo en gsettings org.gnome.desktop.peripherals.touchscreen.";
        }
        if (env_.desktop == "sway") {
            return "Tactil: usa --touch-output NOMBRE o 'swaymsg input type:touch map_to_output <SALIDA>'.";
        }
        if (env_.desktop == "hyprland") {
            return "Tactil: usa --touch-output NOMBRE o 'hyprctl keyword input:touchdevice:output <SALIDA>'.";
        }
        return "Tactil: configura la salida de tu compositor o pasa --touch-output NOMBRE.";
    }

    std::vector<DoctorCheck> run_doctor() override {
        std::vector<DoctorCheck> checks;

        // 1. Session
        checks.push_back({"Entorno", env_.session_type != "unknown", false, env_.label, ""});

        // 2. uinput
        const bool uinput_ok = (::access("/dev/uinput", R_OK | W_OK) == 0);
        checks.push_back({
            "/dev/uinput", uinput_ok, false,
            uinput_ok ? "Lectura y escritura disponibles" : "Sin acceso a /dev/uinput",
            uinput_ok ? "" : "Instala config/99-wup-uinput.rules y ejecuta: sudo modprobe uinput"
        });

        // 3. Portal ScreenCast (Wayland)
        if (env_.session_type == "wayland") {
            QDBusMessage call = QDBusMessage::createMethodCall(
                "org.freedesktop.portal.Desktop",
                "/org/freedesktop/portal/desktop",
                "org.freedesktop.DBus.Properties",
                "Get");
            call << QString("org.freedesktop.portal.ScreenCast") << QString("AvailableSourceTypes");
            const QDBusMessage rep = QDBusConnection::sessionBus().call(call, QDBus::Block, 2000);
            const bool ok = (rep.type() == QDBusMessage::ReplyMessage && !rep.arguments().isEmpty());
            checks.push_back({
                "Portal ScreenCast", ok, false,
                ok ? "Disponible en D-Bus" : "No responde en D-Bus",
                ok ? "" : ("Instala xdg-desktop-portal y " + env_.portal_backend)
            });
        }

        // 4. Audio pactl
        const bool pactl_ok = has_exe("pactl");
        checks.push_back({
            "Audio (pactl)", pactl_ok, !pactl_ok,
            pactl_ok ? "Disponible (salida virtual soportada)" : "pactl no encontrado (salida virtual no disponible)",
            pactl_ok ? "" : "Instala pipewire-pulseaudio o pulseaudio-utils"
        });

        // 5. DSU UDP port 26760
        int fd = socket(AF_INET, SOCK_DGRAM, 0);
        bool dsu_free = false;
        if (fd >= 0) {
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_port = htons(kDsuPort);
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            dsu_free = (bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0);
            ::close(fd);
        }
        checks.push_back({
            "Puerto DSU (26760/udp)", dsu_free, !dsu_free,
            dsu_free ? "Libre" : "En uso (otra instancia o servidor DSU activo)",
            ""
        });

        // 6. Firewall (firewalld)
        if (has_exe("firewall-cmd")) {
            const auto st = run_cmd({"firewall-cmd", "--state"});
            if (st.ok && trim(st.out) == "running") {
                const auto ports = run_cmd({"firewall-cmd", "--list-ports"});
                const bool cov = ports.ok && firewalld_ports_cover(ports.out);
                checks.push_back({
                    "Firewall (firewalld)", cov, !cov,
                    cov ? "Puertos UDP del GamePad abiertos" : "firewalld activo; comprueba puertos 50010-50024/udp",
                    cov ? "" : "sudo firewall-cmd --add-port=50010-50024/udp"
                });
            }
        }
        return checks;
    }

    void cleanup_leftovers(LogCallback on_log) override {
        if (has_exe("pkill")) {
            run_cmd({"pkill", "-f", "krfb-virtualmonitor.*WUP-GamePad"});
        }
        if (env_.desktop == "hyprland" && has_exe("hyprctl")) {
            run_cmd({"hyprctl", "output", "remove", kVirtualName});
        }
        if (has_exe("pactl")) {
            const auto r = run_cmd({"pactl", "list", "short", "modules"});
            if (r.ok) {
                std::istringstream iss(r.out);
                std::string line;
                while (std::getline(iss, line)) {
                    if (line.find(kSinkName) != std::string::npos) {
                        std::istringstream lss(line);
                        std::string mod_id;
                        if (lss >> mod_id) {
                            run_cmd({"pactl", "unload-module", mod_id});
                            if (on_log) on_log("Eliminada salida de audio virtual residual (modulo " + mod_id + ").");
                        }
                    }
                }
            }
        }
        if (on_log) on_log("Limpieza completada.");
    }

private:
    LinuxEnvInfo env_;
    std::string gnome_prev_touch_;
};

} // namespace

std::unique_ptr<IDesktopEnv> create_linux_desktop_env() {
    return std::make_unique<LinuxDesktopEnv>();
}

} // namespace wup
