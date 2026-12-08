// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
//
// Linux video & audio capture using:
//   - QtDBus for org.freedesktop.portal.ScreenCast (Wayland PipeWire FD + node id + restore_token)
//   - Direct GStreamer C API with appsink (in-memory zero-pipe frame/audio delivery)
//     Supports both compile-time <gst/gst.h> (when WUP_HAVE_GSTREAMER_DEV is defined) and
//     runtime dlopen("libgstreamer-1.0.so.0" / "libgstapp-1.0.so.0") so no -devel headers are required!
#include "platform/linux/linux_desktop.h"
#include "core/config.h"
#include "core/padmap.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include <dlfcn.h>
#include <unistd.h>

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusUnixFileDescriptor>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QRandomGenerator>
#include <QTimer>

#ifdef WUP_HAVE_GSTREAMER_DEV
#  include <gst/gst.h>
#  include <gst/app/gstappsink.h>
#endif

namespace wup {

namespace {

// ------------------------------------------------------------------ GStreamer dynamic/static bridge
#ifndef WUP_HAVE_GSTREAMER_DEV
struct GstElement;
struct GstBus;
struct GstMessage;
struct GstSample;
struct GstBuffer;
struct GstCaps;
struct GstStructure;
struct GstElementFactory;
struct GError { uint32_t domain; int code; char* message; };

struct GstMapInfo {
    void* memory;
    int flags;
    uint8_t* data;
    size_t size;
    size_t maxsize;
    void* user_data[4];
    void* _gst_reserved[4];
};

constexpr int GST_STATE_NULL = 1;
constexpr int GST_STATE_PLAYING = 4;
constexpr int GST_MAP_READ = 1;
constexpr uint32_t GST_MESSAGE_ERROR = 1u << 1;
constexpr uint32_t GST_MESSAGE_EOS = 1u << 0;
constexpr uint64_t GST_MSECOND = 1000000ull;

struct GstApi {
    bool loaded = false;
    bool initialized = false;
    void* h_gst = nullptr;
    void* h_app = nullptr;
    void* h_gobj = nullptr;
    void* h_glib = nullptr;

    int (*gst_init_check)(int*, char***, GError**) = nullptr;
    GstElement* (*gst_parse_launch)(const char*, GError**) = nullptr;
    GstElementFactory* (*gst_element_factory_find)(const char*) = nullptr;
    void (*gst_object_unref)(void*) = nullptr;
    GstElement* (*gst_bin_get_by_name)(GstElement*, const char*) = nullptr;
    int (*gst_element_set_state)(GstElement*, int) = nullptr;
    GstBus* (*gst_element_get_bus)(GstElement*) = nullptr;
    GstMessage* (*gst_bus_pop_filtered)(GstBus*, uint32_t) = nullptr;
    void (*gst_message_parse_error)(GstMessage*, GError**, char**) = nullptr;
    void (*gst_mini_object_unref)(void*) = nullptr;
    GstSample* (*gst_app_sink_try_pull_sample)(GstElement*, uint64_t) = nullptr;
    GstBuffer* (*gst_sample_get_buffer)(GstSample*) = nullptr;
    GstCaps* (*gst_sample_get_caps)(GstSample*) = nullptr;
    GstStructure* (*gst_caps_get_structure)(const GstCaps*, unsigned) = nullptr;
    int (*gst_structure_get_int)(const GstStructure*, const char*, int*) = nullptr;
    int (*gst_buffer_map)(GstBuffer*, GstMapInfo*, int) = nullptr;
    void (*gst_buffer_unmap)(GstBuffer*, GstMapInfo*) = nullptr;
    void (*g_object_set)(void*, const char*, ...) = nullptr;
    void (*g_error_free)(GError*) = nullptr;
    void (*g_free)(void*) = nullptr;

