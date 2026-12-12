// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include "core/motion_check.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <random>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
using SockFd = SOCKET;
static constexpr SockFd kBadSock = INVALID_SOCKET;
static inline void close_fd(SockFd s) { closesocket(s); }
#else
#  include <arpa/inet.h>
#  include <netinet/in.h>
#  include <sys/select.h>
#  include <sys/socket.h>
#  include <sys/time.h>
#  include <unistd.h>
using SockFd = int;
static constexpr SockFd kBadSock = -1;
static inline void close_fd(SockFd s) { ::close(s); }
#endif

#include "core/dsu_server.h"

namespace wup {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180.0;
constexpr Vec3 kDTarget{1.0, -1.0, -1.0};

double mono_now_sec() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

Vec3 cross_v(const Vec3& a, const Vec3& b) noexcept {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    };
}

double norm_v(const Vec3& v) noexcept {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

Vec3 mean_v(const std::vector<Vec3>& vs) noexcept {
    Vec3 m{};
    if (vs.empty()) return m;
    for (const auto& v : vs) { m.x += v.x; m.y += v.y; m.z += v.z; }
    const double inv = 1.0 / static_cast<double>(vs.size());
    return {m.x * inv, m.y * inv, m.z * inv};
}

Vec3 std_v(const std::vector<Vec3>& vs) noexcept {
    if (vs.empty()) return {};
    const Vec3 m = mean_v(vs);
    Vec3 acc{};
    for (const auto& v : vs) {
        const double dx = v.x - m.x, dy = v.y - m.y, dz = v.z - m.z;
        acc.x += dx * dx;
        acc.y += dy * dy;
        acc.z += dz * dz;
    }
    const double inv = 1.0 / static_cast<double>(vs.size());
    return {std::sqrt(acc.x * inv), std::sqrt(acc.y * inv), std::sqrt(acc.z * inv)};
}

std::string axes_str(const std::array<int, 3>& signs) {
    static constexpr char kAxes[3] = {'x', 'y', 'z'};
    std::string out;
    for (size_t i = 0; i < 3; ++i) {
        if (signs[i] < 0) out.push_back(kAxes[i]);
    }
    return out;
}

struct MotionPair {
    double dt;
    Vec3 am;
    Vec3 gm;
    Vec3 da;
};

std::vector<MotionPair> build_pairs(const std::vector<DsuMotionSample>& samples, const SignedPerm& pm_a) {
    std::vector<MotionPair> pairs;
    if (samples.size() < 2) return pairs;
    pairs.reserve(samples.size() - 1);
    for (size_t i = 1; i < samples.size(); ++i) {
        const auto& s0 = samples[i - 1];
        const auto& s1 = samples[i];
        if (s1.ts_us <= s0.ts_us) continue;
        const double dt = static_cast<double>(s1.ts_us - s0.ts_us) / 1e6;
        if (!(dt > 0.002 && dt < 0.08)) continue;
        const Vec3 a0 = apply_perm(pm_a, s0.accel);
        const Vec3 a1 = apply_perm(pm_a, s1.accel);
        pairs.push_back({
            dt,
            {(a0.x + a1.x) * 0.5, (a0.y + a1.y) * 0.5, (a0.z + a1.z) * 0.5},
            {(s0.gyro.x + s1.gyro.x) * 0.5, (s0.gyro.y + s1.gyro.y) * 0.5, (s0.gyro.z + s1.gyro.z) * 0.5},
            {a1.x - a0.x, a1.y - a0.y, a1.z - a0.z},
        });
    }
    return pairs;
}

double gyro_residual(const std::vector<MotionPair>& pairs, const SignedPerm& pm, const Vec3& d) {
    double res = 0.0;
    for (const auto& pr : pairs) {
        const Vec3 w = apply_perm(pm, pr.gm);
        const Vec3 c = cross_v({d.x * w.x * kDeg, d.y * w.y * kDeg, d.z * w.z * kDeg}, pr.am);
        for (size_t k = 0; k < 3; ++k) {
            const double e = pr.da[k] + c[k] * pr.dt;
            res += e * e;
        }
    }
    return res;
}

struct GyroSolve {
    SignedPerm pm{};
    double explained = 0.0;
    double margin = 0.0;
    double ratio = 1.0;
    double energy = 0.0;
};

std::optional<GyroSolve> solve_gyro(const std::vector<DsuMotionSample>& samples,
                                    const SignedPerm& pm_a,
                                    const Vec3& d = kDTarget) {
    const auto pairs = build_pairs(samples, pm_a);
    double r0 = 0.0;
    for (const auto& pr : pairs) {
        r0 += pr.da.x * pr.da.x + pr.da.y * pr.da.y + pr.da.z * pr.da.z;
    }
    if (pairs.size() < 100 || r0 < 0.05) return std::nullopt;

    const auto& perms = all_signed_perms();
    std::vector<std::pair<double, SignedPerm>> ranked;
    ranked.reserve(perms.size());
    for (const auto& pm : perms) {
        ranked.emplace_back(gyro_residual(pairs, pm, d), pm);
    }
    std::sort(ranked.begin(), ranked.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });

    const double rb = ranked[0].first;
    const SignedPerm pb = ranked[0].second;
    const double r2 = ranked[1].first;

    double num = 0.0, den = 0.0;
    for (const auto& pr : pairs) {
        const Vec3 w = apply_perm(pb, pr.gm);
        const Vec3 c = cross_v({d.x * w.x * kDeg, d.y * w.y * kDeg, d.z * w.z * kDeg}, pr.am);
        for (size_t k = 0; k < 3; ++k) {
            num += -pr.da[k] * c[k] * pr.dt;
            den += (c[k] * pr.dt) * (c[k] * pr.dt);
        }
    }
    const double ratio = (den > 0.0) ? (num / den) : 1.0;
    return GyroSolve{
        pb,
        std::max(0.0, 1.0 - rb / r0),
        (rb > 0.0) ? (r2 / rb) : 99.0,
        ratio,
        r0,
    };
}

} // namespace

