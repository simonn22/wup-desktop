// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
//
// Windows video capture backend:
//   - Monitors & virtual displays (VDD/SudoVDA): DXGI Desktop Duplication + D3D11 Video Processor
//     GPU letterbox scaling to 854x480 BGRA (with automatic CPU bilinear fallback).
//   - Specific window (--window): PrintWindow(PW_RENDERFULLCONTENT) into 32-bit BGRA DIB scaled
//     with letterbox to 854x480 BGRA.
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
#include <cstring>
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

// Fast CPU letterbox bilinear downscale (BGRA -> 854x480 BGRA) used for window capture and D3D11 VP fallback.
void scale_bgra_letterbox(const uint8_t* src, int sw, int sh, int src_pitch, uint8_t* dst) {
    std::memset(dst, 0, kFrameBytes);
    if (sw <= 0 || sh <= 0) return;

    const TouchRect r = compute_touch_rect(sw, sh);
    const int dx0 = static_cast<int>(r.x0 * kVideoWidth + 0.5f);
    const int dy0 = static_cast<int>(r.y0 * kVideoHeight + 0.5f);
    const int dw = std::max(1, static_cast<int>((r.x1 - r.x0) * kVideoWidth + 0.5f));
    const int dh = std::max(1, static_cast<int>((r.y1 - r.y0) * kVideoHeight + 0.5f));

    for (int y = 0; y < dh; ++y) {
        const int ty = dy0 + y;
        if (ty < 0 || ty >= kVideoHeight) continue;
        const int sy = std::min(sh - 1, (y * sh) / dh);
        const uint8_t* srow = src + static_cast<size_t>(sy) * static_cast<size_t>(src_pitch);
        uint8_t* drow = dst + (static_cast<size_t>(ty) * kVideoWidth + static_cast<size_t>(dx0)) * 4;
        for (int x = 0; x < dw; ++x) {
            const int tx = dx0 + x;
            if (tx < 0 || tx >= kVideoWidth) continue;
            const int sx = std::min(sw - 1, (x * sw) / dw);
            std::memcpy(drow + static_cast<size_t>(x) * 4, srow + static_cast<size_t>(sx) * 4, 4);
        }
    }
}

bool set_virtual_display_mode_854x480(const std::string& dev_name, LogCallback& on_log) {
    const std::wstring wdev = utf8_to_wide(dev_name);
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(wdev.c_str(), ENUM_CURRENT_SETTINGS, &dm)) {
        // Try setting 854x480@60 directly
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
    const LONG rc = ChangeDisplaySettingsExW(wdev.c_str(), &dm, nullptr, CDS_UPDATEREGISTRY, nullptr);
    if (rc == DISP_CHANGE_SUCCESSFUL) {
        if (on_log) on_log("Monitor virtual configurado a 854x480: " + dev_name);
        return true;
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
            const std::string vdev = find_windows_virtual_display_device();
            if (vdev.empty()) {
                if (on_log_) {
                    on_log_("No se encontro ningun driver de monitor virtual (Virtual Display Driver / SudoVDA). "
                            "Reinstala WUP Desktop activando el componente de monitor virtual.");
                }
                return false;
            }
            set_virtual_display_mode_854x480(vdev, on_log_);
            target_device_ = vdev;
        }

        output_name_ = target_device_;
        stop_req_.store(false);
        thread_ = std::thread([this]() { run_dxgi_loop(); });
        return true;
    }

    void stop() override {
        stop_req_.store(true);
        if (thread_.joinable()) thread_.join();
    }

    std::string captured_output_name() const override { return output_name_; }
    TouchRect active_touch_rect() const override { return touch_rect_; }

