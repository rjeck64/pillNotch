#include "services/SystemOsdService.hpp"
#include "services/Win32Helper.hpp"

#include <endpointvolume.h>
#include <highlevelmonitorconfigurationapi.h>
#include <mmdeviceapi.h>
#include <objbase.h>
#include <physicalmonitorenumerationapi.h>
#include <wbemidl.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

namespace pn {

namespace {

constexpr GUID kPillNotchAudioContextGuid = {
    0x7A4B9F12, 0x3D6E, 0x4A18, { 0x9C, 0x22, 0x51, 0xE8, 0xB0, 0x04, 0xF3, 0x91 }
};

double GetWindowDpiScale(HWND hwnd, const ScreenBounds& screen) {
    UINT dpi = GetDpiForWindow(hwnd);
    if (dpi >= 96) return static_cast<double>(dpi) / 96.0;
    return std::max(1.0, screen.width >= 2560 ? 1.5 : 1.0);
}

bool IsWin11OrNewer() {
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOEXW*);
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
        if (fn) {
            OSVERSIONINFOEXW os{};
            os.dwOSVersionInfoSize = sizeof(os);
            if (fn(&os) == 0) {
                return os.dwBuildNumber >= 22000;
            }
        }
    }
    return true;
}

bool IsNativeHardwareOsdWindow(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t cls[128]{};
    if (GetClassNameW(hwnd, cls, 128) <= 0) return false;

    static const bool kIsWin11 = IsWin11OrNewer();
    bool classMatch = kIsWin11
        ? (wcscmp(cls, L"XamlExplorerHostIslandWindow") == 0)
        : (wcscmp(cls, L"NativeHWNDHost") == 0);
    if (!classMatch) return false;

    if (GetWindowTextLengthW(hwnd) > 0) return false;

    RECT rect{};
    if (!GetWindowRect(hwnd, &rect)) return false;
    ScreenBounds primary = Win32Helper::GetPrimaryScreenBounds(nullptr);

    int width = rect.right - rect.left;
    int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) return false;

    double dpi = GetWindowDpiScale(hwnd, primary);
    if (kIsWin11) {
        if (width < 70 * dpi || width > 310 * dpi || height < 24 * dpi || height > 125 * dpi) {
            return false;
        }
        double winCx = (rect.left + rect.right) / 2.0;
        double scrCx = primary.left + primary.width / 2.0;
        if (std::abs(winCx - scrCx) > 100.0 * dpi) return false;
        if (rect.bottom < primary.top + primary.height - 200.0 * dpi) return false;
    } else {
        if (!FindWindowExW(hwnd, nullptr, L"DirectUIHWND", nullptr)) return false;
        if (width > 280 * dpi || height > 220 * dpi) return false;
        if (rect.left > primary.left + 200 * dpi || rect.top > primary.top + 200 * dpi) return false;
    }

    std::string proc = Win32Helper::GetProcessNameForWindow(hwnd);
    return _stricmp(proc.c_str(), "explorer") == 0 ||
           _stricmp(proc.c_str(), "ShellExperienceHost") == 0;
}

bool ConnectRootWmi(IWbemLocator** outLoc, IWbemServices** outSvc) {
    *outLoc = nullptr;
    *outSvc = nullptr;
    IWbemLocator* locator = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IWbemLocator, reinterpret_cast<void**>(&locator))) || !locator) {
        return false;
    }
    IWbemServices* svc = nullptr;
    BSTR ns = SysAllocString(L"ROOT\\WMI");
    bool ok = SUCCEEDED(locator->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &svc)) && svc;
    SysFreeString(ns);
    if (!ok) {
        locator->Release();
        return false;
    }
    CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                      RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    *outLoc = locator;
    *outSvc = svc;
    return true;
}

int ReadWmiBrightnessFromService(IWbemServices* svc) {
    if (!svc) return -1;
    int result = -1;
    IEnumWbemClassObject* enumerator = nullptr;
    BSTR lang = SysAllocString(L"WQL");
    BSTR query = SysAllocString(L"SELECT CurrentBrightness FROM WmiMonitorBrightness");
    if (SUCCEEDED(svc->ExecQuery(lang, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &enumerator)) && enumerator) {
        IWbemClassObject* obj = nullptr;
        ULONG ret = 0;
        if (SUCCEEDED(enumerator->Next(1500, 1, &obj, &ret)) && ret > 0 && obj) {
            VARIANT v{};
            VariantInit(&v);
            if (SUCCEEDED(obj->Get(L"CurrentBrightness", 0, &v, nullptr, nullptr))) {
                if (v.vt == VT_UI1) result = std::clamp<int>(v.bVal, 0, 100);
                else if (v.vt == VT_I4) result = std::clamp<int>(v.lVal, 0, 100);
            }
            VariantClear(&v);
            obj->Release();
        }
        enumerator->Release();
    }
    SysFreeString(query);
    SysFreeString(lang);
    return result;
}

