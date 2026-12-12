// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include "platform/windows/win_internal.h"

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#include <initguid.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <audioclient.h>
#include <dwmapi.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <devguid.h>

#ifndef DWMWA_CLOAKED
#  define DWMWA_CLOAKED 14
#endif
#ifndef DN_HAS_PROBLEM
#  define DN_HAS_PROBLEM 0x00000400
#endif
#ifndef CM_PROB_DISABLED
#  define CM_PROB_DISABLED 0x00000016
#endif

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

#include "core/types.h"

namespace wup {

namespace {

std::string wide_to_utf8(const wchar_t* ws) {
    if (!ws || !*ws) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws, -1, out.data(), n, nullptr, nullptr);
    return out;
}

std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool is_virtual_display_string(const std::string& s) {
    const std::string l = to_lower(s);
    return l.find("virtual display") != std::string::npos ||
           l.find("mttvdd") != std::string::npos ||
           l.find("sudovda") != std::string::npos ||
           l.find("iddsampledriver") != std::string::npos ||
           l.find("virtualdisplaydriver") != std::string::npos;
}

std::string read_dev_reg_string(HDEVINFO hdev, SP_DEVINFO_DATA* data, DWORD prop) {
    DWORD reg_type = 0;
    DWORD needed = 0;
    SetupDiGetDeviceRegistryPropertyW(hdev, data, prop, &reg_type, nullptr, 0, &needed);
    if (needed < sizeof(wchar_t)) return {};
    std::vector<wchar_t> buf(needed / sizeof(wchar_t) + 2, L'\0');
    if (!SetupDiGetDeviceRegistryPropertyW(hdev, data, prop, &reg_type,
                                           reinterpret_cast<PBYTE>(buf.data()),
                                           static_cast<DWORD>(buf.size() * sizeof(wchar_t)),
                                           nullptr)) {
        return {};
    }
    return wide_to_utf8(buf.data());
}

bool dev_hardware_id_matches_vdd(HDEVINFO hdev, SP_DEVINFO_DATA* data) {
    DWORD reg_type = 0;
    DWORD needed = 0;
    SetupDiGetDeviceRegistryPropertyW(hdev, data, SPDRP_HARDWAREID, &reg_type, nullptr, 0, &needed);
    if (needed < sizeof(wchar_t)) return false;
    std::vector<wchar_t> buf(needed / sizeof(wchar_t) + 2, L'\0');
    if (!SetupDiGetDeviceRegistryPropertyW(hdev, data, SPDRP_HARDWAREID, &reg_type,
                                           reinterpret_cast<PBYTE>(buf.data()),
                                           static_cast<DWORD>(buf.size() * sizeof(wchar_t)),
                                           nullptr)) {
        return false;
    }
    const wchar_t* p = buf.data();
    const wchar_t* end = buf.data() + buf.size();
    while (p < end && *p != L'\0') {
        if (is_virtual_display_string(wide_to_utf8(p))) return true;
        while (p < end && *p != L'\0') ++p;
        ++p;
    }
    return false;
}

} // namespace

