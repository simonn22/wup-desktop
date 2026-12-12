// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "core/types.h"

namespace wup {

struct Vec3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;

    double operator[](size_t i) const noexcept { return i == 0 ? x : (i == 1 ? y : z); }
    double& operator[](size_t i) noexcept { return i == 0 ? x : (i == 1 ? y : z); }
};

struct SignedPerm {
    std::array<int, 3> p{0, 1, 2};
    std::array<int, 3> s{1, 1, 1};
};

struct DsuMotionSample {
    uint64_t ts_us = 0;
    Vec3 accel;
    Vec3 gyro;
};

struct MotionCurrent {
    std::string gmap = "xyz";
    std::string amap = "xyz";
    std::string af;
    std::string gf;
    double scale = 131.0;
};

struct MotionResult {
    bool ok = false;
    SignedPerm pm_a{};
    SignedPerm pm_g{};
    bool has_pm_g = false;
    double accel_err = 0.0;
    bool gyro_checked = false;
    bool gyro_same_axes = false;
    double explained = 0.0;
    double margin = 0.0;
    double scale_ratio = 1.0;
    std::string axis_map = "xyz";
    std::string accel_map = "xyz";
    std::string accel_flip;
    std::string gyro_flip;
    double gyro_scale = 131.0;
};

struct MotionPoseSpec {
    const char* description;
    Vec3 expected;
};

const std::array<MotionPoseSpec, 3>& motion_poses();
const std::vector<SignedPerm>& all_signed_perms();

Vec3 apply_perm(const SignedPerm& pm, const Vec3& v) noexcept;
std::string perm_name(const SignedPerm& pm);
std::pair<std::string, std::string> compose_motion(const std::string& cur_map,
                                                   const std::string& cur_flip,
                                                   const SignedPerm& pm);

std::pair<SignedPerm, double> solve_accel(const std::array<Vec3, 3>& means);

MotionResult analyse_motion(const std::array<Vec3, 3>& means,
                            const std::vector<DsuMotionSample>& motion,
                            const MotionCurrent& cur,
                            bool fix_gyro = false,
                            const std::function<void(const std::string&)>& say = {});

// Runs the 16-trial randomized rigid-body self-test (returns 0 on success).
int motion_check_selftest(const std::function<void(const std::string&)>& say = {});

// Cross-platform DSU UDP client for interactive motion calibration (127.0.0.1:26760).
class DsuClient {
public:
    explicit DsuClient(uint16_t port = kDsuPort);
    ~DsuClient();

    DsuClient(const DsuClient&) = delete;
    DsuClient& operator=(const DsuClient&) = delete;

    bool is_open() const noexcept;
    void subscribe();
    void drain();
    std::optional<DsuMotionSample> read();
    void close();

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

std::optional<DsuMotionSample> wait_first_dsu(DsuClient& dsu,
                                              double timeout_sec = 15.0,
                                              const std::function<bool()>& cancel_check = {});

std::optional<Vec3> capture_motion_pose(DsuClient& dsu,
                                        const std::optional<Vec3>& prev,
                                        double timeout_sec = 90.0,
                                        const std::function<bool()>& cancel_check = {},
                                        const std::function<void(double)>& on_progress = {});

std::optional<std::vector<DsuMotionSample>> capture_motion_sweep(
    DsuClient& dsu,
    double seconds = 12.0,
    const std::function<bool()>& cancel_check = {},
    const std::function<void(double)>& on_progress = {});

} // namespace wup
