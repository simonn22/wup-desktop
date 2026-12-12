// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include "core/config.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

namespace wup {

namespace {

std::string fmt_g(double v) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << v;
    return oss.str();
}

QJsonObject to_json(const Config& c) {
    QJsonObject o;
    o["mode"] = QString::fromStdString(c.mode);
    o["remember_source"] = c.remember_source;
    o["hw_scale"] = c.hw_scale;
    o["video_kbps"] = c.video_kbps;
    o["video_crf"] = c.video_crf;
    o["input_hz"] = c.input_hz;
    o["abxy_letters"] = c.abxy_letters;
    o["touch"] = c.touch;
    o["screen_off"] = c.screen_off;
    o["reconnect"] = c.reconnect;
    o["desktop_controls"] = c.desktop_controls;
    o["desktop_key"] = QString::fromStdString(c.desktop_key);
    o["language"] = QString::fromStdString(c.language);
    o["minimize_to_tray"] = c.minimize_to_tray;
    o["audio"] = c.audio;
    o["audio_sink"] = c.audio_sink;
    o["audio_sink_default"] = c.audio_sink_default;
    o["audio_device"] = QString::fromStdString(c.audio_device);
    o["rumble_test"] = c.rumble_test;
    o["rumble_strength"] = c.rumble_strength;
    o["input"] = c.input;
    o["image"] = QString::fromStdString(c.image);
    o["gyro_scale"] = c.gyro_scale;
    o["gyro_deadzone"] = c.gyro_deadzone;
    o["stick_deadzone"] = c.stick_deadzone;
    o["axis_map"] = QString::fromStdString(c.axis_map);
    o["accel_map"] = QString::fromStdString(c.accel_map);
    o["gyro_flip"] = QString::fromStdString(c.gyro_flip);
    o["accel_flip"] = QString::fromStdString(c.accel_flip);
    o["capture_output"] = QString::fromStdString(c.capture_output);
    o["touch_output"] = QString::fromStdString(c.touch_output);
    return o;
}

void apply_json_obj(Config& c, const QJsonObject& o) {
    auto get_bool = [&](const char* k, bool& dst) {
        auto v = o.value(k);
        if (v.isBool()) dst = v.toBool();
    };
    auto get_int = [&](const char* k, int& dst) {
        auto v = o.value(k);
        if (v.isDouble()) dst = v.toInt();
    };
    auto get_double = [&](const char* k, double& dst) {
        auto v = o.value(k);
        if (v.isDouble()) dst = v.toDouble();
    };
    auto get_str = [&](const char* k, std::string& dst) {
        auto v = o.value(k);
        if (v.isString()) dst = v.toString().toStdString();
    };

    get_str("mode", c.mode);
    get_bool("remember_source", c.remember_source);
    get_bool("hw_scale", c.hw_scale);
    get_int("video_kbps", c.video_kbps);
    get_int("video_crf", c.video_crf);
    get_int("input_hz", c.input_hz);
    get_bool("abxy_letters", c.abxy_letters);
    get_bool("touch", c.touch);
    get_bool("screen_off", c.screen_off);
    get_bool("reconnect", c.reconnect);
    get_bool("desktop_controls", c.desktop_controls);
    get_str("desktop_key", c.desktop_key);
    get_str("language", c.language);
    get_bool("minimize_to_tray", c.minimize_to_tray);
    get_bool("audio", c.audio);
    get_bool("audio_sink", c.audio_sink);
    get_bool("audio_sink_default", c.audio_sink_default);
    get_str("audio_device", c.audio_device);
    get_bool("rumble_test", c.rumble_test);
    get_int("rumble_strength", c.rumble_strength);
    get_bool("input", c.input);
    get_str("image", c.image);
    get_double("gyro_scale", c.gyro_scale);
    get_double("gyro_deadzone", c.gyro_deadzone);
    get_double("stick_deadzone", c.stick_deadzone);
    get_str("axis_map", c.axis_map);
    get_str("accel_map", c.accel_map);
    get_str("gyro_flip", c.gyro_flip);
    get_str("accel_flip", c.accel_flip);
    get_str("capture_output", c.capture_output);
    get_str("touch_output", c.touch_output);
}

} // namespace

std::string Config::default_config_dir() {
#ifdef _WIN32
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (base.isEmpty()) base = QDir::homePath() + "/AppData/Roaming/wup-desktop";
    return base.toStdString();
#else
    const QByteArray xdg = qgetenv("XDG_CONFIG_HOME");
    if (!xdg.isEmpty()) return QString::fromLocal8Bit(xdg).toStdString() + "/wup-desktop";
    return (QDir::homePath() + "/.config/wup-desktop").toStdString();
#endif
}

std::string Config::default_config_path() {
    return QDir(QString::fromStdString(default_config_dir())).filePath("config.json").toStdString();
}

std::string Config::default_profiles_dir() {
    return QDir(QString::fromStdString(default_config_dir())).filePath("profiles").toStdString();
}