int TryReadWmiBrightnessDirect() {
    IWbemLocator* locator = nullptr;
    IWbemServices* svc = nullptr;
    if (!ConnectRootWmi(&locator, &svc)) return -1;
    int result = ReadWmiBrightnessFromService(svc);
    svc->Release();
    locator->Release();
    return result;
}

bool TryWriteWmiBrightnessDirect(int percent) {
    IWbemLocator* locator = nullptr;
    IWbemServices* svc = nullptr;
    if (!ConnectRootWmi(&locator, &svc)) return false;

    bool updated = false;
    IEnumWbemClassObject* enumerator = nullptr;
    BSTR lang = SysAllocString(L"WQL");
    BSTR query = SysAllocString(L"SELECT __PATH FROM WmiMonitorBrightnessMethods");
    if (SUCCEEDED(svc->ExecQuery(lang, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &enumerator)) && enumerator) {
        IWbemClassObject* clsObj = nullptr;
        BSTR clsName = SysAllocString(L"WmiMonitorBrightnessMethods");
        if (SUCCEEDED(svc->GetObject(clsName, 0, nullptr, &clsObj, nullptr)) && clsObj) {
            IWbemClassObject* inSig = nullptr;
            BSTR methodName = SysAllocString(L"WmiSetBrightness");
            if (SUCCEEDED(clsObj->GetMethod(methodName, 0, &inSig, nullptr)) && inSig) {
                IWbemClassObject* inParams = nullptr;
                if (SUCCEEDED(inSig->SpawnInstance(0, &inParams)) && inParams) {
                    VARIANT vTimeout{}, vBright{};
                    VariantInit(&vTimeout);
                    vTimeout.vt = VT_I4;
                    vTimeout.lVal = 1;
                    inParams->Put(L"Timeout", 0, &vTimeout, 0);

                    VariantInit(&vBright);
                    vBright.vt = VT_UI1;
                    vBright.bVal = static_cast<BYTE>(std::clamp(percent, 0, 100));
                    inParams->Put(L"Brightness", 0, &vBright, 0);

                    IWbemClassObject* inst = nullptr;
                    ULONG ret = 0;
                    while (SUCCEEDED(enumerator->Next(1000, 1, &inst, &ret)) && ret > 0 && inst) {
                        VARIANT pathVar{};
                        VariantInit(&pathVar);
                        if (SUCCEEDED(inst->Get(L"__PATH", 0, &pathVar, nullptr, nullptr)) &&
                            pathVar.vt == VT_BSTR && pathVar.bstrVal) {
                            if (SUCCEEDED(svc->ExecMethod(pathVar.bstrVal, methodName, 0, nullptr, inParams, nullptr, nullptr))) {
                                updated = true;
                            }
                        }
                        VariantClear(&pathVar);
                        inst->Release();
                    }
                    inParams->Release();
                }
                inSig->Release();
            }
            SysFreeString(methodName);
            clsObj->Release();
        }
        SysFreeString(clsName);
        enumerator->Release();
    }
    SysFreeString(query);
    SysFreeString(lang);
    svc->Release();
    locator->Release();
    return updated;
}

template <typename Fn>
bool ForEachPrimaryPhysicalMonitor(std::mutex& ddcMutex, Fn&& fn) {
    std::lock_guard lk(ddcMutex);
    HMONITOR hMon = MonitorFromPoint(POINT{ 1, 1 }, MONITOR_DEFAULTTOPRIMARY);
    DWORD count = 0;
    if (!hMon || !GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, &count) || count == 0) {
        return false;
    }
    std::vector<PHYSICAL_MONITOR> mons(count);
    if (!GetPhysicalMonitorsFromHMONITOR(hMon, count, mons.data())) {
        return false;
    }
    bool ok = fn(mons);
    DestroyPhysicalMonitors(count, mons.data());
    return ok;
}

int TryReadDdcBrightnessDirect(std::mutex& ddcMutex) {
    int outPct = -1;
    ForEachPrimaryPhysicalMonitor(ddcMutex, [&](const std::vector<PHYSICAL_MONITOR>& mons) {
        for (const auto& m : mons) {
            DWORD minV = 0, curV = 0, maxV = 0;
            if (GetMonitorBrightness(m.hPhysicalMonitor, &minV, &curV, &maxV) && maxV > minV) {
                double pct = static_cast<double>(curV - minV) * 100.0 / static_cast<double>(maxV - minV);
                outPct = std::clamp(static_cast<int>(std::llround(pct)), 0, 100);
                return true;
            }
        }
        return false;
    });
    return outPct;
}

