// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
//
// Windows video capture backend:
//   - Monitors & virtual displays (VDD/SudoVDA): DXGI Desktop Duplication + D3D11 Video Processor
//     GPU letterbox scaling to 854x480 BGRA, hardware cursor composition, HDR 10-bit handling,
//     and fast fixed-point bilinear CPU fallback.
//   - Specific window (--window): PrintWindow(PW_RENDERFULLCONTENT) into reused 32-bit BGRA DIB
//     with bilinear letterbox scaling to 854x480 BGRA.
#include "platform/windows/win_internal.h"

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>

#ifndef PW_RENDERFULLCONTENT
#  define PW_RENDERFULLCONTENT 0x00000002
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/padmap.h"

namespace wup {

namespace {

template <typename T>
void safe_release(T*& p) {
    if (p) { p->Release(); p = nullptr; }
}

std::string wide_to_utf8(const wchar_t* ws) {
    if (!ws || !*ws) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws, -1, out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n);
    return out;
}

struct BilinearLut {
    int sw = 0, sh = 0;
    int dx0 = 0, dy0 = 0, dw = 0, dh = 0;
    std::vector<int> sx0, sx1, wx;
    std::vector<int> sy0, sy1, wy;

    void prepare(int in_w, int in_h) {
        if (sw == in_w && sh == in_h && dw > 0 && dh > 0) return;
        sw = in_w;
        sh = in_h;
        const TouchRect r = compute_touch_rect(sw, sh);
        dx0 = std::clamp(static_cast<int>(r.x0 * kVideoWidth + 0.5f), 0, kVideoWidth - 1);
        dy0 = std::clamp(static_cast<int>(r.y0 * kVideoHeight + 0.5f), 0, kVideoHeight - 1);
        dw = std::clamp(static_cast<int>((r.x1 - r.x0) * kVideoWidth + 0.5f), 1, kVideoWidth - dx0);
        dh = std::clamp(static_cast<int>((r.y1 - r.y0) * kVideoHeight + 0.5f), 1, kVideoHeight - dy0);

        sx0.resize(static_cast<size_t>(dw));
        sx1.resize(static_cast<size_t>(dw));
        wx.resize(static_cast<size_t>(dw));
        sy0.resize(static_cast<size_t>(dh));
        sy1.resize(static_cast<size_t>(dh));
        wy.resize(static_cast<size_t>(dh));

        const double scale_x = static_cast<double>(sw) / static_cast<double>(dw);
        for (int x = 0; x < dw; ++x) {
            const double fx = std::clamp((x + 0.5) * scale_x - 0.5, 0.0, static_cast<double>(sw - 1));
            const int ix = static_cast<int>(fx);
            sx0[static_cast<size_t>(x)] = ix;
            sx1[static_cast<size_t>(x)] = std::min(sw - 1, ix + 1);
            wx[static_cast<size_t>(x)] = static_cast<int>((fx - ix) * 256.0 + 0.5);
        }

        const double scale_y = static_cast<double>(sh) / static_cast<double>(dh);
        for (int y = 0; y < dh; ++y) {
            const double fy = std::clamp((y + 0.5) * scale_y - 0.5, 0.0, static_cast<double>(sh - 1));
            const int iy = static_cast<int>(fy);
            sy0[static_cast<size_t>(y)] = iy;
            sy1[static_cast<size_t>(y)] = std::min(sh - 1, iy + 1);
            wy[static_cast<size_t>(y)] = static_cast<int>((fy - iy) * 256.0 + 0.5);
        }
    }
};

// Fast fixed-point 4-tap bilinear letterbox downscale (BGRA8 or R10G10B10A2 -> 854x480 BGRA8).
void scale_bgra_letterbox(const uint8_t* src, int sw, int sh, int src_pitch,
                          DXGI_FORMAT fmt, uint8_t* dst, BilinearLut& lut) {
    if (sw <= 0 || sh <= 0) {
        std::memset(dst, 0, kFrameBytes);
        return;
    }
    lut.prepare(sw, sh);

    // Clear letterbox / pillarbox margins only when present
    if (lut.dx0 > 0 || lut.dy0 > 0 || lut.dw < kVideoWidth || lut.dh < kVideoHeight) {
        std::memset(dst, 0, kFrameBytes);
    }

    if (fmt == DXGI_FORMAT_R10G10B10A2_UNORM) {
        for (int y = 0; y < lut.dh; ++y) {
            const int iy = lut.sy0[static_cast<size_t>(y)];
            const auto* srow = reinterpret_cast<const uint32_t*>(
                src + static_cast<size_t>(iy) * static_cast<size_t>(src_pitch));
            uint8_t* drow = dst + (static_cast<size_t>(lut.dy0 + y) * kVideoWidth + static_cast<size_t>(lut.dx0)) * 4;
            for (int x = 0; x < lut.dw; ++x) {
                const uint32_t p = srow[lut.sx0[static_cast<size_t>(x)]];
                drow[static_cast<size_t>(x) * 4 + 0] = static_cast<uint8_t>((p >> 22) & 0xFFu); // B
                drow[static_cast<size_t>(x) * 4 + 1] = static_cast<uint8_t>((p >> 12) & 0xFFu); // G
                drow[static_cast<size_t>(x) * 4 + 2] = static_cast<uint8_t>((p >> 2) & 0xFFu);  // R
                drow[static_cast<size_t>(x) * 4 + 3] = 255;
            }
        }
        return;
    }

    if (sw == kVideoWidth && sh == kVideoHeight && lut.dx0 == 0 && lut.dy0 == 0) {
        for (int y = 0; y < kVideoHeight; ++y) {
            std::memcpy(dst + static_cast<size_t>(y) * kVideoWidth * 4,
                        src + static_cast<size_t>(y) * static_cast<size_t>(src_pitch),
                        static_cast<size_t>(kVideoWidth) * 4);
        }
        return;
    }

    for (int y = 0; y < lut.dh; ++y) {
        const uint8_t* r0 = src + static_cast<size_t>(lut.sy0[static_cast<size_t>(y)]) * static_cast<size_t>(src_pitch);
        const uint8_t* r1 = src + static_cast<size_t>(lut.sy1[static_cast<size_t>(y)]) * static_cast<size_t>(src_pitch);
        const int fy = lut.wy[static_cast<size_t>(y)];
        const int iy = 256 - fy;
        uint8_t* drow = dst + (static_cast<size_t>(lut.dy0 + y) * kVideoWidth + static_cast<size_t>(lut.dx0)) * 4;

        for (int x = 0; x < lut.dw; ++x) {
            const size_t x0 = static_cast<size_t>(lut.sx0[static_cast<size_t>(x)]) * 4;
            const size_t x1 = static_cast<size_t>(lut.sx1[static_cast<size_t>(x)]) * 4;
            const int fx = lut.wx[static_cast<size_t>(x)];
            const int ix = 256 - fx;

            const int w00 = ix * iy;
            const int w10 = fx * iy;
            const int w01 = ix * fy;
            const int w11 = fx * fy;

            uint8_t* dp = drow + static_cast<size_t>(x) * 4;
            dp[0] = static_cast<uint8_t>((r0[x0 + 0] * w00 + r0[x1 + 0] * w10 + r1[x0 + 0] * w01 + r1[x1 + 0] * w11 + 32768) >> 16);
            dp[1] = static_cast<uint8_t>((r0[x0 + 1] * w00 + r0[x1 + 1] * w10 + r1[x0 + 1] * w01 + r1[x1 + 1] * w11 + 32768) >> 16);
            dp[2] = static_cast<uint8_t>((r0[x0 + 2] * w00 + r0[x1 + 2] * w10 + r1[x0 + 2] * w01 + r1[x1 + 2] * w11 + 32768) >> 16);
            dp[3] = 255;
        }
    }
}

struct CursorState {
    bool visible = false;
    int x = 0;
    int y = 0;
    DXGI_OUTDUPL_POINTER_SHAPE_INFO info{};
    std::vector<uint8_t> shape;