std::string Config::default_defaults_path() {
    QStringList candidates;
    if (QCoreApplication::instance()) {
        const QString appDir = QCoreApplication::applicationDirPath();
        candidates << QDir(appDir).filePath("config/defaults.json");
        candidates << QDir(appDir).filePath("../config/defaults.json");
        candidates << QDir(appDir).filePath("../../config/defaults.json");
    }
    candidates << QDir::current().filePath("config/defaults.json");
    for (const auto& p : candidates) {
        if (QFileInfo::exists(p)) return p.toStdString();
    }
    return QDir::current().filePath("config/defaults.json").toStdString();
}

std::string Config::default_ctrl_endpoint() {
    return "wup-desktop-ctrl";
}

bool Config::is_valid_mode(const std::string& m) {
    return m == "monitor" || m == "window" || m == "virtual" || m == "native" || m == "gamepad";
}

bool Config::is_valid_axes_flip(const std::string& s) {
    bool seen[3] = {false, false, false};
    for (char c : s) {
        if (c < 'x' || c > 'z') return false;
        const size_t idx = static_cast<size_t>(c - 'x');
        if (seen[idx]) return false;
        seen[idx] = true;
    }
    return true;
}

bool Config::is_valid_axis_map(const std::string& s) {
    if (s.size() != 3) return false;
    for (char c : s) {
        if (c < 'x' || c > 'z') return false;
    }
    return true;
}

bool Config::overlay_json_file(const std::string& path) {
    if (path.empty()) return false;
    QFile f(QString::fromStdString(path));
    if (!f.open(QIODevice::ReadOnly)) return false;
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return false;
    apply_json_obj(*this, doc.object());
    return true;
}

Config Config::load(const std::string& path, const std::string& defaults_path) {
    Config cfg;
    cfg.overlay_json_file(defaults_path.empty() ? default_defaults_path() : defaults_path);
    cfg.overlay_json_file(path.empty() ? default_config_path() : path);
    if (!is_valid_mode(cfg.mode)) cfg.mode = "monitor";
    return cfg;
}

bool Config::save(const std::string& path) const {
    const QString target = QString::fromStdString(path.empty() ? default_config_path() : path);
    QDir().mkpath(QFileInfo(target).absolutePath());
    QSaveFile f(target);
    if (!f.open(QIODevice::WriteOnly)) return false;
    const QJsonDocument doc(to_json(*this));
    if (f.write(doc.toJson(QJsonDocument::Indented)) < 0) return false;
    return f.commit();
}

bool Config::save_motion_defaults(const std::string& defaults_path) const {
    const QString target = QString::fromStdString(defaults_path.empty() ? default_defaults_path() : defaults_path);
    QJsonObject obj;
    {
        QFile in(target);
        if (in.open(QIODevice::ReadOnly)) {
            const QJsonDocument d = QJsonDocument::fromJson(in.readAll());
            if (d.isObject()) obj = d.object();
        }
    }
    obj["axis_map"] = QString::fromStdString(axis_map);
    obj["accel_map"] = QString::fromStdString(accel_map);
    obj["accel_flip"] = QString::fromStdString(accel_flip);
    obj["gyro_flip"] = QString::fromStdString(gyro_flip);
    obj["gyro_scale"] = std::round(gyro_scale * 10.0) / 10.0;

    QDir().mkpath(QFileInfo(target).absolutePath());
    QSaveFile out(target);
    if (!out.open(QIODevice::WriteOnly)) return false;
    if (out.write(QJsonDocument(obj).toJson(QJsonDocument::Indented)) < 0) return false;
    return out.commit();
}

const std::vector<BuiltinPreset>& Config::builtin_presets() {
    static const std::vector<BuiltinPreset> kPresets = {
        {"cemu", "CEMU / Wii U (monitor virtual + táctil + audio + letras Nintendo)"},
        {"steam", "Solo mando + auriculares (pantalla apagada + Xbox + audio exclusivo)"},
        {"second_screen", "Segunda pantalla / Escritorio (monitor virtual + táctil + controles)"},
    };
    return kPresets;
}

bool Config::apply_builtin_preset(const std::string& id) {
    if (id == "cemu") {
        mode = "virtual";
        input = true;
        touch = true;
        abxy_letters = true;
        audio = true;
        audio_sink = true;
        audio_sink_default = false;
        desktop_controls = true;
        screen_off = false;
        return true;
    }
    if (id == "steam") {
        mode = "gamepad";
        input = true;
        touch = false;
        abxy_letters = false;
        audio = true;
        audio_sink = true;
        audio_sink_default = true;
        desktop_controls = true;
        screen_off = true;
        return true;
    }
    if (id == "second_screen") {
        mode = "virtual";
        input = true;
        touch = true;
        abxy_letters = false;
        audio = false;
        audio_sink = false;
        audio_sink_default = false;
        desktop_controls = true;
        screen_off = false;
        return true;
    }
    return false;
}

