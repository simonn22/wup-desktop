// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
//
// Windows audio capture backend using WASAPI Loopback (48 kHz, stereo, S16LE) with
// AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM, event-driven waiting (with polling fallback),
// real initialization status reporting, and automatic recovery on device changes.
#include "platform/windows/win_internal.h"

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmreg.h>
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace wup {

namespace {

#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#  define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#endif
#ifndef AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY
#  define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif
#ifndef AUDCLNT_E_DEVICE_INVALIDATED
#  define AUDCLNT_E_DEVICE_INVALIDATED static_cast<HRESULT>(0x88890004L)
#endif

template <typename T>
void safe_release(T*& p) {
    if (p) { p->Release(); p = nullptr; }
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 1) return {};
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n);
    return out;
}

class WindowsAudioCapture final : public IAudioCapture {
public:
    ~WindowsAudioCapture() override { stop(); }

    bool start(const AudioCaptureConfig& cfg,
               AudioSamplesCallback on_samples,
               LogCallback on_log) override {
        stop();
        cfg_ = cfg;
        on_samples_ = std::move(on_samples);
        on_log_ = std::move(on_log);
        stop_req_.store(false);

        auto ready_prom = std::make_shared<std::promise<bool>>();
        auto ready_fut = ready_prom->get_future();
        thread_ = std::thread([this, ready_prom]() { run_loop(ready_prom); });

        if (ready_fut.wait_for(std::chrono::seconds(3)) != std::future_status::ready) {
            stop();
            return false;
        }
        if (!ready_fut.get()) {
            stop();
            return false;
        }
        return true;
    }

    void stop() override {
        stop_req_.store(true);
        if (thread_.joinable()) thread_.join();
    }

private:
    void run_loop(const std::shared_ptr<std::promise<bool>>& ready_prom) {
        const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool need_uninit = (com_hr == S_OK || com_hr == S_FALSE);
        DWORD task_idx = 0;
        HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_idx);

        bool signalled_ready = false;
        auto signal_ready = [&](bool ok) {
            if (!signalled_ready) {
                signalled_ready = true;
                ready_prom->set_value(ok);
            }
        };

        std::vector<int16_t> silence;