    void draw_onto_854x480(uint8_t* dst_bgra, int src_w, int src_h, const TouchRect& tr) const {
        if (!visible || shape.empty() || info.Width == 0 || info.Height == 0 || src_w <= 0 || src_h <= 0) return;

        const float dx0 = tr.x0 * kVideoWidth;
        const float dy0 = tr.y0 * kVideoHeight;
        const float sx_scale = (tr.x1 - tr.x0) * kVideoWidth / static_cast<float>(src_w);
        const float sy_scale = (tr.y1 - tr.y0) * kVideoHeight / static_cast<float>(src_h);
        if (sx_scale <= 0.0f || sy_scale <= 0.0f) return;

        const bool mono = (info.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME);
        const int cur_w = static_cast<int>(info.Width);
        const int cur_h = mono ? static_cast<int>(info.Height / 2) : static_cast<int>(info.Height);
        if (cur_h <= 0) return;

        const int out_x0 = static_cast<int>(dx0 + x * sx_scale);
        const int out_y0 = static_cast<int>(dy0 + y * sy_scale);
        const int out_w = std::max(1, static_cast<int>(cur_w * sx_scale + 0.5f));
        const int out_h = std::max(1, static_cast<int>(cur_h * sy_scale + 0.5f));

        for (int oy = 0; oy < out_h; ++oy) {
            const int py = out_y0 + oy;
            if (py < 0 || py >= kVideoHeight) continue;
            const int cy = std::min(cur_h - 1, (oy * cur_h) / out_h);
            for (int ox = 0; ox < out_w; ++ox) {
                const int px = out_x0 + ox;
                if (px < 0 || px >= kVideoWidth) continue;
                const int cx = std::min(cur_w - 1, (ox * cur_w) / out_w);
                uint8_t* dp = dst_bgra + (static_cast<size_t>(py) * kVideoWidth + static_cast<size_t>(px)) * 4;

                if (mono) {
                    const size_t and_off = static_cast<size_t>(cy) * info.Pitch + static_cast<size_t>(cx / 8);
                    const size_t xor_off = static_cast<size_t>(cy + cur_h) * info.Pitch + static_cast<size_t>(cx / 8);
                    if (xor_off >= shape.size()) continue;
                    const uint8_t bit = static_cast<uint8_t>(0x80u >> (cx & 7));
                    const bool and_b = (shape[and_off] & bit) != 0;
                    const bool xor_b = (shape[xor_off] & bit) != 0;
                    if (!and_b && !xor_b) { dp[0] = dp[1] = dp[2] = 0; }
                    else if (!and_b && xor_b) { dp[0] = dp[1] = dp[2] = 255; }
                    else if (and_b && xor_b) { dp[0] ^= 0xFF; dp[1] ^= 0xFF; dp[2] ^= 0xFF; }
                } else {
                    const size_t off = static_cast<size_t>(cy) * info.Pitch + static_cast<size_t>(cx) * 4;
                    if (off + 3 >= shape.size()) continue;
                    const uint8_t b = shape[off + 0];
                    const uint8_t g = shape[off + 1];
                    const uint8_t r = shape[off + 2];
                    const uint8_t a = shape[off + 3];
                    if (info.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MASKED_COLOR) {
                        if (a != 0) {
                            dp[0] ^= b; dp[1] ^= g; dp[2] ^= r;
                        } else {
                            dp[0] = b; dp[1] = g; dp[2] = r;
                        }
                    } else if (a > 0) {
                        if (a == 255) {
                            dp[0] = b; dp[1] = g; dp[2] = r;
                        } else {
                            const int inv = 255 - a;
                            dp[0] = static_cast<uint8_t>((b * a + dp[0] * inv) / 255);
                            dp[1] = static_cast<uint8_t>((g * a + dp[1] * inv) / 255);
                            dp[2] = static_cast<uint8_t>((r * a + dp[2] * inv) / 255);
                        }
                    }
                }
            }
        }
    }
};

bool set_virtual_display_mode_854x480(const std::string& dev_name, LogCallback& on_log) {
    const std::wstring wdev = utf8_to_wide(dev_name);
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(wdev.c_str(), ENUM_CURRENT_SETTINGS, &dm)) {
        dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_BITSPERPEL;
        dm.dmPelsWidth = kVideoWidth;
        dm.dmPelsHeight = kVideoHeight;
        dm.dmDisplayFrequency = 60;
        dm.dmBitsPerPel = 32;
    } else if (dm.dmPelsWidth == kVideoWidth && dm.dmPelsHeight == kVideoHeight) {
        return true;
    } else {
        dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
        dm.dmPelsWidth = kVideoWidth;
        dm.dmPelsHeight = kVideoHeight;
    }
    const LONG rc = ChangeDisplaySettingsExW(wdev.c_str(), &dm, nullptr, 0, nullptr);
    if (rc == DISP_CHANGE_SUCCESSFUL) {
        if (on_log) on_log("Monitor virtual configurado a 854x480: " + dev_name);
        return true;
    }
    if (on_log) {
        on_log("El monitor virtual " + dev_name + " no acepto 854x480 (se escalara automaticamente desde su resolucion actual).");
    }
    return false;
}