private:
    void run_window_loop(HWND hwnd) {
        std::vector<uint8_t> out(kFrameBytes, 0);
        std::vector<uint8_t> raw;
        const auto frame_dur = std::chrono::microseconds(16683);

        while (!stop_req_.load() && IsWindow(hwnd)) {
            const auto t0 = std::chrono::steady_clock::now();
            RECT rc{};
            if (GetClientRect(hwnd, &rc)) {
                const int w = rc.right - rc.left;
                const int h = rc.bottom - rc.top;
                if (w > 0 && h > 0) {
                    HDC wdc = GetDC(hwnd);
                    HDC mdc = CreateCompatibleDC(wdc);
                    BITMAPINFO bmi{};
                    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    bmi.bmiHeader.biWidth = w;
                    bmi.bmiHeader.biHeight = -h; // top-down BGRA
                    bmi.bmiHeader.biPlanes = 1;
                    bmi.bmiHeader.biBitCount = 32;
                    bmi.bmiHeader.biCompression = BI_RGB;
                    void* bits = nullptr;
                    HBITMAP bmp = CreateDIBSection(mdc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
                    if (bmp && bits) {
                        HGDIOBJ old = SelectObject(mdc, bmp);
                        if (!PrintWindow(hwnd, mdc, PW_RENDERFULLCONTENT)) {
                            BitBlt(mdc, 0, 0, w, h, wdc, 0, 0, SRCCOPY);
                        }
                        touch_rect_ = compute_touch_rect(w, h);
                        scale_bgra_letterbox(static_cast<const uint8_t*>(bits), w, h, w * 4, out.data());
                        if (on_frame_) on_frame_(out.data(), PixelFormat::BGRA, w, h);
                        SelectObject(mdc, old);
                        DeleteObject(bmp);
                    }
                    DeleteDC(mdc);
                    ReleaseDC(hwnd, wdc);
                }
            }
            std::this_thread::sleep_until(t0 + frame_dur);
        }
    }

    void run_dxgi_loop() {
        std::vector<uint8_t> out(kFrameBytes, 0);

        while (!stop_req_.load()) {
            IDXGIFactory1* factory = nullptr;
            if (FAILED(CreateDXGIFactory1(IID_IDXGIFactory1, reinterpret_cast<void**>(&factory)))) {
                if (on_log_) on_log_("Error al inicializar DXGI.");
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
                        output_name_ = name;
                        break;
                    }
                    op->Release();
                }
                ad->Release();
            }
            factory->Release();

            if (!chosen_output || !chosen_adapter) {
                if (on_log_) on_log_("No se encontro la salida de monitor en DXGI.");
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                continue;
            }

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

            const int src_w = chosen_desc.DesktopCoordinates.right - chosen_desc.DesktopCoordinates.left;
            const int src_h = chosen_desc.DesktopCoordinates.bottom - chosen_desc.DesktopCoordinates.top;
            touch_rect_ = compute_touch_rect(src_w, src_h);

            // Optional GPU Video Processor for hardware letterbox scaling to 854x480
            ID3D11VideoDevice* vdev = nullptr;
            ID3D11VideoContext* vctx = nullptr;
            ID3D11VideoProcessorEnumerator* vpenum = nullptr;
            ID3D11VideoProcessor* vp = nullptr;
            ID3D11Texture2D* gpu_out = nullptr;
            ID3D11VideoProcessorOutputView* vp_out_view = nullptr;
            ID3D11Texture2D* staging = nullptr;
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
                        RECT dst_rc{};
                        dst_rc.left = static_cast<LONG>(touch_rect_.x0 * kVideoWidth);
                        dst_rc.top = static_cast<LONG>(touch_rect_.y0 * kVideoHeight);
                        dst_rc.right = static_cast<LONG>(touch_rect_.x1 * kVideoWidth);
                        dst_rc.bottom = static_cast<LONG>(touch_rect_.y1 * kVideoHeight);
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

            if (!use_vp) {
                D3D11_TEXTURE2D_DESC std_desc{};
                std_desc.Width = static_cast<UINT>(src_w);
                std_desc.Height = static_cast<UINT>(src_h);
                std_desc.MipLevels = 1;
                std_desc.ArraySize = 1;
                std_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                std_desc.SampleDesc.Count = 1;
                std_desc.Usage = D3D11_USAGE_STAGING;
                std_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                dev->CreateTexture2D(&std_desc, nullptr, &staging);
            }

            while (!stop_req_.load()) {
                DXGI_OUTDUPL_FRAME_INFO finfo{};
                IDXGIResource* res = nullptr;
                hr = dup->AcquireNextFrame(50, &finfo, &res);
                if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
                if (hr == DXGI_ERROR_ACCESS_LOST) break;
                if (FAILED(hr)) break;

                ID3D11Texture2D* tex = nullptr;
                if (SUCCEEDED(res->QueryInterface(IID_ID3D11Texture2D, reinterpret_cast<void**>(&tex))) && tex && staging) {
                    if (use_vp) {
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
                                    if (on_frame_) on_frame_(out.data(), PixelFormat::BGRA, src_w, src_h);
                                }
                            }
                            in_view->Release();
                        }
                    } else {
                        ctx->CopyResource(staging, tex);
                        D3D11_MAPPED_SUBRESOURCE map{};
                        if (SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &map))) {
                            scale_bgra_letterbox(static_cast<const uint8_t*>(map.pData), src_w, src_h,
                                                 static_cast<int>(map.RowPitch), out.data());
                            ctx->Unmap(staging, 0);
                            if (on_frame_) on_frame_(out.data(), PixelFormat::BGRA, src_w, src_h);
                        }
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