bool TryWriteDdcBrightnessDirect(std::mutex& ddcMutex, int percent) {
    return ForEachPrimaryPhysicalMonitor(ddcMutex, [&](const std::vector<PHYSICAL_MONITOR>& mons) {
        bool ok = false;
        for (const auto& m : mons) {
            DWORD minV = 0, curV = 0, maxV = 0;
            if (GetMonitorBrightness(m.hPhysicalMonitor, &minV, &curV, &maxV) && maxV > minV) {
                DWORD raw = minV + static_cast<DWORD>(std::llround((std::clamp(percent, 0, 100) / 100.0) * (maxV - minV)));
                if (SetMonitorBrightness(m.hPhysicalMonitor, raw)) {
                    ok = true;
                }
            }
        }
        return ok;
    });
}

} // namespace

struct SystemOsdService::Impl : std::enable_shared_from_this<Impl> {
    class DeviceNotifyClient final : public IMMNotificationClient {
    public:
        explicit DeviceNotifyClient(std::weak_ptr<Impl> owner) : _owner(std::move(owner)) {}
        ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++_refs); }
        ULONG STDMETHODCALLTYPE Release() override {
            LONG r = --_refs;
            if (r == 0) delete this;
            return static_cast<ULONG>(r);
        }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
            if (!ppv) return E_POINTER;
            if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
                *ppv = static_cast<IMMNotificationClient*>(this);
                AddRef();
                return S_OK;
            }
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
        HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
            auto owner = _owner.lock();
            if (owner && flow == eRender && role == eMultimedia && !owner->disposed.load()) {
                if (owner->notifyHwnd) {
                    PostMessageW(owner->notifyHwnd, kInternalWmAudioDeviceReset, 0, 0);
                }
            }
            return S_OK;
        }
    private:
        std::atomic<LONG> _refs{1};
        std::weak_ptr<Impl> _owner;
    };

    class VolumeCallback final : public IAudioEndpointVolumeCallback {
    public:
        explicit VolumeCallback(std::weak_ptr<Impl> owner) : _owner(std::move(owner)) {}
        ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++_refs); }
        ULONG STDMETHODCALLTYPE Release() override {
            LONG r = --_refs;
            if (r == 0) delete this;
            return static_cast<ULONG>(r);
        }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
            if (!ppv) return E_POINTER;
            if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioEndpointVolumeCallback)) {
                *ppv = static_cast<IAudioEndpointVolumeCallback*>(this);
                AddRef();
                return S_OK;
            }
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA pNotify) override {
            auto owner = _owner.lock();
            if (!owner || !pNotify || owner->disposed.load() || !owner->enableSystemOsd.load()) return S_OK;
            if (IsEqualGUID(pNotify->guidEventContext, kPillNotchAudioContextGuid) &&
                (GetTickCount64() - owner->lastSelfVolumeTicks.load()) < 400ULL) {
                return S_OK;
            }
            int pct = std::clamp(static_cast<int>(std::llround(pNotify->fMasterVolume * 100.0f)), 0, 100);
            bool muted = pNotify->bMuted != FALSE;
            owner->EmitVolumeOsd(pct, muted);
            return S_OK;
        }
    private:
        std::atomic<LONG> _refs{1};
        std::weak_ptr<Impl> _owner;
    };

    class WmiBrightnessSink final : public IWbemObjectSink {
    public:
        explicit WmiBrightnessSink(std::weak_ptr<Impl> owner) : _owner(std::move(owner)) {}
        ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++_refs); }
        ULONG STDMETHODCALLTYPE Release() override {
            LONG r = --_refs;
            if (r == 0) delete this;
            return static_cast<ULONG>(r);
        }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
            if (!ppv) return E_POINTER;
            if (riid == __uuidof(IUnknown) || riid == __uuidof(IWbemObjectSink)) {
                *ppv = static_cast<IWbemObjectSink*>(this);
                AddRef();
                return S_OK;
            }
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        HRESULT STDMETHODCALLTYPE Indicate(LONG lObjectCount, IWbemClassObject** apObjArray) override {
            auto owner = _owner.lock();
            if (!owner || owner->disposed.load() || !owner->enableSystemOsd.load()) return WBEM_S_NO_ERROR;
            for (LONG i = 0; i < lObjectCount; ++i) {
                if (!apObjArray[i]) continue;
                VARIANT v{};
                VariantInit(&v);
                if (SUCCEEDED(apObjArray[i]->Get(L"Brightness", 0, &v, nullptr, nullptr))) {
                    int pct = -1;
                    if (v.vt == VT_UI1) pct = std::clamp<int>(v.bVal, 0, 100);
                    else if (v.vt == VT_I4) pct = std::clamp<int>(v.lVal, 0, 100);
                    if (pct >= 0) {
                        owner->lastBrightnessPercent.store(pct);
                        owner->EmitBrightnessOsd(pct);
                    }
                }
                VariantClear(&v);
            }
            return WBEM_S_NO_ERROR;
        }
        HRESULT STDMETHODCALLTYPE SetStatus(LONG, HRESULT, BSTR, IWbemClassObject*) override {
            return WBEM_S_NO_ERROR;
        }
    private:
        std::atomic<LONG> _refs{1};
        std::weak_ptr<Impl> _owner;
    };

    HWND notifyHwnd = nullptr;
    UINT msgOsdEvent = 0;

    std::atomic<bool> disposed{false};
    std::atomic<bool> enableSystemOsd{true};
    std::atomic<bool> takeOverVolumeKeys{true};
    std::atomic<bool> suppressNativeOsd{true};
    std::atomic<bool> showKeyLockOsd{true};
    std::atomic<bool> showPowerOsd{true};

    std::atomic<bool> backendsStarted{false};
    std::atomic<bool> isVolumeAvailable{false};
    std::atomic<bool> isWmiBrightnessAvailable{false};
    std::atomic<bool> isDdcBrightnessAvailable{false};
    std::atomic<int> lastBrightnessPercent{-1};
    std::atomic<ULONGLONG> lastSelfVolumeTicks{0};
    BYTE lastAcLineStatus = 255;

    std::mutex audioMutex;
    IMMDeviceEnumerator* devEnum = nullptr;
    IMMDevice* activeDevice = nullptr;
    IAudioEndpointVolume* endpointVol = nullptr;
    DeviceNotifyClient* devNotify = nullptr;
    VolumeCallback* volCb = nullptr;

    std::mutex ddcMutex;
    std::mutex brightMutex;
    std::condition_variable brightCv;
    int pendingBrightTarget = -1;
    bool pendingBrightRead = false;
    bool pendingAdjustRead = false;
    int pendingAdjustDelta = 0;
    std::thread brightWorker;

    std::thread wmiWatchThread;
    HANDLE stopEvent = nullptr;

    HHOOK keyboardHook = nullptr;
    HWINEVENTHOOK winEventHook = nullptr;

    static inline std::weak_ptr<Impl> s_instance;
    static constexpr UINT_PTR kTimerLockRead = 0x5101;
    int pendingLockVk = 0;

    static VOID CALLBACK LockKeyTimerProc(HWND hwnd, UINT, UINT_PTR id, DWORD) {
        KillTimer(hwnd, id);
        auto self = s_instance.lock();
        if (!self || self->disposed.load() || !self->enableSystemOsd.load() || !self->showKeyLockOsd.load()) return;
        int vk = self->pendingLockVk;
        if (!vk) return;
        const char* label = (vk == VK_CAPITAL) ? "Caps Lock" : (vk == VK_NUMLOCK ? "Num Lock" : "Scroll Lock");
        bool isOn = (GetKeyState(vk) & 0x0001) != 0;
        self->EmitOsd({
            SystemOsdKind::KeyLock,
            label,
            isOn ? "AKTIF" : "NONAKTIF",
            isOn ? 100 : 0,
            false,
            isOn,
            false
        });
    }

    static LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
        auto self = s_instance.lock();
        if (nCode >= 0 && self && !self->disposed.load() && self->enableSystemOsd.load()) {
            bool isDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
            bool isUp = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
            if (isDown || isUp) {
                const auto* info = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
                DWORD vk = info->vkCode;
                if (self->takeOverVolumeKeys.load() && self->isVolumeAvailable.load() &&
                    (vk == VK_VOLUME_MUTE || vk == VK_VOLUME_DOWN || vk == VK_VOLUME_UP)) {
                    if (isDown && self->notifyHwnd) {
                        PostMessageW(self->notifyHwnd, kInternalWmVolumeKey, static_cast<WPARAM>(vk), 0);
                    }
                    return 1;
                }
                if (self->showKeyLockOsd.load() && isDown &&
                    (vk == VK_CAPITAL || vk == VK_NUMLOCK || vk == VK_SCROLL)) {
                    if (self->notifyHwnd) {
                        PostMessageW(self->notifyHwnd, kInternalWmLockKeyRead, static_cast<WPARAM>(vk), 0);
                    }
                }
            }
        }
        return CallNextHookEx(self ? self->keyboardHook : nullptr, nCode, wParam, lParam);
    }

    static void CALLBACK WinEventProc(HWINEVENTHOOK, DWORD, HWND hwnd, LONG idObject, LONG, DWORD, DWORD) {
        auto self = s_instance.lock();
        if (!self || self->disposed.load() || !self->enableSystemOsd.load() || !hwnd || idObject != 0) return;
        if (!IsNativeHardwareOsdWindow(hwnd)) return;

        if (self->suppressNativeOsd.load()) {
            ShowWindow(hwnd, SW_HIDE);
        }
        if (self->notifyHwnd) {
            PostMessageW(self->notifyHwnd, kInternalWmBrightnessFallback, 0, 0);
        }
    }

    void EmitOsd(SystemOsdEvent evt) {
        if (disposed.load() || !notifyHwnd || !msgOsdEvent) return;
        auto* copy = new SystemOsdEvent(std::move(evt));
        if (!PostMessageW(notifyHwnd, msgOsdEvent, 0, reinterpret_cast<LPARAM>(copy))) {
            delete copy;
        }
    }

    void EmitVolumeOsd(int pct, bool muted) {
        EmitOsd({
            SystemOsdKind::Volume,
            muted ? "Volume (Mute)" : "Volume",
            muted ? "Muted" : (std::to_string(pct) + "%"),
            pct,
            muted,
            !muted && pct > 0,
            true
        });
    }

    void EmitBrightnessOsd(int pct) {
        EmitOsd({
            SystemOsdKind::Brightness,
            "Brightness",
            std::to_string(pct) + "%",
            pct,
            false,
            pct > 0,
            true
        });
    }

    void InitializeCoreAudio() {
        std::lock_guard lk(audioMutex);
        ReleaseAudioEndpointLocked();

        if (!devEnum) {
            if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                        __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&devEnum)))) {
                devEnum = nullptr;
            }
            if (devEnum && !devNotify) {
                devNotify = new DeviceNotifyClient(weak_from_this());
                devEnum->RegisterEndpointNotificationCallback(devNotify);
            }
        }

        if (devEnum) {
            if (SUCCEEDED(devEnum->GetDefaultAudioEndpoint(eRender, eMultimedia, &activeDevice)) && activeDevice) {
                if (SUCCEEDED(activeDevice->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL,
                                                     nullptr, reinterpret_cast<void**>(&endpointVol))) && endpointVol) {
                    volCb = new VolumeCallback(weak_from_this());
                    endpointVol->RegisterControlChangeNotify(volCb);
                    isVolumeAvailable.store(true);
                }
            }
        }
    }

    void ReleaseAudioEndpointLocked() {
        isVolumeAvailable.store(false);
        if (endpointVol) {
            if (volCb) {
                endpointVol->UnregisterControlChangeNotify(volCb);
            }
            endpointVol->Release();
            endpointVol = nullptr;
        }
        if (volCb) {
            volCb->Release();
            volCb = nullptr;
        }
        if (activeDevice) {
            activeDevice->Release();
            activeDevice = nullptr;
        }
    }

    void EnsureActiveBackendsStarted() {
        if (disposed.load() || !enableSystemOsd.load() || backendsStarted.exchange(true)) return;
        InitializeCoreAudio();
        if (!stopEvent) {
            stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        }
        std::weak_ptr<Impl> weakSelf = shared_from_this();
        wmiWatchThread = std::thread([weakSelf]() {
            if (auto self = weakSelf.lock()) {
                self->WmiWatcherLoop();
            }
        });
    }

    void EnsureBrightWorkerStartedLocked() {
        if (disposed.load() || brightWorker.joinable()) return;
        std::weak_ptr<Impl> weakSelf = shared_from_this();
        brightWorker = std::thread([weakSelf]() {
            if (auto self = weakSelf.lock()) {
                self->BrightnessWorkerLoop();
            }
        });
    }

    void SyncHooks() {
        bool masterOn = enableSystemOsd.load() && !disposed.load();
        bool needKeyboardHook = masterOn && (takeOverVolumeKeys.load() || showKeyLockOsd.load());
        bool needWinEventHook = masterOn && (suppressNativeOsd.load() || !isWmiBrightnessAvailable.load());

        if (needKeyboardHook) {
            if (!keyboardHook) {
                keyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, GetModuleHandleW(nullptr), 0);
            }
        } else if (keyboardHook) {
            UnhookWindowsHookEx(keyboardHook);
            keyboardHook = nullptr;
        }

        if (needWinEventHook) {
            if (!winEventHook) {
                winEventHook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW,
                                               nullptr, WinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT);
            }
        } else if (winEventHook) {
            UnhookWinEvent(winEventHook);
            winEventHook = nullptr;
        }
    }

    int ReadBrightnessSyncInternal() {
        int wmi = TryReadWmiBrightnessDirect();
        if (wmi >= 0) {
            isWmiBrightnessAvailable.store(true);
            lastBrightnessPercent.store(wmi);
            return wmi;
        }
        int ddc = TryReadDdcBrightnessDirect(ddcMutex);
        if (ddc >= 0) {
            isDdcBrightnessAvailable.store(true);
            lastBrightnessPercent.store(ddc);
            return ddc;
        }
        return lastBrightnessPercent.load();
    }

    void BrightnessWorkerLoop() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        while (true) {
            int writeTarget = -1;
            bool doRead = false;
            bool doAdjustRead = false;
            int adjustDelta = 0;
            {
                std::unique_lock lk(brightMutex);
                brightCv.wait(lk, [this]() {
                    return disposed.load() || pendingBrightTarget >= 0 || pendingBrightRead || pendingAdjustRead;
                });
                if (disposed.load()) break;
                writeTarget = pendingBrightTarget;
                pendingBrightTarget = -1;
                doRead = pendingBrightRead;
                pendingBrightRead = false;
                doAdjustRead = pendingAdjustRead;
                pendingAdjustRead = false;
                adjustDelta = pendingAdjustDelta;
                pendingAdjustDelta = 0;
            }
            if (doRead) {
                int prev = lastBrightnessPercent.load();
                int curr = ReadBrightnessSyncInternal();
                if (curr >= 0 && curr != prev && enableSystemOsd.load()) {
                    EmitBrightnessOsd(curr);
                }
            }
            if (doAdjustRead) {
                int basePct = ReadBrightnessSyncInternal();
                if (basePct < 0) basePct = 50;
                int clamped = std::clamp(basePct + adjustDelta, 0, 100);
                lastBrightnessPercent.store(clamped);
                if (enableSystemOsd.load()) {
                    EmitBrightnessOsd(clamped);
                }
                if (writeTarget < 0) {
                    writeTarget = clamped;
                }
            }
            if (writeTarget >= 0) {
                if (!TryWriteWmiBrightnessDirect(writeTarget)) {
                    TryWriteDdcBrightnessDirect(ddcMutex, writeTarget);
                }
            }
        }
        CoUninitialize();
    }

    void WmiWatcherLoop() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IWbemLocator* locator = nullptr;
        IWbemServices* svc = nullptr;
        WmiBrightnessSink* sink = nullptr;
        bool subscribed = false;

        int wmiVal = -1;
        if (ConnectRootWmi(&locator, &svc)) {
            wmiVal = ReadWmiBrightnessFromService(svc);
            if (wmiVal >= 0) {
                isWmiBrightnessAvailable.store(true);
                lastBrightnessPercent.store(wmiVal);
                if (!disposed.load() && notifyHwnd) {
                    PostMessageW(notifyHwnd, kInternalWmSyncHooks, 0, 0);
                }
                sink = new WmiBrightnessSink(weak_from_this());
                BSTR lang = SysAllocString(L"WQL");
                BSTR query = SysAllocString(L"SELECT * FROM WmiMonitorBrightnessEvent");
                if (SUCCEEDED(svc->ExecNotificationQueryAsync(lang, query, WBEM_FLAG_SEND_STATUS, nullptr, sink))) {
                    subscribed = true;
                }
                SysFreeString(query);
                SysFreeString(lang);
            }
        }

        if (wmiVal < 0) {
            int ddcVal = TryReadDdcBrightnessDirect(ddcMutex);
            if (ddcVal >= 0) {
                isDdcBrightnessAvailable.store(true);
                lastBrightnessPercent.store(ddcVal);
            }
        }

        if (stopEvent) {
            WaitForSingleObject(stopEvent, INFINITE);
        }

        if (subscribed && svc && sink) {
            svc->CancelAsyncCall(sink);
        }
        if (sink) sink->Release();
        if (svc) svc->Release();
        if (locator) locator->Release();
        CoUninitialize();
    }
};