class WindowsVideoCapture final : public IVideoCapture {
public:
    ~WindowsVideoCapture() override { stop(); }

    bool start(const VideoCaptureConfig& cfg,
               VideoFrameCallback on_frame,
               LogCallback on_log) override {
        stop();
        cfg_ = cfg;
        on_frame_ = std::move(on_frame);
        on_log_ = std::move(on_log);

        if (cfg.mode == "window") {
            HWND hwnd = reinterpret_cast<HWND>(cfg.window_handle);
            if (!hwnd || !IsWindow(hwnd)) hwnd = GetForegroundWindow();
            if (!hwnd) {
                if (on_log_) on_log_("No se encontro ninguna ventana para capturar.");
                return false;
            }
            stop_req_.store(false);
            thread_ = std::thread([this, hwnd]() { run_window_loop(hwnd); });
            return true;
        }

        target_device_ = cfg.output_name;
        if (cfg.mode == "virtual" || cfg.mode == "native") {
            const WindowsVddStatus vdd = probe_windows_virtual_display();
            if (vdd.state != WindowsVddState::Active || vdd.device_name.empty()) {
                if (on_log_) {
                    if (vdd.state == WindowsVddState::DisabledOrError) {
                        on_log_(vdd.detail + ". Habilita \"Virtual Display Driver\" en el Administrador de dispositivos o reinstala WUP Desktop.");
                    } else if (vdd.state == WindowsVddState::Detached) {
                        on_log_("El monitor virtual esta instalado pero desconectado del escritorio. "
                                "Activa \"Extender estas pantallas\" (Win+P) y verifica C:\\VirtualDisplayDriver\\vdd_settings.xml.");
                    } else {
                        on_log_("No se encontro ningun driver de monitor virtual (Virtual Display Driver / SudoVDA). "
                                "Reinstala WUP Desktop activando el componente de monitor virtual.");
                    }
                }
                return false;
            }
            set_virtual_display_mode_854x480(vdd.device_name, on_log_);
            target_device_ = vdd.device_name;
        }

        {
            std::lock_guard<std::mutex> lk(meta_mu_);
            output_name_ = target_device_;
        }
        stop_req_.store(false);
        thread_ = std::thread([this]() { run_dxgi_loop(); });
        return true;
    }

