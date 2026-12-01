#pragma once

#include <cstdint>
#include <memory>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace pn {

enum class SystemOsdKind {
    Volume = 0,
    Brightness = 1,
    KeyLock = 2,
    Power = 3,
    DeviceBattery = 4
};

struct SystemOsdEvent {
    SystemOsdKind kind = SystemOsdKind::Volume;
    std::string label;
    std::string valueText;
    int percent = 0;
    bool isMuted = false;
    bool isActive = true;
    bool isInteractiveSlider = false;
    int deviceCategory = 0;
    bool isCharging = false;
};

class SystemOsdService {
public:
    static constexpr UINT kInternalWmVolumeKey = WM_APP + 190;
    static constexpr UINT kInternalWmLockKeyRead = WM_APP + 191;
    static constexpr UINT kInternalWmBrightnessFallback = WM_APP + 192;
    static constexpr UINT kInternalWmAudioDeviceReset = WM_APP + 193;
    static constexpr UINT kInternalWmSyncHooks = WM_APP + 194;

    SystemOsdService() = default;
    ~SystemOsdService();

    SystemOsdService(const SystemOsdService&) = delete;
    SystemOsdService& operator=(const SystemOsdService&) = delete;

    void Initialize(HWND notifyHwnd,
                    UINT msgOsdEvent,
                    bool enableSystemOsd = true,
                    bool takeOverVolumeKeys = true,
                    bool suppressWindowsNativeOsd = true,
                    bool showKeyLockOsd = true,
                    bool showPowerOsd = true);
    void Shutdown();

    void UpdateSettings(bool enableSystemOsd,
                        bool takeOverVolumeKeys,
                        bool suppressWindowsNativeOsd,
                        bool showKeyLockOsd,
                        bool showPowerOsd);

    bool HandleInternalMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    void HandlePowerBroadcast(WPARAM wParam);

    void GetCurrentVolume(int& outPercent, bool& outMuted) const;
    void SetVolumePercent(int percent);
    void AdjustVolumeStep(int deltaPercent);
    void ToggleMute();

    void SetBrightnessPercent(int percent);
    void AdjustBrightnessStep(int deltaPercent);

private:
    struct Impl;
    std::shared_ptr<Impl> _impl;
};

} // namespace pn