SystemOsdService::~SystemOsdService() {
    Shutdown();
}

void SystemOsdService::Initialize(HWND notifyHwnd,
                                  UINT msgOsdEvent,
                                  bool enableSystemOsd,
                                  bool takeOverVolumeKeys,
                                  bool suppressWindowsNativeOsd,
                                  bool showKeyLockOsd,
                                  bool showPowerOsd) {
    if (_impl) return;
    _impl = std::make_shared<Impl>();
    _impl->notifyHwnd = notifyHwnd;
    _impl->msgOsdEvent = msgOsdEvent;
    Impl::s_instance = _impl;

    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps)) {
        _impl->lastAcLineStatus = sps.ACLineStatus;
    }

    UpdateSettings(enableSystemOsd, takeOverVolumeKeys, suppressWindowsNativeOsd, showKeyLockOsd, showPowerOsd);
}

void SystemOsdService::Shutdown() {
    if (!_impl) return;
    auto impl = _impl;
    impl->disposed.store(true);
    Impl::s_instance.reset();
    if (impl->notifyHwnd) {
        KillTimer(impl->notifyHwnd, Impl::kTimerLockRead);
    }

    impl->enableSystemOsd.store(false);
    impl->SyncHooks();

    if (impl->stopEvent) SetEvent(impl->stopEvent);
    impl->brightCv.notify_all();

    if (impl->brightWorker.joinable()) impl->brightWorker.join();
    if (impl->wmiWatchThread.joinable()) impl->wmiWatchThread.join();
    if (impl->stopEvent) {
        CloseHandle(impl->stopEvent);
        impl->stopEvent = nullptr;
    }

    {
        std::lock_guard lk(impl->audioMutex);
        impl->ReleaseAudioEndpointLocked();
        if (impl->devEnum) {
            if (impl->devNotify) {
                impl->devEnum->UnregisterEndpointNotificationCallback(impl->devNotify);
            }
            impl->devEnum->Release();
            impl->devEnum = nullptr;
        }
        if (impl->devNotify) {
            impl->devNotify->Release();
            impl->devNotify = nullptr;
        }
    }

    _impl.reset();
}