WindowsVddStatus probe_windows_virtual_display() {
    WindowsVddStatus detached{};

    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof(dd);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i) {
        const std::string dev_str = wide_to_utf8(dd.DeviceString);
        const std::string dev_id = wide_to_utf8(dd.DeviceID);
        if (is_virtual_display_string(dev_str) || is_virtual_display_string(dev_id)) {
            if ((dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) != 0) {
                return WindowsVddStatus{WindowsVddState::Active, wide_to_utf8(dd.DeviceName), dev_str};
            }
            if (detached.state == WindowsVddState::NotInstalled) {
                detached = WindowsVddStatus{WindowsVddState::Detached, wide_to_utf8(dd.DeviceName), dev_str};
            }
        }
        dd = {};
        dd.cb = sizeof(dd);
    }

    if (detached.state == WindowsVddState::Detached) {
        return detached;
    }

    // Fallback: inspect PnP Display adapters so we can distinguish a disabled/broken VDD
    // node (e.g. Root\MttVDD with CM_PROB_DISABLED) from a completely missing driver.
    HDEVINFO hdev = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY, nullptr, nullptr, DIGCF_PRESENT);
    if (hdev != INVALID_HANDLE_VALUE) {
        WindowsVddStatus fallback{};
        SP_DEVINFO_DATA data{};
        data.cbSize = sizeof(data);
        for (DWORD i = 0; SetupDiEnumDeviceInfo(hdev, i, &data); ++i) {
            const std::string desc = read_dev_reg_string(hdev, &data, SPDRP_DEVICEDESC);
            const std::string friendly = read_dev_reg_string(hdev, &data, SPDRP_FRIENDLYNAME);
            const bool matched = is_virtual_display_string(desc) ||
                                 is_virtual_display_string(friendly) ||
                                 dev_hardware_id_matches_vdd(hdev, &data);
            if (!matched) continue;

            const std::string label = !friendly.empty() ? friendly : (!desc.empty() ? desc : "Virtual Display Driver");
            ULONG dev_status = 0;
            ULONG problem_num = 0;
            if (CM_Get_DevNode_Status(&dev_status, &problem_num, data.DevInst, 0) == CR_SUCCESS) {
                if ((dev_status & DN_HAS_PROBLEM) != 0) {
                    if (problem_num == CM_PROB_DISABLED) {
                        fallback = WindowsVddStatus{
                            WindowsVddState::DisabledOrError, {},
                            "Instalado pero deshabilitado en el Administrador de dispositivos (" + label + ")"
                        };
                    } else {
                        fallback = WindowsVddStatus{
                            WindowsVddState::DisabledOrError, {},
                            "Instalado con error de dispositivo (" + label + ", codigo " + std::to_string(problem_num) + ")"
                        };
                    }
                    break;
                }
                fallback = WindowsVddStatus{WindowsVddState::Detached, {}, label};
            }
        }
        SetupDiDestroyDeviceInfoList(hdev);
        if (fallback.state != WindowsVddState::NotInstalled) {
            return fallback;
        }
    }

    return WindowsVddStatus{};
}

std::string find_windows_virtual_display_device() {
    const WindowsVddStatus st = probe_windows_virtual_display();
    return (st.state == WindowsVddState::Active) ? st.device_name : std::string{};
}

namespace {

class WindowsDesktopEnv final : public IDesktopEnv {
public:
    DesktopCapabilities capabilities() const override {
        DesktopCapabilities c;
        c.os_name = "Windows";
        c.session_type = "win32";
        c.desktop_name = "windows";
        c.supports_virtual_monitor = true;
        c.supports_native_virtual = false;
        c.supports_window_capture = true;
        c.supports_hw_scale = true;
        c.supports_audio_sink = false;
        c.supports_per_app_audio = false;
        c.supports_touch_mapping = true;
        c.supports_remember_source = false;
        return c;
    }