    bool ensure_init(std::string& err) {
        if (initialized) return true;
        if (!loaded) {
            h_gst = dlopen("libgstreamer-1.0.so.0", RTLD_LAZY);
            h_app = dlopen("libgstapp-1.0.so.0", RTLD_LAZY);
            h_gobj = dlopen("libgobject-2.0.so.0", RTLD_LAZY);
            h_glib = dlopen("libglib-2.0.so.0", RTLD_LAZY);
            if (!h_gst || !h_app || !h_gobj || !h_glib) {
                err = "Faltan librerias de GStreamer (libgstreamer-1.0.so.0 / libgstapp-1.0.so.0).";
                return false;
            }
            auto sym = [](void* h, const char* name) { return dlsym(h, name); };
            gst_init_check = reinterpret_cast<decltype(gst_init_check)>(sym(h_gst, "gst_init_check"));
            gst_parse_launch = reinterpret_cast<decltype(gst_parse_launch)>(sym(h_gst, "gst_parse_launch"));
            gst_element_factory_find = reinterpret_cast<decltype(gst_element_factory_find)>(sym(h_gst, "gst_element_factory_find"));
            gst_object_unref = reinterpret_cast<decltype(gst_object_unref)>(sym(h_gst, "gst_object_unref"));
            gst_bin_get_by_name = reinterpret_cast<decltype(gst_bin_get_by_name)>(sym(h_gst, "gst_bin_get_by_name"));
            gst_element_set_state = reinterpret_cast<decltype(gst_element_set_state)>(sym(h_gst, "gst_element_set_state"));
            gst_element_get_bus = reinterpret_cast<decltype(gst_element_get_bus)>(sym(h_gst, "gst_element_get_bus"));
            gst_bus_pop_filtered = reinterpret_cast<decltype(gst_bus_pop_filtered)>(sym(h_gst, "gst_bus_pop_filtered"));
            gst_message_parse_error = reinterpret_cast<decltype(gst_message_parse_error)>(sym(h_gst, "gst_message_parse_error"));
            gst_mini_object_unref = reinterpret_cast<decltype(gst_mini_object_unref)>(sym(h_gst, "gst_mini_object_unref"));
            gst_app_sink_try_pull_sample = reinterpret_cast<decltype(gst_app_sink_try_pull_sample)>(sym(h_app, "gst_app_sink_try_pull_sample"));
            gst_sample_get_buffer = reinterpret_cast<decltype(gst_sample_get_buffer)>(sym(h_gst, "gst_sample_get_buffer"));
            gst_sample_get_caps = reinterpret_cast<decltype(gst_sample_get_caps)>(sym(h_gst, "gst_sample_get_caps"));
            gst_caps_get_structure = reinterpret_cast<decltype(gst_caps_get_structure)>(sym(h_gst, "gst_caps_get_structure"));
            gst_structure_get_int = reinterpret_cast<decltype(gst_structure_get_int)>(sym(h_gst, "gst_structure_get_int"));
            gst_buffer_map = reinterpret_cast<decltype(gst_buffer_map)>(sym(h_gst, "gst_buffer_map"));
            gst_buffer_unmap = reinterpret_cast<decltype(gst_buffer_unmap)>(sym(h_gst, "gst_buffer_unmap"));
            g_object_set = reinterpret_cast<decltype(g_object_set)>(sym(h_gobj, "g_object_set"));
            g_error_free = reinterpret_cast<decltype(g_error_free)>(sym(h_glib, "g_error_free"));
            g_free = reinterpret_cast<decltype(g_free)>(sym(h_glib, "g_free"));

            if (!gst_init_check || !gst_parse_launch || !gst_app_sink_try_pull_sample ||
                !gst_sample_get_buffer || !gst_buffer_map || !gst_buffer_unmap) {
                err = "Simbolos de GStreamer incompletos.";
                return false;
            }
            loaded = true;
        }
        GError* gerr = nullptr;
        if (!gst_init_check(nullptr, nullptr, &gerr)) {
            if (gerr) {
                err = gerr->message ? gerr->message : "gst_init_check fallo";
                g_error_free(gerr);
            }
            return false;
        }
        initialized = true;
        return true;
    }