void SystemOsdService::UpdateSettings(bool enableSystemOsd,
                                      bool takeOverVolumeKeys,
                                      bool suppressWindowsNativeOsd,
                                      bool showKeyLockOsd,
                                      bool showPowerOsd) {
    if (!_impl) return;
    _impl->enableSystemOsd.store(enableSystemOsd);
    _impl->takeOverVolumeKeys.store(takeOverVolumeKeys);
    _impl->suppressNativeOsd.store(suppressWindowsNativeOsd);
    _impl->showKeyLockOsd.store(showKeyLockOsd);
    _impl->showPowerOsd.store(showPowerOsd);
    if (enableSystemOsd) {
        _impl->EnsureActiveBackendsStarted();
    }
    _impl->SyncHooks();
}

void SystemOsdService::GetCurrentVolume(int& outPercent, bool& outMuted) const {
    outPercent = 0;
    outMuted = false;
    if (!_impl) return;
    std::lock_guard lk(_impl->audioMutex);
    if (!_impl->endpointVol) return;
    float scalar = 0.0f;
    BOOL muted = FALSE;
    if (SUCCEEDED(_impl->endpointVol->GetMasterVolumeLevelScalar(&scalar))) {
        outPercent = std::clamp(static_cast<int>(std::llround(scalar * 100.0f)), 0, 100);
    }
    if (SUCCEEDED(_impl->endpointVol->GetMute(&muted))) {
        outMuted = (muted != FALSE);
    }
}