const std::array<MotionPoseSpec, 3>& motion_poses() {
    static const std::array<MotionPoseSpec, 3> kPoses = {{
        {"plano sobre la mesa, boca arriba (pantalla hacia el techo)", {0.0, -1.0, 0.0}},
        {"vertical, con el borde SUPERIOR (el de L/R y ZL/ZR) apuntando al techo", {0.0, 0.0, 1.0}},
        {"vertical, con el borde IZQUIERDO apuntando al techo (apoyado sobre el borde derecho)", {1.0, 0.0, 0.0}},
    }};
    return kPoses;
}

const std::vector<SignedPerm>& all_signed_perms() {
    static const std::vector<SignedPerm> kPerms = []() {
        std::vector<SignedPerm> out;
        std::array<int, 3> p{0, 1, 2};
        do {
            for (int sx : {1, -1})
                for (int sy : {1, -1})
                    for (int sz : {1, -1})
                        out.push_back(SignedPerm{p, {sx, sy, sz}});
        } while (std::next_permutation(p.begin(), p.end()));
        return out;
    }();
    return kPerms;
}

Vec3 apply_perm(const SignedPerm& pm, const Vec3& v) noexcept {
    return {
        static_cast<double>(pm.s[0]) * v[static_cast<size_t>(pm.p[0])],
        static_cast<double>(pm.s[1]) * v[static_cast<size_t>(pm.p[1])],
        static_cast<double>(pm.s[2]) * v[static_cast<size_t>(pm.p[2])],
    };
}

std::string perm_name(const SignedPerm& pm) {
    static constexpr char kAxes[3] = {'x', 'y', 'z'};
    std::string out = "(";
    for (size_t i = 0; i < 3; ++i) {
        if (i) out += ", ";
        out.push_back(pm.s[i] < 0 ? '-' : '+');
        out.push_back(kAxes[static_cast<size_t>(pm.p[i])]);
    }
    out.push_back(')');
    return out;
}