    bool has_factory(const char* name) {
        if (!gst_element_factory_find) return false;
        auto* f = gst_element_factory_find(name);
        if (f) { gst_object_unref(f); return true; }
        return false;
    }
};

GstApi& gst_api() {
    static GstApi api;
    return api;
}
#else
struct GstApi {
    bool initialized = false;
    bool ensure_init(std::string& err) {
        if (initialized) return true;
        GError* gerr = nullptr;
        if (!gst_init_check(nullptr, nullptr, &gerr)) {
            if (gerr) {
                err = gerr->message ? gerr->message : "gst_init_check fallo";
                g_error_free(gerr);
            }
            return false;
        }
        initialized = true;
        return true;
    }
    bool has_factory(const char* name) {
        auto* f = gst_element_factory_find(name);
        if (f) { gst_object_unref(f); return true; }
        return false;
    }
};
GstApi& gst_api() { static GstApi api; return api; }
#endif

std::string build_scale_stage(bool use_hw) {
    auto& g = gst_api();
    const std::string rate = g.has_factory("videorate") ? "videorate drop-only=true max-rate=60 ! " : "";
    std::string sc;
    if (use_hw && g.has_factory("vapostproc")) {
        sc = "vapostproc add-borders=true";
    } else if (g.has_factory("videoconvertscale")) {
        sc = "videoconvertscale add-borders=true method=bilinear n-threads=0 dither=none";
    } else {
        sc = "videoscale add-borders=true method=bilinear n-threads=0 ! videoconvert n-threads=0 dither=none";
    }
    return rate + sc;
}

// ------------------------------------------------------------------ xdg-desktop-portal ScreenCast via QtDBus

struct PortalStream {
    uint32_t node_id = 0;
    int pw_fd = -1;
    std::string session_handle;
    int pos_x = 0, pos_y = 0;
    bool has_pos = false;
    int width = 0, height = 0;
    bool has_size = false;
};

} // namespace

// Namespace-scope QObject so AUTOMOC handles it cleanly:
class PortalSignalReceiver : public QObject {
    Q_OBJECT
public:
    uint32_t code = 2;
    QVariantMap results;
    bool got = false;
    QEventLoop loop;

public slots:
    void onPortalResponse(uint32_t response_code, const QVariantMap& res) {
        code = response_code;
        results = res;
        got = true;
        loop.quit();
    }
};

namespace {

uint32_t portal_get_uint_prop(const char* prop, uint32_t def_val) {
    QDBusMessage call = QDBusMessage::createMethodCall(
        "org.freedesktop.portal.Desktop",
        "/org/freedesktop/portal/desktop",
        "org.freedesktop.DBus.Properties",
        "Get");
    call << QString("org.freedesktop.portal.ScreenCast") << QString::fromUtf8(prop);
    const QDBusMessage rep = QDBusConnection::sessionBus().call(call, QDBus::Block, 3000);
    if (rep.type() != QDBusMessage::ReplyMessage || rep.arguments().isEmpty()) return def_val;
    const QDBusVariant dv = rep.arguments().at(0).value<QDBusVariant>();
    return dv.variant().toUInt();
}

bool run_portal_call(const QString& method,
                     const QList<QVariant>& args,
                     const QString& token,
                     QVariantMap& out_results,
                     std::string& error) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        error = "No se pudo conectar al bus D-Bus de sesion.";
        return false;
    }
    QString sender = bus.baseService();
    if (sender.startsWith(':')) sender.remove(0, 1);
    sender.replace('.', '_');
    const QString req_path = QString("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);

    PortalSignalReceiver recv;
    bus.connect("org.freedesktop.portal.Desktop", req_path,
                "org.freedesktop.portal.Request", "Response",
                &recv, SLOT(onPortalResponse(uint32_t,QVariantMap)));

    QDBusMessage call = QDBusMessage::createMethodCall(
        "org.freedesktop.portal.Desktop",
        "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.ScreenCast",
        method);
    call.setArguments(args);
    const QDBusMessage rep = bus.call(call, QDBus::Block, 5000);
    if (rep.type() == QDBusMessage::ErrorMessage) {
        error = "Portal " + method.toStdString() + ": " + rep.errorMessage().toStdString();
        return false;
    }
    if (!recv.got) {
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &recv.loop, &QEventLoop::quit);
        timer.start(120000);
        recv.loop.exec();
    }
    if (!recv.got || recv.code != 0) {
        error = "El portal rechazo " + method.toStdString() + " (cancelaste el dialogo?).";
        return false;
    }
    out_results = recv.results;
    return true;
}