std::string profile_slug(const std::string& name) {
    std::string trimmed = name;
    while (!trimmed.empty() && (trimmed.front() == ' ' || trimmed.front() == '\t')) trimmed.erase(trimmed.begin());
    while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t')) trimmed.pop_back();

    std::string out;
    bool prev_bad = false;
    for (unsigned char ch : trimmed) {
        const bool ok = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                        (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == ' ' || ch == '-';
        if (ok) {
            out.push_back(static_cast<char>(ch));
            prev_bad = false;
        } else if (!prev_bad) {
            out.push_back('_');
            prev_bad = true;
        }
    }
    while (!out.empty() && (out.front() == '.' || out.front() == ' ')) out.erase(out.begin());
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
    return out;
}

std::vector<std::string> list_profiles(const std::string& profiles_dir) {
    const QString dirPath = QString::fromStdString(profiles_dir.empty() ? Config::default_profiles_dir() : profiles_dir);
    QDir dir(dirPath);
    if (!dir.exists()) return {};
    const QStringList entries = dir.entryList({"*.json"}, QDir::Files, QDir::Name);
    std::vector<std::string> out;
    for (const auto& e : entries) {
        if (e.startsWith('.')) continue;
        out.push_back(e.left(e.size() - 5).toStdString());
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string save_profile(const std::string& name, const Config& cfg, const std::string& profiles_dir) {
    const std::string slug = profile_slug(name);
    if (slug.empty()) return {};
    const QString dirPath = QString::fromStdString(profiles_dir.empty() ? Config::default_profiles_dir() : profiles_dir);
    const QString filePath = QDir(dirPath).filePath(QString::fromStdString(slug + ".json"));
    if (!cfg.save(filePath.toStdString())) return {};
    return slug;
}

std::optional<Config> load_profile(const std::string& name,
                                   const std::optional<Config>& base_cfg,
                                   const std::string& profiles_dir) {
    Config cfg = base_cfg.has_value() ? *base_cfg : Config::load();
    const std::string slug = profile_slug(name);
    if (!slug.empty()) {
        const QString dirPath = QString::fromStdString(profiles_dir.empty() ? Config::default_profiles_dir() : profiles_dir);
        const QString filePath = QDir(dirPath).filePath(QString::fromStdString(slug + ".json"));
        if (QFileInfo::exists(filePath)) {
            cfg.overlay_json_file(filePath.toStdString());
            if (!Config::is_valid_mode(cfg.mode)) cfg.mode = "monitor";
            return cfg;
        }
    }
    if (cfg.apply_builtin_preset(name)) {
        return cfg;
    }
    return std::nullopt;
}

bool delete_profile(const std::string& name, const std::string& profiles_dir) {
    const std::string slug = profile_slug(name);
    if (slug.empty()) return false;
    const QString dirPath = QString::fromStdString(profiles_dir.empty() ? Config::default_profiles_dir() : profiles_dir);
    const QString filePath = QDir(dirPath).filePath(QString::fromStdString(slug + ".json"));
    return QFile::remove(filePath);
}

std::vector<std::string> live_config_commands(const Config& cfg) {
    std::vector<std::string> cmds;
    cmds.push_back("stick-deadzone " + fmt_g(std::clamp(cfg.stick_deadzone, 0.0, 0.9)));
    cmds.push_back("gyro-deadzone " + fmt_g(std::max(0.0, cfg.gyro_deadzone)));
    cmds.push_back(std::string("abxy-letters ") + (cfg.abxy_letters ? "1" : "0"));
    cmds.push_back("rumble-strength " + std::to_string(std::clamp(cfg.rumble_strength, 0, 100)));
    if (cfg.gyro_scale > 1.0) {
        cmds.push_back("gyro-scale " + fmt_g(cfg.gyro_scale));
    }
    if (Config::is_valid_axis_map(cfg.axis_map)) {
        cmds.push_back("axis-map " + cfg.axis_map);
    }
    if (Config::is_valid_axis_map(cfg.accel_map)) {
        cmds.push_back("accel-map " + cfg.accel_map);
    } else {
        cmds.push_back("accel-map same");
    }
    cmds.push_back("gyro-flip " + ((!cfg.gyro_flip.empty() && Config::is_valid_axes_flip(cfg.gyro_flip)) ? cfg.gyro_flip : "none"));
    cmds.push_back("accel-flip " + ((!cfg.accel_flip.empty() && Config::is_valid_axes_flip(cfg.accel_flip)) ? cfg.accel_flip : "none"));
    return cmds;
}

std::vector<std::string> pressed_button_names(uint32_t mask) {
    static const std::pair<uint32_t, const char*> kMap[] = {
        {0x8000, "A"}, {0x4000, "B"}, {0x2000, "X"}, {0x1000, "Y"},
        {0x0800, "←"}, {0x0400, "→"}, {0x0200, "↑"}, {0x0100, "↓"},
        {0x0080, "ZL"}, {0x0040, "ZR"}, {0x0020, "L"}, {0x0010, "R"},
        {0x0008, "+"}, {0x0004, "−"}, {0x0002, "HOME"},
        {0x10000, "L3"}, {0x20000, "R3"}, {0x40000, "TV"},
    };
    std::vector<std::string> out;
    for (const auto& [bit, name] : kMap) {
        if (mask & bit) out.emplace_back(name);
    }
    return out;
}

} // namespace wup