std::pair<std::string, std::string> compose_motion(const std::string& cur_map,
                                                   const std::string& cur_flip,
                                                   const SignedPerm& pm) {
    static constexpr char kAxes[3] = {'x', 'y', 'z'};
    std::array<int, 3> f{1, 1, 1};
    for (size_t i = 0; i < 3; ++i) {
        if (cur_flip.find(kAxes[i]) != std::string::npos) f[i] = -1;
    }
    std::string out_map(3, 'x');
    std::array<int, 3> out_signs{};
    for (size_t i = 0; i < 3; ++i) {
        const size_t idx = static_cast<size_t>(pm.p[i]);
        out_map[i] = (idx < cur_map.size()) ? cur_map[idx] : kAxes[idx];
        out_signs[i] = pm.s[i] * f[idx];
    }
    return {out_map, axes_str(out_signs)};
}

std::pair<SignedPerm, double> solve_accel(const std::array<Vec3, 3>& means) {
    const auto& poses = motion_poses();
    double best_r = 1e30;
    SignedPerm best_pm{};
    for (const auto& pm : all_signed_perms()) {
        double r = 0.0;
        for (size_t i = 0; i < 3; ++i) {
            const Vec3 m = apply_perm(pm, means[i]);
            const Vec3 e = poses[i].expected;
            r += (m.x - e.x) * (m.x - e.x) + (m.y - e.y) * (m.y - e.y) + (m.z - e.z) * (m.z - e.z);
        }
        if (r < best_r) {
            best_r = r;
            best_pm = pm;
        }
    }
    return {best_pm, best_r};
}

MotionResult analyse_motion(const std::array<Vec3, 3>& means,
                            const std::vector<DsuMotionSample>& motion,
                            const MotionCurrent& cur,
                            bool fix_gyro,
                            const std::function<void(const std::string&)>& say) {
    auto log = [&](const std::string& s) { if (say) say(s); };
    MotionResult res;
    const auto [pm_a, r] = solve_accel(means);
    const double quality = std::sqrt(r / 3.0);
    res.pm_a = pm_a;
    res.accel_err = quality;

    char line[256];
    std::snprintf(line, sizeof(line),
                  "\nAcelerometro: la correccion necesaria es %s  (error medio %.2f g)",
                  perm_name(pm_a).c_str(), quality);
    log(line);
    if (quality > 0.25) {
        log("  ! Las posturas no cuadran bien con ninguna orientacion posible: repite con el GamePad "
            "mas quieto y bien apoyado.");
        return res;
    }

    auto [amap, af] = compose_motion(cur.amap, cur.af, pm_a);
    std::string gmap = cur.gmap;
    std::string gf = cur.gf;
    double scale = cur.scale;
    res.ok = true;
    res.accel_map = amap;
    res.accel_flip = af;

    const auto free_g = motion.empty() ? std::nullopt : solve_gyro(motion, pm_a, {1.0, 1.0, 1.0});
    if (!free_g.has_value()) {
        log("  ! No hay movimiento suficiente para comprobar el giroscopio. Repite girando mas el GamePad.");
        res.gyro_checked = false;
        res.axis_map = gmap;
        res.gyro_flip = gf;
        res.gyro_scale = scale;
        return res;
    }

    const bool same_axes = (free_g->pm.p == std::array<int, 3>{0, 1, 2});
    res.gyro_checked = true;
    res.explained = free_g->explained;
    res.margin = free_g->margin;
    res.scale_ratio = free_g->ratio;
    res.gyro_same_axes = same_axes;
    const bool reliable = (free_g->explained >= 0.5 && free_g->margin >= 1.5);

    std::snprintf(line, sizeof(line),
                  "Giroscopio:   explica el %.0f%% del giro de la gravedad (margen x%.1f); %s",
                  free_g->explained * 100.0, free_g->margin,
                  (same_axes && reliable)
                      ? "cada canal gira sobre el mismo eje que el del acelerometro."
                      : (reliable ? "sus canales NO coinciden con los ejes del acelerometro."
                                  : "resultado poco fiable."));
    log(line);

    if (!reliable) {
        log("  ! Gira el GamePad en las tres direcciones, con suavidad y sin sacudidas, y repite.");
    } else if (!same_axes && !fix_gyro) {
        log("  ! El giroscopio esta permutado respecto al acelerometro: CEMU los fusionara mal.");
    }

    if (fix_gyro) {
        const auto g = solve_gyro(motion, pm_a, kDTarget);
        if (g.has_value()) {
            res.pm_g = g->pm;
            res.has_pm_g = true;
            std::tie(gmap, gf) = compose_motion(cur.gmap, cur.gf, g->pm);
            log("  --fix-gyro: correccion del giroscopio a la convencion DSU = " + perm_name(g->pm));
        }
    }
    if (reliable && free_g->ratio > 0.5 && free_g->ratio < 2.0) {
        scale = cur.scale / free_g->ratio;
    }
    res.axis_map = gmap;
    res.gyro_flip = gf;
    res.gyro_scale = scale;
    return res;
}