void SystemOsdService::SetVolumePercent(int percent) {
    if (!_impl) return;
    int clamped = std::clamp(percent, 0, 100);
    {
        std::lock_guard lk(_impl->audioMutex);
        if (!_impl->endpointVol) return;
        _impl->lastSelfVolumeTicks.store(GetTickCount64());
        if (clamped > 0) {
            BOOL wasMuted = FALSE;
            if (SUCCEEDED(_impl->endpointVol->GetMute(&wasMuted)) && wasMuted) {
                _impl->endpointVol->SetMute(FALSE, &kPillNotchAudioContextGuid);
            }
        }
        _impl->endpointVol->SetMasterVolumeLevelScalar(clamped / 100.0f, &kPillNotchAudioContextGuid);
    }
    int actualPct = 0;
    bool actualMuted = false;
    GetCurrentVolume(actualPct, actualMuted);
    _impl->EmitVolumeOsd(actualPct, actualMuted);
}

void SystemOsdService::AdjustVolumeStep(int deltaPercent) {
    int curPct = 0;
    bool curMuted = false;
    GetCurrentVolume(curPct, curMuted);
    int basePct = (curMuted && deltaPercent > 0) ? 0 : curPct;
    int snapped = static_cast<int>(std::llround(basePct / 2.0)) * 2;
    SetVolumePercent(std::clamp(snapped + deltaPercent, 0, 100));
}

