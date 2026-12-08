// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
//
// Windows audio capture backend using WASAPI Loopback (48 kHz, stereo, S16LE) with
// AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM for transparent engine-side resampling.
#include "platform/windows/win_internal.h"

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>

#include <atomic>
#include <cstring>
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
        thread_ = std::thread([this]() { run_loop(); });
        return true;
    }

    void stop() override {
        stop_req_.store(true);
        if (thread_.joinable()) thread_.join();
    }

private:
    void run_loop() {
        const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        DWORD task_idx = 0;
        HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_idx);

        IMMDeviceEnumerator* enumerator = nullptr;
        IMMDevice* device = nullptr;
        IAudioClient* client = nullptr;
        IAudioCaptureClient* capture = nullptr;

        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                       __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator)))) {
            HRESULT hr = E_FAIL;
            if (!cfg_.device.empty()) {
                const std::wstring id = utf8_to_wide(cfg_.device);
                hr = enumerator->GetDevice(id.c_str(), &device);
            }
            if (FAILED(hr) || !device) {
                hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
            }
            if (SUCCEEDED(hr) && device &&
                SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                           reinterpret_cast<void**>(&client)))) {
                WAVEFORMATEX fmt{};
                fmt.wFormatTag = WAVE_FORMAT_PCM;
                fmt.nChannels = 2;
                fmt.nSamplesPerSec = kAudioRate;
                fmt.wBitsPerSample = 16;
                fmt.nBlockAlign = 4;
                fmt.nAvgBytesPerSec = kAudioRate * 4;

                const DWORD flags = AUDCLNT_STREAMFLAGS_LOOPBACK |
                                    AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                    AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
                constexpr REFERENCE_TIME kBufDur = 200000; // 20 ms
                if (SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, kBufDur, 0, &fmt, nullptr)) &&
                    SUCCEEDED(client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&capture))) &&
                    SUCCEEDED(client->Start())) {
                    if (on_log_) on_log_("Captura de audio WASAPI Loopback iniciada (48 kHz estereo).");
                    std::vector<int16_t> silence;

                    while (!stop_req_.load()) {
                        UINT32 pkt_len = 0;
                        if (FAILED(capture->GetNextPacketSize(&pkt_len))) break;
                        if (pkt_len == 0) {
                            Sleep(4);
                            continue;
                        }
                        while (pkt_len > 0 && !stop_req_.load()) {
                            BYTE* data = nullptr;
                            UINT32 frames = 0;
                            DWORD cflags = 0;
                            if (FAILED(capture->GetBuffer(&data, &frames, &cflags, nullptr, nullptr))) break;
                            if (frames > 0 && on_samples_) {
                                if (cflags & AUDCLNT_BUFFERFLAGS_SILENT) {
                                    silence.assign(static_cast<size_t>(frames) * 2, 0);
                                    on_samples_(silence.data(), frames);
                                } else if (data) {
                                    on_samples_(reinterpret_cast<const int16_t*>(data), frames);
                                }
                            }
                            capture->ReleaseBuffer(frames);
                            if (FAILED(capture->GetNextPacketSize(&pkt_len))) break;
                        }
                    }
                    client->Stop();
                } else if (on_log_) {
                    on_log_("No se pudo inicializar WASAPI Loopback en 48 kHz.");
                }
            }
        }

        safe_release(capture);
        safe_release(client);
        safe_release(device);
        safe_release(enumerator);
        if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
        if (SUCCEEDED(com_hr)) CoUninitialize();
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