int motion_check_selftest(const std::function<void(const std::string&)>& say) {
    auto log = [&](const std::string& s) { if (say) say(s); };
    std::mt19937 rng(7);
    const auto& perms = all_signed_perms();
    const Vec3 probe{1.0, 2.0, 3.0};

    auto pipe = [](const Vec3& v, const std::string& mp, const std::string& fl) -> Vec3 {
        static constexpr char kAxes[3] = {'x', 'y', 'z'};
        Vec3 out{};
        for (size_t i = 0; i < 3; ++i) {
            const double sign = (fl.find(kAxes[i]) != std::string::npos) ? -1.0 : 1.0;
            const size_t src = static_cast<size_t>(mp[i] - 'x');
            out[i] = sign * v[src];
        }
        return out;
    };

    auto vec_eq = [](const Vec3& a, const Vec3& b) {
        return std::abs(a.x - b.x) < 1e-6 && std::abs(a.y - b.y) < 1e-6 && std::abs(a.z - b.z) < 1e-6;
    };

    auto find_perm = [&](const Vec3& target) -> SignedPerm {
        for (const auto& pm : perms) {
            if (vec_eq(apply_perm(pm, probe), target)) return pm;
        }
        return SignedPerm{};
    };

    auto target_acc = [](const Vec3& f) -> Vec3 { return {-f.x, -f.z, f.y}; };
    auto target_gyr = [](const Vec3& w) -> Vec3 { return {w.x, -w.z, w.y}; };

    std::uniform_int_distribution<size_t> perm_dist(0, perms.size() - 1);
    std::uniform_real_distribution<double> u01(0.0, 1.0);
    std::uniform_real_distribution<double> ufreq(0.2, 0.8);
    std::uniform_real_distribution<double> uphase(0.0, 6.28);
    std::uniform_real_distribution<double> uamp(0.6, 1.4);
    std::normal_distribution<double> n_acc(0.0, 0.004);
    std::normal_distribution<double> n_gyr(0.0, 0.4);
    constexpr double kScales[3] = {1.0, 1.04, 0.95};

    int fails = 0;
    for (int trial = 0; trial < 16; ++trial) {
        const bool fix_gyro = (trial % 2 == 1);
        const SignedPerm qa = perms[perm_dist(rng)];
        const SignedPerm qg = perms[perm_dist(rng)];

        std::string gm = "xyz", am = "xyz";
        std::shuffle(gm.begin(), gm.end(), rng);
        std::shuffle(am.begin(), am.end(), rng);
        std::string af, gf;
        for (char c : std::string("xyz")) {
            if (u01(rng) < 0.5) af.push_back(c);
            if (u01(rng) < 0.5) gf.push_back(c);
        }
        const MotionCurrent cur{gm, am, af, gf, 131.0};
        const double scale_err = kScales[rng() % 3];

        const Vec3 have_a = pipe(apply_perm(qa, probe), cur.amap, cur.af);
        const Vec3 have_g = pipe(apply_perm(qg, probe), cur.gmap, cur.gf);
        const SignedPerm q_acc = find_perm(have_a);
        SignedPerm q_gyr = fix_gyro
            ? find_perm(have_g)
            : SignedPerm{{0, 1, 2}, {u01(rng) < 0.5 ? 1 : -1, u01(rng) < 0.5 ? 1 : -1, u01(rng) < 0.5 ? 1 : -1}};

        const std::array<Vec3, 3> poses_f = {{{0, 0, 1}, {0, 1, 0}, {-1, 0, 0}}};
        std::array<Vec3, 3> means{};
        for (size_t i = 0; i < 3; ++i) means[i] = apply_perm(q_acc, target_acc(poses_f[i]));

        struct Comp { double f, ph, a; };
        std::array<std::array<Comp, 3>, 3> comps{};
        for (auto& axis : comps)
            for (auto& c : axis)
                c = {ufreq(rng), uphase(rng), uamp(rng)};

        Vec3 f{0.0, 0.0, 1.0};
        std::vector<DsuMotionSample> samples;
        double t = 0.0, next_s = 0.0;
        constexpr double dt_int = 0.001;
        while (t < 12.0) {
            Vec3 w{};
            for (size_t i = 0; i < 3; ++i) {
                double sum = 0.0;
                for (const auto& c : comps[i]) sum += c.a * std::sin(2.0 * kPi * c.f * t + c.ph);
                w[i] = sum;
            }
            const Vec3 c = cross_v(w, f);
            f = {f.x - c.x * dt_int, f.y - c.y * dt_int, f.z - c.z * dt_int};
            const double nf = norm_v(f);
            f = {f.x / nf, f.y / nf, f.z / nf};
            t += dt_int;
            if (t >= next_s) {
                next_s += 1.0 / 60.0;
                const Vec3 a = apply_perm(q_acc, target_acc(f));
                const Vec3 gdeg = target_gyr({w.x / kDeg, w.y / kDeg, w.z / kDeg});
                const Vec3 g = apply_perm(q_gyr, gdeg);
                samples.push_back({
                    static_cast<uint64_t>(t * 1e6),
                    {a.x + n_acc(rng), a.y + n_acc(rng), a.z + n_acc(rng)},
                    {g.x * scale_err + n_gyr(rng), g.y * scale_err + n_gyr(rng), g.z * scale_err + n_gyr(rng)},
                });
            }
        }

        const MotionResult res = analyse_motion(means, samples, cur, fix_gyro);
        bool ok = res.ok;
        if (ok) {
            ok = vec_eq(pipe(apply_perm(qa, probe), res.accel_map, res.accel_flip), probe);
            if (fix_gyro) {
                ok = ok && vec_eq(pipe(apply_perm(qg, probe), res.axis_map, res.gyro_flip), probe);
            } else {
                ok = ok && (res.axis_map == cur.gmap) && (res.gyro_flip == cur.gf) && res.gyro_same_axes;
            }
            const double exp_scale = cur.scale * scale_err;
            ok = ok && (std::abs(res.gyro_scale - exp_scale) / exp_scale < 0.03);
        }
        char buf[256];
        std::snprintf(buf, sizeof(buf), "%s prueba %d (%s): accel %s->%s af='%s' | giro %s->%s gf='%s' | escala %.1f",
                      ok ? "OK   " : "FALLA", trial + 1, fix_gyro ? "--fix-gyro" : "solo acel",
                      cur.amap.c_str(), res.accel_map.c_str(), res.accel_flip.c_str(),
                      cur.gmap.c_str(), res.axis_map.c_str(), res.gyro_flip.c_str(), res.gyro_scale);
        log(buf);
        if (!ok) fails++;
    }
    log(fails == 0 ? "\ntodo correcto" : ("\n" + std::to_string(fails) + " FALLOS"));
    return fails == 0 ? 0 : 1;
}