void SystemOsdService::ToggleMute() {
    if (!_impl) return;
    bool nextMute = false;
    int pct = 0;
    {
        std::lock_guard lk(_impl->audioMutex);
        if (!_impl->endpointVol) return;
        _impl->lastSelfVolumeTicks.store(GetTickCount64());
        BOOL muted = FALSE;
        if (FAILED(_impl->endpointVol->GetMute(&muted))) return;
        nextMute = (muted == FALSE);
        _impl->endpointVol->SetMute(nextMute ? TRUE : FALSE, &kPillNotchAudioContextGuid);
        float scalar = 0.0f;
        if (SUCCEEDED(_impl->endpointVol->GetMasterVolumeLevelScalar(&scalar))) {
            pct = std::clamp(static_cast<int>(std::llround(scalar * 100.0f)), 0, 100);
        }
    }
    _impl->EmitVolumeOsd(pct, nextMute);
}

void SystemOsdService::SetBrightnessPercent(int percent) {
    if (!_impl) return;
    int clamped = std::clamp(percent, 0, 100);
    _impl->lastBrightnessPercent.store(clamped);
    {
        std::lock_guard lk(_impl->brightMutex);
        _impl->EnsureBrightWorkerStartedLocked();
        _impl->pendingBrightTarget = clamped;
        _impl->pendingAdjustRead = false;
    }
    _impl->brightCv.notify_one();
    _impl->EmitBrightnessOsd(clamped);
}