    std::vector<OutputInfo> list_outputs() override {
        struct Ctx {
            std::vector<OutputInfo> list;
            std::string vdev;
        } ctx;
        ctx.vdev = find_windows_virtual_display_device();

        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hmon, HDC, LPRECT, LPARAM lparam) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lparam);
            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(hmon, &mi)) {
                OutputInfo info;
                info.name = wide_to_utf8(mi.szDevice);
                info.x = mi.rcMonitor.left;
                info.y = mi.rcMonitor.top;
                info.width = mi.rcMonitor.right - mi.rcMonitor.left;
                info.height = mi.rcMonitor.bottom - mi.rcMonitor.top;
                info.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
                info.is_virtual = (!c->vdev.empty() && info.name == c->vdev);
                c->list.push_back(info);
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&ctx));
        return ctx.list;
    }

    std::vector<WindowInfo> list_windows() override {
        std::vector<WindowInfo> wins;
        EnumWindows([](HWND hwnd, LPARAM lparam) -> BOOL {
            if (!IsWindowVisible(hwnd)) return TRUE;
            BOOL cloaked = FALSE;
            DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
            if (cloaked) return TRUE;
            wchar_t title[256]{};
            const int len = GetWindowTextW(hwnd, title, 255);
            if (len <= 0) return TRUE;
            auto* out = reinterpret_cast<std::vector<WindowInfo>*>(lparam);
            out->push_back(WindowInfo{reinterpret_cast<uint64_t>(hwnd), wide_to_utf8(title), {}});
            return TRUE;
        }, reinterpret_cast<LPARAM>(&wins));
        return wins;
    }

    std::vector<AudioSourceInfo> list_audio_sources() override {
        std::vector<AudioSourceInfo> out;
        const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const bool need_uninit = (com_hr == S_OK || com_hr == S_FALSE);
        IMMDeviceEnumerator* enumerator = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL,
                                       IID_IMMDeviceEnumerator, reinterpret_cast<void**>(&enumerator)))) {
            IMMDeviceCollection* col = nullptr;
            if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col)) && col) {
                UINT count = 0;
                col->GetCount(&count);
                for (UINT i = 0; i < count; ++i) {
                    IMMDevice* dev = nullptr;
                    if (FAILED(col->Item(i, &dev)) || !dev) continue;
                    LPWSTR wid = nullptr;
                    dev->GetId(&wid);
                    IPropertyStore* props = nullptr;
                    std::string desc;
                    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
                        PROPVARIANT pv{};
                        PropVariantInit(&pv);
                        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
                            desc = wide_to_utf8(pv.pwszVal);
                        }
                        PropVariantClear(&pv);
                        props->Release();
                    }
                    if (wid) {
                        const std::string id = wide_to_utf8(wid);
                        out.push_back(AudioSourceInfo{id, desc.empty() ? id : desc, true, false});
                        CoTaskMemFree(wid);
                    }
                    dev->Release();
                }
                col->Release();
            }
            enumerator->Release();
        }
        if (need_uninit) CoUninitialize();
        return out;
    }

    bool map_touch_to_output(const std::string& output_name, const std::string&, std::string& message) override {
        message = "Tactil asignado al rectangulo de la salida " + output_name + " (Windows Touch Injection).";
        return true;
    }

    void unmap_touch() override {}

    std::string manual_touch_hint() const override {
        return "Tactil: Windows Touch Injection proyecta directamente sobre el monitor elegido.";
    }

    std::vector<DoctorCheck> run_doctor() override {
        std::vector<DoctorCheck> checks;
        checks.push_back({"Entorno", true, false, "Windows (DXGI / Direct3D 11 / WASAPI)", ""});

        // 1. ViGEmClient.dll + ViGEmBus driver
        HMODULE vigem = LoadLibraryW(L"ViGEmClient.dll");
        const bool has_vigem_dll = (vigem != nullptr);
        if (vigem) FreeLibrary(vigem);
        checks.push_back({
            "Mando virtual (ViGEmBus)", has_vigem_dll, false,
            has_vigem_dll ? "ViGEmClient.dll disponible" : "Falta ViGEmClient.dll / driver ViGEmBus",
            has_vigem_dll ? "" : "Ejecuta el instalador de WUP Desktop con la opcion ViGEmBus activada."
        });

        // 2. Virtual Display Driver
        const WindowsVddStatus vdd = probe_windows_virtual_display();
        switch (vdd.state) {
        case WindowsVddState::Active:
            checks.push_back({
                "Monitor virtual (VDD / SudoVDA)", true, false,
                "Detectado en " + vdd.device_name,
                ""
            });
            break;
        case WindowsVddState::DisabledOrError:
            checks.push_back({
                "Monitor virtual (VDD / SudoVDA)", false, true,
                vdd.detail,
                "Habilita \"Virtual Display Driver\" en el Administrador de dispositivos (Adaptadores de pantalla) o reinstala WUP Desktop."
            });
            break;
        case WindowsVddState::Detached:
            checks.push_back({
                "Monitor virtual (VDD / SudoVDA)", false, true,
                "Instalado pero desconectado del escritorio (" + (vdd.detail.empty() ? "VDD" : vdd.detail) + ")",
                "Activa \"Extender estas pantallas\" en Configuracion de pantalla de Windows (Win+P) y verifica C:\\VirtualDisplayDriver\\vdd_settings.xml."
            });
            break;
        case WindowsVddState::NotInstalled:
        default:
            checks.push_back({
                "Monitor virtual (VDD / SudoVDA)", false, true,
                "No detectado (el modo monitor real funciona igualmente)",
                "Activa el driver de monitor virtual en el instalador de WUP Desktop."
            });
            break;
        }

        // 3. DSU UDP port 26760
        WSADATA wsa{};
        bool dsu_free = false;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) {
            SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
            if (s != INVALID_SOCKET) {
                sockaddr_in a{};
                a.sin_family = AF_INET;
                a.sin_port = htons(kDsuPort);
                a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                dsu_free = (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0);
                closesocket(s);
            }
            WSACleanup();
        }
        checks.push_back({
            "Puerto DSU (26760/udp)", dsu_free, !dsu_free,
            dsu_free ? "Libre" : "En uso por otra aplicacion",
            ""
        });

        return checks;
    }

    void cleanup_leftovers(LogCallback on_log) override {
        if (on_log) on_log("Limpieza completada en Windows.");
    }
};

} // namespace

std::unique_ptr<IDesktopEnv> create_win_desktop_env() {
    return std::make_unique<WindowsDesktopEnv>();
}

} // namespace wup