// ------------------------------------------------------------------ DSU Client

struct DsuClient::Impl {
    SockFd sock = kBadSock;
    sockaddr_in addr{};
    uint32_t cid = 0x57555043u;
    double last_sub = 0.0;
#ifdef _WIN32
    bool wsa_ready = false;
#endif
};

DsuClient::DsuClient(uint16_t port) : impl_(new Impl()) {
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;
    impl_->wsa_ready = true;
#endif
    impl_->sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (impl_->sock == kBadSock) return;

#ifdef _WIN32
    DWORD tv = 200;
    setsockopt(impl_->sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
#else
    timeval tv{};
    tv.tv_sec = 0;
    tv.tv_usec = 200000;
    setsockopt(impl_->sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif

    impl_->addr.sin_family = AF_INET;
    impl_->addr.sin_port = htons(port);
    impl_->addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    std::random_device rd;
    impl_->cid = rd();
}

DsuClient::~DsuClient() {
    close();
    delete impl_;
}

bool DsuClient::is_open() const noexcept {
    return impl_ && impl_->sock != kBadSock;
}

void DsuClient::subscribe() {
    if (!is_open()) return;
    uint8_t pkt[28]{};
    std::memcpy(pkt, "DSUC", 4);
    const uint16_t ver = DsuServer::kProtocolVersion;
    const uint16_t len = 12;
    const uint32_t type = 0x100002u;
    std::memcpy(pkt + 4, &ver, 2);
    std::memcpy(pkt + 6, &len, 2);
    std::memcpy(pkt + 12, &impl_->cid, 4);
    std::memcpy(pkt + 16, &type, 4);
    const uint32_t crc = DsuServer::crc32(pkt, sizeof(pkt));
    std::memcpy(pkt + 8, &crc, 4);

    sendto(impl_->sock, reinterpret_cast<const char*>(pkt), sizeof(pkt), 0,
           reinterpret_cast<const sockaddr*>(&impl_->addr), sizeof(impl_->addr));
    impl_->last_sub = mono_now_sec();
}

void DsuClient::drain() {
    if (!is_open()) return;
    uint8_t d[256];
    for (int i = 0; i < 1024; ++i) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(impl_->sock, &rfds);
        timeval tv{0, 0};
#ifdef _WIN32
        const int r = select(0, &rfds, nullptr, nullptr, &tv);
#else
        const int r = select(impl_->sock + 1, &rfds, nullptr, nullptr, &tv);
#endif
        if (r <= 0) break;
        sockaddr_in from{};
        socklen_t fl = sizeof(from);
        if (recvfrom(impl_->sock, reinterpret_cast<char*>(d), sizeof(d), 0,
                     reinterpret_cast<sockaddr*>(&from), &fl) <= 0) {
            break;
        }
    }
}

std::optional<DsuMotionSample> DsuClient::read() {
    if (!is_open()) return std::nullopt;
    const double now = mono_now_sec();
    if (impl_->last_sub == 0.0 || now - impl_->last_sub > 1.0) {
        subscribe();
    }
    uint8_t d[256];
    sockaddr_in from{};
    socklen_t fl = sizeof(from);
    const auto n = recvfrom(impl_->sock, reinterpret_cast<char*>(d), sizeof(d), 0,
                            reinterpret_cast<sockaddr*>(&from), &fl);
    if (n < 100 || std::memcmp(d, "DSUS", 4) != 0) return std::nullopt;
    uint32_t type = 0;
    std::memcpy(&type, d + 16, 4);
    if (type != 0x100002u) return std::nullopt;

    uint64_t ts = 0;
    float a[3]{}, g[3]{};
    std::memcpy(&ts, d + 68, 8);
    std::memcpy(a, d + 76, 12);
    std::memcpy(g, d + 88, 12);
    return DsuMotionSample{ts, {a[0], a[1], a[2]}, {g[0], g[1], g[2]}};
}

void DsuClient::close() {
    if (!impl_) return;
    if (impl_->sock != kBadSock) {
        close_fd(impl_->sock);
        impl_->sock = kBadSock;
    }
#ifdef _WIN32
    if (impl_->wsa_ready) {
        WSACleanup();
        impl_->wsa_ready = false;
    }
#endif
}

std::optional<DsuMotionSample> wait_first_dsu(DsuClient& dsu,
                                              double timeout_sec,
                                              const std::function<bool()>& cancel_check) {
    const double t_end = mono_now_sec() + timeout_sec;
    while (mono_now_sec() < t_end) {
        if (cancel_check && cancel_check()) return std::nullopt;
        if (auto s = dsu.read()) return s;
    }
    return std::nullopt;
}

std::optional<Vec3> capture_motion_pose(DsuClient& dsu,
                                        const std::optional<Vec3>& prev,
                                        double timeout_sec,
                                        const std::function<bool()>& cancel_check,
                                        const std::function<void(double)>& on_progress) {
    std::deque<DsuMotionSample> win;
    const double t_end = mono_now_sec() + timeout_sec;
    bool moved = !prev.has_value();
    double last_prog = -1.0;
    dsu.drain();

    while (mono_now_sec() < t_end) {
        if (cancel_check && cancel_check()) return std::nullopt;
        auto s = dsu.read();
        if (!s) continue;
        if (!moved) {
            const Vec3 diff{s->accel.x - prev->x, s->accel.y - prev->y, s->accel.z - prev->z};
            if (norm_v(diff) > 0.7) moved = true;
            else continue;
        }
        if (!win.empty() && s->ts_us < win.back().ts_us) {
            win.clear();
        }
        win.push_back(*s);
        while (!win.empty() && s->ts_us > win.front().ts_us && (s->ts_us - win.front().ts_us) > 1200000ull) {
            win.pop_front();
        }
        const uint64_t span = (win.size() > 1 && win.back().ts_us > win.front().ts_us)
            ? (win.back().ts_us - win.front().ts_us) : 0;
        if (win.size() > 5) {
            std::vector<Vec3> accs, gyrs;
            accs.reserve(win.size());
            gyrs.reserve(win.size());
            for (const auto& w : win) { accs.push_back(w.accel); gyrs.push_back(w.gyro); }
            const Vec3 sd = std_v(accs);
            const double gm = norm_v(mean_v(gyrs));
            const bool still = (std::max({sd.x, sd.y, sd.z}) < 0.04 && gm < 12.0);
            if (on_progress) {
                const double prog = still ? std::min(1.0, static_cast<double>(span) / 1100000.0) : 0.0;
                if (std::abs(prog - last_prog) >= 0.05) {
                    last_prog = prog;
                    on_progress(prog);
                }
            }
            if (still && win.size() > 20 && span > 1100000ull) {
                if (on_progress) on_progress(1.0);
                return mean_v(accs);
            }
        }
    }
    return std::nullopt;
}

std::optional<std::vector<DsuMotionSample>> capture_motion_sweep(
    DsuClient& dsu,
    double seconds,
    const std::function<bool()>& cancel_check,
    const std::function<void(double)>& on_progress) {
    std::vector<DsuMotionSample> out;
    dsu.drain();
    const double t0 = mono_now_sec();
    const double t_end = t0 + seconds;
    double last_prog = -1.0;

    while (mono_now_sec() < t_end) {
        if (cancel_check && cancel_check()) return std::nullopt;
        if (auto s = dsu.read()) out.push_back(*s);
        if (on_progress) {
            const double prog = std::clamp((mono_now_sec() - t0) / std::max(seconds, 0.1), 0.0, 1.0);
            if (prog - last_prog >= 0.02) {
                last_prog = prog;
                on_progress(prog);
            }
        }
    }
    if (on_progress) on_progress(1.0);
    return out;
}

} // namespace wup