bool open_wayland_screencast(uint32_t source_type,
                             bool remember,
                             const std::string& token_path,
                             PortalStream& out,
                             std::string& error) {
    const uint32_t avail = portal_get_uint_prop("AvailableSourceTypes", 0);
    if (avail == 0) {
        error = "El portal ScreenCast no esta disponible en D-Bus.";
        return false;
    }
    if ((avail & source_type) == 0) {
        error = "Tu portal de escritorio no ofrece ese tipo de fuente.";
        return false;
    }

    const uint32_t portal_ver = portal_get_uint_prop("version", 1);
    const uint32_t cursor_modes = portal_get_uint_prop("AvailableCursorModes", 2);
    const uint64_t rnd = QRandomGenerator::global()->generate64();

    // 1. CreateSession
    const QString tok1 = QString("wup_%1_1").arg(rnd, 0, 16);
    const QString sess_tok = QString("wup_s_%1").arg(rnd, 0, 16);
    QVariantMap create_opts;
    create_opts["handle_token"] = tok1;
    create_opts["session_handle_token"] = sess_tok;

    QVariantMap res;
    if (!run_portal_call("CreateSession", {create_opts}, tok1, res, error)) return false;
    const QString session_handle = res.value("session_handle").toString();
    if (session_handle.isEmpty()) {
        error = "El portal no devolvio session_handle.";
        return false;
    }
    out.session_handle = session_handle.toStdString();

    // 2. SelectSources
    const QString tok2 = QString("wup_%1_2").arg(rnd, 0, 16);
    QVariantMap sel_opts;
    sel_opts["handle_token"] = tok2;
    sel_opts["types"] = source_type;
    sel_opts["multiple"] = false;
    if (cursor_modes & 2u) sel_opts["cursor_mode"] = 2u;
    else if (cursor_modes & 1u) sel_opts["cursor_mode"] = 1u;

    if (portal_ver >= 4) {
        sel_opts["persist_mode"] = (remember && !token_path.empty()) ? 2u : 0u;
        if (remember && !token_path.empty()) {
            QFile tf(QString::fromStdString(token_path));
            if (tf.open(QIODevice::ReadOnly)) {
                const QString saved = QString::fromUtf8(tf.readAll()).trimmed();
                if (!saved.isEmpty()) sel_opts["restore_token"] = saved;
            }
        }
    }
    if (!run_portal_call("SelectSources",
                         {QVariant::fromValue(QDBusObjectPath(session_handle)), sel_opts},
                         tok2, res, error)) {
        return false;
    }

    // 3. Start
    const QString tok3 = QString("wup_%1_3").arg(rnd, 0, 16);
    QVariantMap start_opts;
    start_opts["handle_token"] = tok3;
    if (!run_portal_call("Start",
                         {QVariant::fromValue(QDBusObjectPath(session_handle)), QString(), start_opts},
                         tok3, res, error)) {
        return false;
    }

    if (portal_ver >= 4 && remember && !token_path.empty()) {
        const QString rtok = res.value("restore_token").toString();
        if (!rtok.isEmpty()) {
            QDir().mkpath(QFileInfo(QString::fromStdString(token_path)).absolutePath());
            QFile tf(QString::fromStdString(token_path));
            if (tf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                tf.write(rtok.toUtf8());
            }
        }
    }

    // Parse streams: a(ua{sv})
    const QVariant streams_var = res.value("streams");
    if (!streams_var.isValid()) {
        error = "El portal no devolvio ningun flujo de video.";
        return false;
    }
    const QDBusArgument streams_arg = streams_var.value<QDBusArgument>();
    bool found_stream = false;
    streams_arg.beginArray();
    if (!streams_arg.atEnd()) {
        streams_arg.beginStructure();
        uint32_t node = 0;
        QVariantMap props;
        streams_arg >> node >> props;
        streams_arg.endStructure();
        out.node_id = node;
        found_stream = true;

        if (props.contains("size")) {
            const QDBusArgument sa = props.value("size").value<QDBusArgument>();
            sa.beginStructure();
            sa >> out.width >> out.height;
            sa.endStructure();
            out.has_size = (out.width > 0 && out.height > 0);
        }
        if (props.contains("position")) {
            const QDBusArgument pa = props.value("position").value<QDBusArgument>();
            pa.beginStructure();
            pa >> out.pos_x >> out.pos_y;
            pa.endStructure();
            out.has_pos = true;
        }
    }
    streams_arg.endArray();
    if (!found_stream) {
        error = "El portal devolvio una lista de flujos vacia.";
        return false;
    }

    // 4. OpenPipeWireRemote -> QDBusUnixFileDescriptor
    QDBusMessage open_call = QDBusMessage::createMethodCall(
        "org.freedesktop.portal.Desktop",
        "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.ScreenCast",
        "OpenPipeWireRemote");
    open_call << QVariant::fromValue(QDBusObjectPath(session_handle)) << QVariantMap{};
    const QDBusMessage open_rep = QDBusConnection::sessionBus().call(open_call, QDBus::Block, 5000);
    if (open_rep.type() != QDBusMessage::ReplyMessage || open_rep.arguments().isEmpty()) {
        error = "OpenPipeWireRemote fallo: " + open_rep.errorMessage().toStdString();
        return false;
    }
    const QDBusUnixFileDescriptor ufd = open_rep.arguments().at(0).value<QDBusUnixFileDescriptor>();
    if (!ufd.isValid()) {
        error = "Descriptor PipeWire invalido.";
        return false;
    }
    out.pw_fd = ::dup(ufd.fileDescriptor());
    return out.pw_fd >= 0;
}