        while (!stop_req_.load()) {
            IMMDeviceEnumerator* enumerator = nullptr;
            IMMDevice* device = nullptr;
            IAudioClient* client = nullptr;
            IAudioCaptureClient* capture = nullptr;
            HANDLE wake_ev = nullptr;
            bool use_event = false;
            bool device_lost = false;

            HRESULT hr = CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                          IID_IMMDeviceEnumerator, reinterpret_cast<void**>(&enumerator));
            if (SUCCEEDED(hr) && enumerator) {
                hr = E_FAIL;
                if (!cfg_.device.empty()) {
                    const std::wstring id = utf8_to_wide(cfg_.device);
                    hr = enumerator->GetDevice(id.c_str(), &device);
                }
                if (FAILED(hr) || !device) {
                    hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
                }
                if (SUCCEEDED(hr) && device &&
                    SUCCEEDED(device->Activate(IID_IAudioClient, CLSCTX_ALL, nullptr,
                                               reinterpret_cast<void**>(&client)))) {
                    WAVEFORMATEX fmt{};
                    fmt.wFormatTag = WAVE_FORMAT_PCM;
                    fmt.nChannels = 2;
                    fmt.nSamplesPerSec = kAudioRate;
                    fmt.wBitsPerSample = 16;
                    fmt.nBlockAlign = 4;
                    fmt.nAvgBytesPerSec = kAudioRate * 4;

                    const DWORD base_flags = AUDCLNT_STREAMFLAGS_LOOPBACK |
                                             AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                             AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
                    constexpr REFERENCE_TIME kBufDur = 200000; // 20 ms

                    wake_ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                    hr = E_FAIL;
                    if (wake_ev) {
                        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                                base_flags | AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                                kBufDur, 0, &fmt, nullptr);
                        if (SUCCEEDED(hr) && SUCCEEDED(client->SetEventHandle(wake_ev))) {
                            use_event = true;
                        } else {
                            // Recreate IAudioClient for polling fallback if driver rejected event callback
                            safe_release(client);
                            CloseHandle(wake_ev);
                            wake_ev = nullptr;
                            if (SUCCEEDED(device->Activate(IID_IAudioClient, CLSCTX_ALL, nullptr,
                                                           reinterpret_cast<void**>(&client)))) {
                                hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, base_flags, kBufDur, 0, &fmt, nullptr);
                            }
                        }
                    } else {
                        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, base_flags, kBufDur, 0, &fmt, nullptr);
                    }

                    if (SUCCEEDED(hr) && client &&
                        SUCCEEDED(client->GetService(IID_IAudioCaptureClient, reinterpret_cast<void**>(&capture))) &&
                        SUCCEEDED(client->Start())) {
                        const bool first = !signalled_ready;
                        signal_ready(true);
                        if (on_log_) {
                            on_log_(first
                                ? "Captura de audio WASAPI Loopback iniciada (48 kHz estereo)."
                                : "Captura de audio WASAPI Loopback reconectada tras cambio de dispositivo.");
                        }

                        while (!stop_req_.load()) {
                            UINT32 pkt_len = 0;
                            hr = capture->GetNextPacketSize(&pkt_len);
                            if (FAILED(hr)) {
                                device_lost = (hr == AUDCLNT_E_DEVICE_INVALIDATED);
                                break;
                            }
                            if (pkt_len == 0) {
                                if (use_event && wake_ev) {
                                    WaitForSingleObject(wake_ev, 20);
                                } else {
                                    Sleep(4);
                                }
                                continue;
                            }
                            while (pkt_len > 0 && !stop_req_.load()) {
                                BYTE* data = nullptr;
                                UINT32 frames = 0;
                                DWORD cflags = 0;
                                hr = capture->GetBuffer(&data, &frames, &cflags, nullptr, nullptr);
                                if (FAILED(hr)) {
                                    device_lost = (hr == AUDCLNT_E_DEVICE_INVALIDATED);
                                    break;
                                }
                                if (frames > 0 && on_samples_) {
                                    if (cflags & AUDCLNT_BUFFERFLAGS_SILENT) {
                                        if (silence.size() < static_cast<size_t>(frames) * 2) {
                                            silence.assign(static_cast<size_t>(frames) * 2, 0);
                                        }
                                        on_samples_(silence.data(), frames);
                                    } else if (data) {
                                        on_samples_(reinterpret_cast<const int16_t*>(data), frames);
                                    }
                                }
                                capture->ReleaseBuffer(frames);
                                hr = capture->GetNextPacketSize(&pkt_len);
                                if (FAILED(hr)) {
                                    device_lost = (hr == AUDCLNT_E_DEVICE_INVALIDATED);
                                    break;
                                }
                            }
                            if (device_lost) break;
                        }
                        client->Stop();
                    } else if (!signalled_ready && on_log_) {
                        on_log_("No se pudo inicializar WASAPI Loopback en 48 kHz.");
                    }
                }
            }

            if (wake_ev) CloseHandle(wake_ev);
            safe_release(capture);
            safe_release(client);
            safe_release(device);
            safe_release(enumerator);

            if (!signalled_ready) {
                signal_ready(false);
                break;
            }
            if (!device_lost || stop_req_.load()) break;
            // Wait briefly for Windows audio router to settle on the new endpoint.
            for (int i = 0; i < 10 && !stop_req_.load(); ++i) Sleep(25);
        }

        if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
        if (need_uninit) CoUninitialize();
    }

    AudioCaptureConfig cfg_{};
    AudioSamplesCallback on_samples_;
    LogCallback on_log_;
    std::atomic<bool> stop_req_{false};
    std::thread thread_;
};

} // namespace

std::unique_ptr<IAudioCapture> create_win_audio_capture() {
    return std::make_unique<WindowsAudioCapture>();
}

} // namespace wup
