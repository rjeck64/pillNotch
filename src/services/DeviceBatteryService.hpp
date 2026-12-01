#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace pn {

enum class DeviceCategory {
    Laptop = 0,
    Mouse = 1,
    Headset = 2,
    Earbuds = 3,
    Keyboard = 4,
    Gamepad = 5,
    Other = 6,
    Speaker = 7
};

enum class DeviceTransport {
    Internal = 0,
    Bluetooth = 1,
    Dongle24G = 2,
    Usb = 3,
    XInput = 4
};

struct DeviceBatteryInfo {
    std::string id;
    std::string name;
    DeviceCategory category = DeviceCategory::Other;
    DeviceTransport transport = DeviceTransport::Bluetooth;
    int batteryPercent = -1; // 0..100 when available, -1 if connected without telemetry
    bool isCharging = false;
    bool isConnected = true;
    std::string statusDetail;
};

struct DeviceConnectEvent {
    std::string deviceId;
    std::string deviceName;
    DeviceCategory category = DeviceCategory::Other;
    DeviceTransport transport = DeviceTransport::Bluetooth;
    int batteryPercent = -1;
    bool isCharging = false;
    bool isLowBatteryAlert = false;
};

class DeviceBatteryService {
public:
    DeviceBatteryService() = default;
    ~DeviceBatteryService();

    DeviceBatteryService(const DeviceBatteryService&) = delete;
    DeviceBatteryService& operator=(const DeviceBatteryService&) = delete;

    void Initialize(HWND notifyHwnd, UINT msgDevicesUpdated, UINT msgDeviceOsd);
    void Shutdown();

    void SetExpandedDevicesTab(bool active);
    void SetBackgroundScanEnabled(bool enabled);
    void SetOsdPreferences(bool showConnectOsd, bool showLowBatteryAlert);
    void TriggerImmediateScan(bool fromDeviceChange = false);

    std::vector<DeviceBatteryInfo> LatestDevices() const;
    DeviceBatteryInfo LaptopBattery() const;
    static DeviceBatteryInfo ReadLaptopBatterySync();

private:
    void WorkerLoop();
    void PerformScan(bool allowEvents);
    void PostConnectEvent(const DeviceConnectEvent& evt);

    HWND _notifyHwnd = nullptr;
    UINT _msgDevicesUpdated = 0;
    UINT _msgDeviceOsd = 0;

    mutable std::mutex _loopMutex;
    std::condition_variable _loopCv;
    std::thread _worker;
    bool _stopRequested = false;
    bool _wakeRequested = false;
    bool _expandedTab = false;
    bool _backgroundScanEnabled = true;
    bool _pendingDeviceChange = false;
    ULONGLONG _deviceChangeTick = 0;

    std::atomic<bool> _showConnectOsd{true};
    std::atomic<bool> _showLowBatteryAlert{true};

    mutable std::mutex _dataMutex;
    std::vector<DeviceBatteryInfo> _devices;
    DeviceBatteryInfo _laptop;

    bool _baselineInitialized = false;
    std::unordered_map<std::string, DeviceBatteryInfo> _prevById;
    std::unordered_set<std::string> _lowBatteryAlerted;
};

} // namespace pn