// ------------------------------------------------------------------ LinuxVideoCapture

class LinuxVideoCapture final : public IVideoCapture {
public:
    ~LinuxVideoCapture() override { stop(); }

    bool start(const VideoCaptureConfig& cfg,
               VideoFrameCallback on_frame,
               LogCallback on_log) override {
        stop();
        std::string err;
        auto& g = gst_api();
        if (!g.ensure_init(err)) {
            if (on_log) on_log("GStreamer no disponible: " + err);
            return false;
        }

        const LinuxEnvInfo env = detect_linux_environment();
        std::string pipe_desc;
        int src_w = 0, src_h = 0;

        if (env.session_type == "x11") {
            const std::string scale = build_scale_stage(cfg.hw_scale);
            std::string src = "ximagesrc name=vsrc use-damage=false show-pointer=true";
            if (cfg.mode == "window") {
                uint64_t xid = cfg.window_handle;
                if (xid == 0) {
                    auto picked = linux_pick_x11_window(err);
                    if (!picked) { if (on_log) on_log(err); return false; }
                    xid = *picked;
                }
                src += " xid=" + std::to_string(xid);
            } else {
                auto de = create_linux_desktop_env();
                const auto outs = de->list_outputs();
                const OutputInfo* chosen = nullptr;
                for (const auto& o : outs) {
                    if (!cfg.output_name.empty() && o.name == cfg.output_name) { chosen = &o; break; }
                    if (!chosen && o.primary) chosen = &o;
                }
                if (!chosen && !outs.empty()) chosen = &outs[0];
                if (chosen && chosen->width > 0 && chosen->height > 0) {
                    output_name_ = chosen->name;
                    src_w = chosen->width;
                    src_h = chosen->height;
                    src += " startx=" + std::to_string(chosen->x) +
                           " starty=" + std::to_string(chosen->y) +
                           " endx=" + std::to_string(chosen->x + chosen->width - 1) +
                           " endy=" + std::to_string(chosen->y + chosen->height - 1);
                }
            }
            pipe_desc = src + " ! video/x-raw,framerate=60000/1001 ! "
                        "queue max-size-buffers=1 max-size-bytes=0 max-size-time=0 leaky=downstream ! " +
                        scale + " ! video/x-raw,format=BGRA,width=854,height=480,pixel-aspect-ratio=1/1 ! "
                        "appsink name=sink max-buffers=1 drop=true sync=false";
        } else {
            // Wayland via xdg-desktop-portal + PipeWire
            uint32_t src_type = 1u; // MONITOR
            if (cfg.mode == "window") src_type = 2u;
            else if (cfg.mode == "virtual") src_type = 4u;
            else if (cfg.mode == "native") {
                if (env.desktop == "kde" || env.desktop == "sway" || env.desktop == "hyprland") {
                    vmon_ = create_linux_native_virtual_monitor(env, kVideoWidth, kVideoHeight, err);
                    if (!vmon_) {
                        if (on_log) on_log(err);
                        return false;
                    }
                    output_name_ = vmon_->output_name;
                    src_type = 1u;
                } else {
                    src_type = 4u;
                }
            }

            const std::string token_file = cfg.remember_source
                ? (Config::default_config_dir() + "/wup-desktop-token-" + cfg.mode)
                : std::string();

            PortalStream ps;
            if (!open_wayland_screencast(src_type, cfg.remember_source, token_file, ps, err)) {
                if (on_log) on_log(err);
                if (vmon_) vmon_->destroy();
                return false;
            }
            pw_fd_ = ps.pw_fd;
            if (ps.has_size) { src_w = ps.width; src_h = ps.height; }

            if (output_name_.empty() && (ps.has_pos || ps.has_size)) {
                auto de = create_linux_desktop_env();
                const auto outs = de->list_outputs();
                output_name_ = match_output_by_geometry(
                    outs,
                    ps.has_pos ? std::optional<std::pair<int, int>>({ps.pos_x, ps.pos_y}) : std::nullopt,
                    ps.has_size ? std::optional<std::pair<int, int>>({ps.width, ps.height}) : std::nullopt);
            }

            const std::string scale = build_scale_stage(cfg.hw_scale);
            const std::string pref = (cfg.mode == "virtual" || cfg.mode == "native")
                ? "video/x-raw,width=854,height=480; video/x-raw ! "
                : "";
            pipe_desc = "pipewiresrc name=vsrc fd=" + std::to_string(pw_fd_) +
                        " path=" + std::to_string(ps.node_id) + " do-timestamp=true keepalive-time=1000 ! " +
                        pref +
                        "queue max-size-buffers=1 max-size-bytes=0 max-size-time=0 leaky=downstream ! " +
                        scale + " ! video/x-raw,format=BGRA,width=854,height=480,pixel-aspect-ratio=1/1 ! "
                        "appsink name=sink max-buffers=1 drop=true sync=false";
        }

        touch_rect_ = compute_touch_rect(src_w, src_h);

        GError* gerr = nullptr;
#ifdef WUP_HAVE_GSTREAMER_DEV
        pipe_ = gst_parse_launch(pipe_desc.c_str(), &gerr);
#else
        pipe_ = g.gst_parse_launch(pipe_desc.c_str(), &gerr);
#endif
        if (!pipe_ || gerr) {
            std::string msg = gerr && gerr->message ? gerr->message : "gst_parse_launch fallo";
#ifdef WUP_HAVE_GSTREAMER_DEV
            if (gerr) g_error_free(gerr);
#else
            if (gerr) g.g_error_free(gerr);
#endif
            if (on_log) on_log("Error al crear pipeline GStreamer: " + msg);
            stop();
            return false;
        }

#ifdef WUP_HAVE_GSTREAMER_DEV
        sink_ = gst_bin_get_by_name(GST_BIN(pipe_), "sink");
        gst_element_set_state(pipe_, GST_STATE_PLAYING);
#else
        sink_ = g.gst_bin_get_by_name(pipe_, "sink");
        g.gst_element_set_state(pipe_, GST_STATE_PLAYING);
#endif
        if (!sink_) {
            if (on_log) on_log("No se encontro appsink en el pipeline de video.");
            stop();
            return false;
        }

        stop_req_.store(false);
        pull_thread_ = std::thread([this, on_frame, on_log, src_w, src_h]() {
            auto& g = gst_api();
#ifdef WUP_HAVE_GSTREAMER_DEV
            GstBus* bus = gst_element_get_bus(pipe_);
#else
            GstBus* bus = g.gst_element_get_bus(pipe_);
#endif
            while (!stop_req_.load()) {
#ifdef WUP_HAVE_GSTREAMER_DEV
                GstSample* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink_), 50 * GST_MSECOND);
#else
                GstSample* sample = g.gst_app_sink_try_pull_sample(sink_, 50 * GST_MSECOND);
#endif
                if (sample) {
#ifdef WUP_HAVE_GSTREAMER_DEV
                    GstBuffer* buf = gst_sample_get_buffer(sample);
                    GstMapInfo map{};
                    if (buf && gst_buffer_map(buf, &map, GST_MAP_READ)) {
                        if (map.size >= kFrameBytes && on_frame) {
                            on_frame(map.data, PixelFormat::BGRA, src_w, src_h);
                        }
                        gst_buffer_unmap(buf, &map);
                    }
                    gst_sample_unref(sample);
#else
                    GstBuffer* buf = g.gst_sample_get_buffer(sample);
                    GstMapInfo map{};
                    if (buf && g.gst_buffer_map(buf, &map, GST_MAP_READ)) {
                        if (map.size >= kFrameBytes && on_frame) {
                            on_frame(map.data, PixelFormat::BGRA, src_w, src_h);
                        }
                        g.gst_buffer_unmap(buf, &map);
                    }
                    g.gst_mini_object_unref(sample);
#endif
                }
                if (bus) {
#ifdef WUP_HAVE_GSTREAMER_DEV
                    GstMessage* msg = gst_bus_pop_filtered(bus, static_cast<GstMessageType>(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
                    if (msg) {
                        if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR) {
                            GError* e = nullptr; char* dbg = nullptr;
                            gst_message_parse_error(msg, &e, &dbg);
                            if (on_log && e && e->message) on_log(std::string("GStreamer video: ") + e->message);
                            if (e) g_error_free(e);
                            if (dbg) g_free(dbg);
                        }
                        gst_message_unref(msg);
                        break;
                    }
#else
                    GstMessage* msg = g.gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR | GST_MESSAGE_EOS);
                    if (msg) {
                        g.gst_mini_object_unref(msg);
                        break;
                    }
#endif
                }
            }
            if (bus) {
#ifdef WUP_HAVE_GSTREAMER_DEV
                gst_object_unref(bus);
#else
                g.gst_object_unref(bus);
#endif
            }
        });
        return true;
    }

    void stop() override {
        stop_req_.store(true);
        if (pull_thread_.joinable()) pull_thread_.join();
        if (pipe_) {
#ifdef WUP_HAVE_GSTREAMER_DEV
            gst_element_set_state(pipe_, GST_STATE_NULL);
            if (sink_) { gst_object_unref(sink_); sink_ = nullptr; }
            gst_object_unref(pipe_);
#else
            auto& g = gst_api();
            g.gst_element_set_state(pipe_, GST_STATE_NULL);
            if (sink_) { g.gst_object_unref(sink_); sink_ = nullptr; }
            g.gst_object_unref(pipe_);
#endif
            pipe_ = nullptr;
        }
        if (pw_fd_ >= 0) { ::close(pw_fd_); pw_fd_ = -1; }
        if (vmon_) { vmon_->destroy(); vmon_.reset(); }
    }

    std::string captured_output_name() const override { return output_name_; }
    TouchRect active_touch_rect() const override { return touch_rect_; }