void SystemOsdService::AdjustBrightnessStep(int deltaPercent) {
    if (!_impl) return;
    int basePct = _impl->lastBrightnessPercent.load();
    if (basePct >= 0) {
        SetBrightnessPercent(std::clamp(basePct + deltaPercent, 0, 100));
        return;
    }
    {
        std::lock_guard lk(_impl->brightMutex);
        _impl->EnsureBrightWorkerStartedLocked();
        _impl->pendingAdjustRead = true;
        _impl->pendingAdjustDelta += deltaPercent;
    }
    _impl->brightCv.notify_one();
}

bool SystemOsdService::HandleInternalMessage(UINT msg, WPARAM wParam, LPARAM) {
    if (!_impl) return false;
    if (msg == kInternalWmVolumeKey) {
        DWORD vk = static_cast<DWORD>(wParam);
        if (vk == VK_VOLUME_UP) AdjustVolumeStep(+2);
        else if (vk == VK_VOLUME_DOWN) AdjustVolumeStep(-2);
        else if (vk == VK_VOLUME_MUTE) ToggleMute();
        return true;
    }
    if (msg == kInternalWmLockKeyRead) {
        if (!_impl->enableSystemOsd.load() || !_impl->showKeyLockOsd.load()) return true;
        _impl->pendingLockVk = static_cast<int>(wParam);
        if (_impl->notifyHwnd) {
            SetTimer(_impl->notifyHwnd, Impl::kTimerLockRead, 25, Impl::LockKeyTimerProc);
        }
        return true;
    }
    if (msg == kInternalWmBrightnessFallback) {
        {
            std::lock_guard lk(_impl->brightMutex);
            _impl->EnsureBrightWorkerStartedLocked();
            _impl->pendingBrightRead = true;
        }
        _impl->brightCv.notify_one();
        return true;
    }
    if (msg == kInternalWmAudioDeviceReset) {
        if (_impl->enableSystemOsd.load()) {
            _impl->InitializeCoreAudio();
        }
        return true;
    }
    if (msg == kInternalWmSyncHooks) {
        _impl->SyncHooks();
        return true;
    }
    return false;
}

void SystemOsdService::HandlePowerBroadcast(WPARAM wParam) {
    if (!_impl || wParam != PBT_APMPOWERSTATUSCHANGE ||
        !_impl->enableSystemOsd.load() || !_impl->showPowerOsd.load()) {
        return;
    }
    SYSTEM_POWER_STATUS sps{};
    if (!GetSystemPowerStatus(&sps)) return;
    if (sps.ACLineStatus != 0 && sps.ACLineStatus != 1) return;
    if (sps.ACLineStatus == _impl->lastAcLineStatus) return;

    _impl->lastAcLineStatus = sps.ACLineStatus;
    bool online = (sps.ACLineStatus == 1);
    bool hasBatt = ((sps.BatteryFlag & 128) == 0) && (sps.BatteryLifePercent <= 100);
    int pct = hasBatt ? std::clamp<int>(sps.BatteryLifePercent, 0, 100) : (online ? 100 : 0);

    _impl->EmitOsd({
        SystemOsdKind::Power,
        online ? "Charger Terhubung" : "Mode Baterai",
        hasBatt ? (std::to_string(pct) + "%") : (online ? "AC Power" : "Baterai"),
        hasBatt ? pct : (online ? 100 : 0),
        false,
        online,
        false
    });
}

} // namespace pn