    void stop() override {
        stop_req_.store(true);
        if (thread_.joinable()) thread_.join();
    }

    std::string captured_output_name() const override {
        std::lock_guard<std::mutex> lk(meta_mu_);
        return output_name_;
    }

    TouchRect active_touch_rect() const override {
        std::lock_guard<std::mutex> lk(meta_mu_);
        return touch_rect_;
    }

private:
    void run_window_loop(HWND hwnd) {
        std::vector<uint8_t> out(kFrameBytes, 0);
        BilinearLut lut;
        const auto frame_dur = std::chrono::microseconds(16683);

        HDC mdc = nullptr;
        HBITMAP bmp = nullptr;
        HGDIOBJ old_bmp = nullptr;
        void* bits = nullptr;
        int dib_w = 0, dib_h = 0;

        auto release_dib = [&]() {
            if (mdc && old_bmp) { SelectObject(mdc, old_bmp); old_bmp = nullptr; }
            if (bmp) { DeleteObject(bmp); bmp = nullptr; }
            if (mdc) { DeleteDC(mdc); mdc = nullptr; }
            bits = nullptr;
            dib_w = dib_h = 0;
        };

        while (!stop_req_.load() && IsWindow(hwnd)) {
            const auto t0 = std::chrono::steady_clock::now();
            RECT rc{};
            if (GetClientRect(hwnd, &rc)) {
                const int w = rc.right - rc.left;
                const int h = rc.bottom - rc.top;
                if (w > 0 && h > 0) {
                    HDC wdc = GetDC(hwnd);
                    if (wdc) {
                        if (w != dib_w || h != dib_h || !bmp || !mdc) {
                            release_dib();
                            mdc = CreateCompatibleDC(wdc);
                            if (mdc) {
                                BITMAPINFO bmi{};
                                bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                                bmi.bmiHeader.biWidth = w;
                                bmi.bmiHeader.biHeight = -h; // top-down BGRA
                                bmi.bmiHeader.biPlanes = 1;
                                bmi.bmiHeader.biBitCount = 32;
                                bmi.bmiHeader.biCompression = BI_RGB;
                                bmp = CreateDIBSection(mdc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
                                if (bmp && bits) {
                                    old_bmp = SelectObject(mdc, bmp);
                                    dib_w = w;
                                    dib_h = h;
                                } else {
                                    release_dib();
                                }
                            }
                        }
                        if (bmp && bits && mdc) {
                            if (!PrintWindow(hwnd, mdc, PW_RENDERFULLCONTENT)) {
                                BitBlt(mdc, 0, 0, w, h, wdc, 0, 0, SRCCOPY);
                            }
                            {
                                std::lock_guard<std::mutex> lk(meta_mu_);
                                touch_rect_ = compute_touch_rect(w, h);
                            }
                            scale_bgra_letterbox(static_cast<const uint8_t*>(bits), w, h, w * 4,
                                                 DXGI_FORMAT_B8G8R8A8_UNORM, out.data(), lut);
                            if (on_frame_) on_frame_(out.data(), PixelFormat::BGRA, w, h);
                        }
                        ReleaseDC(hwnd, wdc);
                    }
                }
            }
            std::this_thread::sleep_until(t0 + frame_dur);
        }

        release_dib();
        if (!stop_req_.load() && !IsWindow(hwnd) && cfg_.on_ended) {
            cfg_.on_ended("La ventana capturada se cerro.");
        }
    }

    void run_dxgi_loop() {
        std::vector<uint8_t> out(kFrameBytes, 0);
        BilinearLut lut;
        bool logged_missing = false;

        while (!stop_req_.load()) {
            IDXGIFactory1* factory = nullptr;
            if (FAILED(CreateDXGIFactory1(IID_IDXGIFactory1, reinterpret_cast<void**>(&factory)))) {
                if (on_log_) on_log_("Error al inicializar DXGI.");
                if (cfg_.on_ended) cfg_.on_ended("Error al inicializar DXGI.");
                return;
            }

            IDXGIAdapter1* chosen_adapter = nullptr;
            IDXGIOutput* chosen_output = nullptr;
            DXGI_OUTPUT_DESC chosen_desc{};

            for (UINT ai = 0; !chosen_output; ++ai) {
                IDXGIAdapter1* ad = nullptr;
                if (factory->EnumAdapters1(ai, &ad) == DXGI_ERROR_NOT_FOUND) break;
                for (UINT oi = 0; ; ++oi) {
                    IDXGIOutput* op = nullptr;
                    if (ad->EnumOutputs(oi, &op) == DXGI_ERROR_NOT_FOUND) break;
                    DXGI_OUTPUT_DESC desc{};
                    op->GetDesc(&desc);
                    const std::string name = wide_to_utf8(desc.DeviceName);
                    const bool match = target_device_.empty()
                        ? (desc.AttachedToDesktop != FALSE)
                        : (name == target_device_);
                    if (match) {
                        chosen_adapter = ad;
                        chosen_adapter->AddRef();
                        chosen_output = op;
                        chosen_desc = desc;
                        {
                            std::lock_guard<std::mutex> lk(meta_mu_);
                            output_name_ = name;
                        }
                        break;
                    }
                    op->Release();
                }
                ad->Release();
            }
            factory->Release();

            if (!chosen_output || !chosen_adapter) {
                if (!logged_missing && on_log_) {
                    on_log_("No se encontro la salida de monitor en DXGI (reintentando...).");
                    logged_missing = true;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                continue;
            }
            logged_missing = false;

            ID3D11Device* dev = nullptr;
            ID3D11DeviceContext* ctx = nullptr;
            D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
            HRESULT hr = D3D11CreateDevice(chosen_adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                           D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                           D3D11_SDK_VERSION, &dev, &fl, &ctx);
            chosen_adapter->Release();
            if (FAILED(hr)) {
                chosen_output->Release();
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                continue;
            }

            IDXGIOutput1* out1 = nullptr;
            hr = chosen_output->QueryInterface(IID_IDXGIOutput1, reinterpret_cast<void**>(&out1));
            chosen_output->Release();
            if (FAILED(hr) || !out1) {
                safe_release(ctx); safe_release(dev);
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                continue;
            }

            IDXGIOutputDuplication* dup = nullptr;
            hr = out1->DuplicateOutput(dev, &dup);
            out1->Release();
            if (FAILED(hr) || !dup) {
                safe_release(ctx); safe_release(dev);
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                continue;
            }

            const int mon_x = chosen_desc.DesktopCoordinates.left;
            const int mon_y = chosen_desc.DesktopCoordinates.top;
            const int src_w = chosen_desc.DesktopCoordinates.right - chosen_desc.DesktopCoordinates.left;
            const int src_h = chosen_desc.DesktopCoordinates.bottom - chosen_desc.DesktopCoordinates.top;
            const TouchRect cur_tr = compute_touch_rect(src_w, src_h);
            {
                std::lock_guard<std::mutex> lk(meta_mu_);
                touch_rect_ = cur_tr;
            }
            if (cfg_.on_output_rect && src_w > 0 && src_h > 0) {
                cfg_.on_output_rect(captured_output_name(), mon_x, mon_y, src_w, src_h);
            }

            // Optional GPU Video Processor for hardware letterbox scaling to 854x480
            ID3D11VideoDevice* vdev = nullptr;
            ID3D11VideoContext* vctx = nullptr;
            ID3D11VideoProcessorEnumerator* vpenum = nullptr;
            ID3D11VideoProcessor* vp = nullptr;
            ID3D11Texture2D* gpu_out = nullptr;
            ID3D11VideoProcessorOutputView* vp_out_view = nullptr;
            ID3D11Texture2D* staging = nullptr;
            DXGI_FORMAT staging_fmt = DXGI_FORMAT_UNKNOWN;
            bool use_vp = false;

            if (cfg_.hw_scale &&
                SUCCEEDED(dev->QueryInterface(IID_ID3D11VideoDevice, reinterpret_cast<void**>(&vdev))) &&
                SUCCEEDED(ctx->QueryInterface(IID_ID3D11VideoContext, reinterpret_cast<void**>(&vctx)))) {
                D3D11_VIDEO_PROCESSOR_CONTENT_DESC cd{};
                cd.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
                cd.InputWidth = static_cast<UINT>(src_w);
                cd.InputHeight = static_cast<UINT>(src_h);
                cd.OutputWidth = kVideoWidth;
                cd.OutputHeight = kVideoHeight;
                cd.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

                D3D11_TEXTURE2D_DESC otd{};
                otd.Width = kVideoWidth;
                otd.Height = kVideoHeight;
                otd.MipLevels = 1;
                otd.ArraySize = 1;
                otd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                otd.SampleDesc.Count = 1;
                otd.Usage = D3D11_USAGE_DEFAULT;
                otd.BindFlags = D3D11_BIND_RENDER_TARGET;

                D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd{};
                ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;

                if (SUCCEEDED(vdev->CreateVideoProcessorEnumerator(&cd, &vpenum)) &&
                    SUCCEEDED(vdev->CreateVideoProcessor(vpenum, 0, &vp)) &&
                    SUCCEEDED(dev->CreateTexture2D(&otd, nullptr, &gpu_out)) &&
                    SUCCEEDED(vdev->CreateVideoProcessorOutputView(gpu_out, vpenum, &ovd, &vp_out_view))) {
                    D3D11_TEXTURE2D_DESC std_desc = otd;
                    std_desc.Usage = D3D11_USAGE_STAGING;
                    std_desc.BindFlags = 0;
                    std_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    if (SUCCEEDED(dev->CreateTexture2D(&std_desc, nullptr, &staging))) {
                        use_vp = true;
                        staging_fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
                        RECT dst_rc{};
                        dst_rc.left = static_cast<LONG>(cur_tr.x0 * kVideoWidth);
                        dst_rc.top = static_cast<LONG>(cur_tr.y0 * kVideoHeight);
                        dst_rc.right = static_cast<LONG>(cur_tr.x1 * kVideoWidth);
                        dst_rc.bottom = static_cast<LONG>(cur_tr.y1 * kVideoHeight);
                        vctx->VideoProcessorSetStreamDestRect(vp, 0, TRUE, &dst_rc);
                        D3D11_VIDEO_COLOR black{};
                        black.RGBA.R = 0.0f;
                        black.RGBA.G = 0.0f;
                        black.RGBA.B = 0.0f;
                        black.RGBA.A = 1.0f;
                        vctx->VideoProcessorSetOutputBackgroundColor(vp, FALSE, &black);
                    }
                }
            }

            auto ensure_cpu_staging = [&](const D3D11_TEXTURE2D_DESC& tdesc) -> bool {
                if (staging && staging_fmt == tdesc.Format) return true;
                safe_release(staging);
                D3D11_TEXTURE2D_DESC sd{};
                sd.Width = tdesc.Width;
                sd.Height = tdesc.Height;
                sd.MipLevels = 1;
                sd.ArraySize = 1;
                sd.Format = tdesc.Format;
                sd.SampleDesc.Count = 1;
                sd.Usage = D3D11_USAGE_STAGING;
                sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                if (SUCCEEDED(dev->CreateTexture2D(&sd, nullptr, &staging)) && staging) {
                    staging_fmt = tdesc.Format;
                    return true;
                }
                return false;
            };

            CursorState cursor;

            while (!stop_req_.load()) {
                DXGI_OUTDUPL_FRAME_INFO finfo{};
                IDXGIResource* res = nullptr;
                hr = dup->AcquireNextFrame(50, &finfo, &res);
                if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
                if (hr == DXGI_ERROR_ACCESS_LOST) break;
                if (FAILED(hr)) break;

                if (finfo.LastMouseUpdateTime.QuadPart != 0) {
                    cursor.visible = (finfo.PointerPosition.Visible != FALSE);
                    cursor.x = finfo.PointerPosition.Position.x;
                    cursor.y = finfo.PointerPosition.Position.y;
                    if (finfo.PointerShapeBufferSize > 0) {
                        cursor.shape.resize(finfo.PointerShapeBufferSize);
                        UINT req_size = 0;
                        if (FAILED(dup->GetFramePointerShape(finfo.PointerShapeBufferSize,
                                                             cursor.shape.data(), &req_size, &cursor.info))) {
                            cursor.shape.clear();
                        }
                    }
                }

                ID3D11Texture2D* tex = nullptr;
                if (SUCCEEDED(res->QueryInterface(IID_ID3D11Texture2D, reinterpret_cast<void**>(&tex))) && tex) {
                    D3D11_TEXTURE2D_DESC tdesc{};
                    tex->GetDesc(&tdesc);
                    bool produced = false;

                    if (use_vp && staging) {
                        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivd{};
                        ivd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
                        ID3D11VideoProcessorInputView* in_view = nullptr;
                        if (SUCCEEDED(vdev->CreateVideoProcessorInputView(tex, vpenum, &ivd, &in_view))) {
                            D3D11_VIDEO_PROCESSOR_STREAM stream{};
                            stream.Enable = TRUE;
                            stream.pInputSurface = in_view;
                            if (SUCCEEDED(vctx->VideoProcessorBlt(vp, vp_out_view, 0, 1, &stream))) {
                                ctx->CopyResource(staging, gpu_out);
                                D3D11_MAPPED_SUBRESOURCE map{};
                                if (SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &map))) {
                                    for (int y = 0; y < kVideoHeight; ++y) {
                                        std::memcpy(out.data() + static_cast<size_t>(y) * kVideoWidth * 4,
                                                    static_cast<const uint8_t*>(map.pData) + static_cast<size_t>(y) * map.RowPitch,
                                                    static_cast<size_t>(kVideoWidth) * 4);
                                    }
                                    ctx->Unmap(staging, 0);
                                    produced = true;
                                }
                            }
                            in_view->Release();
                        }
                    } else if (ensure_cpu_staging(tdesc)) {
                        ctx->CopyResource(staging, tex);
                        D3D11_MAPPED_SUBRESOURCE map{};
                        if (SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &map))) {
                            scale_bgra_letterbox(static_cast<const uint8_t*>(map.pData),
                                                 static_cast<int>(tdesc.Width),
                                                 static_cast<int>(tdesc.Height),
                                                 static_cast<int>(map.RowPitch),
                                                 tdesc.Format, out.data(), lut);
                            ctx->Unmap(staging, 0);
                            produced = true;
                        }
                    }

                    if (produced) {
                        cursor.draw_onto_854x480(out.data(), src_w, src_h, cur_tr);
                        if (on_frame_) on_frame_(out.data(), PixelFormat::BGRA, src_w, src_h);
                    }
                    tex->Release();
                }
                res->Release();
                dup->ReleaseFrame();
            }

            safe_release(staging);
            safe_release(vp_out_view);
            safe_release(gpu_out);
            safe_release(vp);
            safe_release(vpenum);
            safe_release(vctx);
            safe_release(vdev);
            safe_release(dup);
            safe_release(ctx);
            safe_release(dev);
        }
    }

    VideoCaptureConfig cfg_{};
    VideoFrameCallback on_frame_;
    LogCallback on_log_;
    std::string target_device_;
    mutable std::mutex meta_mu_;
    std::string output_name_;
    TouchRect touch_rect_{0.0f, 0.0f, 1.0f, 1.0f};
    std::atomic<bool> stop_req_{false};
    std::thread thread_;
};

} // namespace

std::unique_ptr<IVideoCapture> create_win_video_capture() {
    return std::make_unique<WindowsVideoCapture>();
}

} // namespace wup