private:
    GstElement* pipe_ = nullptr;
    GstElement* sink_ = nullptr;
    int pw_fd_ = -1;
    std::unique_ptr<LinuxVirtualMonitor> vmon_;
    std::string output_name_;
    TouchRect touch_rect_{0.0f, 0.0f, 1.0f, 1.0f};
    std::atomic<bool> stop_req_{false};
    std::thread pull_thread_;
};

// ------------------------------------------------------------------ LinuxAudioCapture

class LinuxAudioCapture final : public IAudioCapture {
public:
    ~LinuxAudioCapture() override { stop(); }

    bool start(const AudioCaptureConfig& cfg,
               AudioSamplesCallback on_samples,
               LogCallback on_log) override {
        stop();
        std::string err;
        auto& g = gst_api();
        if (!g.ensure_init(err)) {
            if (on_log) on_log("Audio desactivado: " + err);
            return false;
        }

        std::string device = cfg.device;
        if (cfg.create_virtual_sink) {
            vsink_ = std::make_unique<LinuxVirtualAudioSink>();
            vsink_->set_default = cfg.virtual_sink_default;
            if (vsink_->create(err)) {
                device = vsink_->monitor_source;
                if (on_log) {
                    on_log(std::string("Salida de audio «WUP GamePad» creada") +
                           (cfg.virtual_sink_default ? " (predeterminada)." : "."));
                }
            } else {
                if (on_log) on_log(err + " Capturando salida predeterminada.");
                vsink_.reset();
            }
        }
        if (device.empty() && !g.has_factory("pipewiresrc")) {
            device = linux_default_audio_monitor();
        }

        std::string src;
        if (!device.empty() || !g.has_factory("pipewiresrc")) {
            src = "pulsesrc name=src buffer-time=20000 latency-time=5000";
        } else {
            src = "pipewiresrc do-timestamp=true stream-properties=\"props,stream.capture.sink=true,node.latency=256/48000\"";
        }
        const std::string desc =
            src + " ! audioconvert ! audioresample ! "
            "audio/x-raw,format=S16LE,rate=48000,channels=2,layout=interleaved ! "
            "queue max-size-buffers=0 max-size-bytes=0 max-size-time=60000000 leaky=downstream ! "
            "appsink name=asink max-buffers=8 drop=true sync=false";

        GError* gerr = nullptr;
#ifdef WUP_HAVE_GSTREAMER_DEV
        pipe_ = gst_parse_launch(desc.c_str(), &gerr);
#else
        pipe_ = g.gst_parse_launch(desc.c_str(), &gerr);
#endif
        if (!pipe_ || gerr) {
            std::string msg = gerr && gerr->message ? gerr->message : "gst_parse_launch fallo";
#ifdef WUP_HAVE_GSTREAMER_DEV
            if (gerr) g_error_free(gerr);
#else
            if (gerr) g.g_error_free(gerr);
#endif
            if (on_log) on_log("Audio desactivado: " + msg);
            stop();
            return false;
        }

        if (!device.empty()) {
#ifdef WUP_HAVE_GSTREAMER_DEV
            GstElement* s = gst_bin_get_by_name(GST_BIN(pipe_), "src");
            if (s) { g_object_set(s, "device", device.c_str(), nullptr); gst_object_unref(s); }
#else
            GstElement* s = g.gst_bin_get_by_name(pipe_, "src");
            if (s) { g.g_object_set(s, "device", device.c_str(), nullptr); g.gst_object_unref(s); }
#endif
        }

#ifdef WUP_HAVE_GSTREAMER_DEV
        sink_ = gst_bin_get_by_name(GST_BIN(pipe_), "asink");
        gst_element_set_state(pipe_, GST_STATE_PLAYING);
#else
        sink_ = g.gst_bin_get_by_name(pipe_, "asink");
        g.gst_element_set_state(pipe_, GST_STATE_PLAYING);
#endif
        if (!sink_) { stop(); return false; }

        stop_req_.store(false);
        pull_thread_ = std::thread([this, on_samples]() {
            auto& g = gst_api();
            while (!stop_req_.load()) {
#ifdef WUP_HAVE_GSTREAMER_DEV
                GstSample* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink_), 50 * GST_MSECOND);
#else
                GstSample* sample = g.gst_app_sink_try_pull_sample(sink_, 50 * GST_MSECOND);
#endif
                if (!sample) continue;
#ifdef WUP_HAVE_GSTREAMER_DEV
                GstBuffer* buf = gst_sample_get_buffer(sample);
                GstMapInfo map{};
                if (buf && gst_buffer_map(buf, &map, GST_MAP_READ)) {
                    const size_t frames = map.size / 4;
                    if (frames > 0 && on_samples) {
                        on_samples(reinterpret_cast<const int16_t*>(map.data), frames);
                    }
                    gst_buffer_unmap(buf, &map);
                }
                gst_sample_unref(sample);
#else
                GstBuffer* buf = g.gst_sample_get_buffer(sample);
                GstMapInfo map{};
                if (buf && g.gst_buffer_map(buf, &map, GST_MAP_READ)) {
                    const size_t frames = map.size / 4;
                    if (frames > 0 && on_samples) {
                        on_samples(reinterpret_cast<const int16_t*>(map.data), frames);
                    }
                    g.gst_buffer_unmap(buf, &map);
                }
                g.gst_mini_object_unref(sample);
#endif
            }
        });
        return true;
    }

    void stop() override {
        stop_req_.store(true);
        if (pull_thread_.joinable()) pull_thread_.join();
        if (pipe_) {
#ifdef WUP_HAVE_GSTREAMER_DEV
            gst_element_set_state(pipe_, GST_STATE_NULL);
            if (sink_) { gst_object_unref(sink_); sink_ = nullptr; }
            gst_object_unref(pipe_);
#else
            auto& g = gst_api();
            g.gst_element_set_state(pipe_, GST_STATE_NULL);
            if (sink_) { g.gst_object_unref(sink_); sink_ = nullptr; }
            g.gst_object_unref(pipe_);
#endif
            pipe_ = nullptr;
        }
        if (vsink_) { vsink_->destroy(); vsink_.reset(); }
    }

private:
    GstElement* pipe_ = nullptr;
    GstElement* sink_ = nullptr;
    std::unique_ptr<LinuxVirtualAudioSink> vsink_;
    std::atomic<bool> stop_req_{false};
    std::thread pull_thread_;
};

} // namespace

std::unique_ptr<IVideoCapture> create_linux_video_capture() {
    return std::make_unique<LinuxVideoCapture>();
}

std::unique_ptr<IAudioCapture> create_linux_audio_capture() {
    return std::make_unique<LinuxAudioCapture>();
}

} // namespace wup

#include "linux_gst.moc"
