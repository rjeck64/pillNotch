#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace pn {

enum class HardwareDemandMode {
    Paused = 0,
    BasicMetrics = 1,
    FullMetrics = 2
};

struct ProcessUsageItem {
    std::string name;
    double cpuPercent = 0.0;
    double memoryMb = 0.0;
};

struct HardwareSnapshot {
    double cpuPercent = 0.0;
    std::string cpuName;
    bool hasCpuClock = false;
    double cpuClockGhz = 0.0;
    double ramPercent = 0.0;
    double ramUsedGb = 0.0;
    double ramTotalGb = 0.0;
    double downloadBytesPerSec = 0.0;
    double uploadBytesPerSec = 0.0;
    uint64_t sessionDownloadBytes = 0;
    uint64_t sessionUploadBytes = 0;
    double peakDownloadBytesPerSec = 0.0;
    double peakUploadBytesPerSec = 0.0;
    std::string networkAdapterLabel = "Offline";
    std::string networkAdapterDetail;
    bool hasGpuPercent = false;
    double gpuPercent = 0.0;
    std::string gpuName;
    int logicalCores = 0;
    int processCount = 0;
    std::vector<ProcessUsageItem> topCpuProcesses;
    std::vector<ProcessUsageItem> topRamProcesses;
};

class HardwareMonitorService {
public:
    std::function<void(const HardwareSnapshot&)> onSnapshotUpdated;

    explicit HardwareMonitorService(int intervalMs = 1500);
    ~HardwareMonitorService();

    HardwareMonitorService(const HardwareMonitorService&) = delete;
    HardwareMonitorService& operator=(const HardwareMonitorService&) = delete;

    void SetIntervalMs(int intervalMs);
    void SetDemandMode(HardwareDemandMode mode, bool triggerRefresh = true);
    void Start();
    void Stop();

    HardwareSnapshot LatestSnapshot() const;

private:
    struct GpuAdapterState {
        std::string name;
        uint32_t luidLow = 0;
        int32_t luidHigh = 0;
        uint32_t nodeCount = 0;
        std::vector<int64_t> prevRunningTime;
    };

    void WorkerLoop();
    void InitializeLightCounters();
    void EnsureNativeGpuInitialized();
    void CleanupGpuCounters();
    void SampleAndPublish(HardwareDemandMode mode);

    double ReadCpuPercent();
    static bool ReadCpuClockGhz(double& outGhz);
    static void ReadMemory(double& outPct, double& outUsedGb, double& outTotalGb);
    void ReadNetworkDetails(double& outDownBps, double& outUpBps, std::string& outLabel, std::string& outDetail);
    static void ReadTotalNetworkBytes(uint64_t& outRx, uint64_t& outTx, std::string& outLabel, std::string& outDetail);
    void UpdateTopProcesses();
    void ReadGpuMetrics(bool& outHasPct, double& outPct);

    mutable std::mutex _loopMutex;
    std::condition_variable _loopCv;
    std::thread _worker;
    bool _stopRequested = false;
    bool _wakeRequested = false;
    HardwareDemandMode _demandMode = HardwareDemandMode::Paused;
    int _intervalMs = 1500;

    mutable std::mutex _snapshotMutex;
    HardwareSnapshot _latestSnapshot;

    bool _hasCpuBaseline = false;
    int64_t _prevIdleTicks = 0;
    int64_t _prevKernelTicks = 0;
    int64_t _prevUserTicks = 0;

    bool _hasNetBaseline = false;
    uint64_t _prevRxBytes = 0;
    uint64_t _prevTxBytes = 0;
    uint64_t _sessionRxBytes = 0;
    uint64_t _sessionTxBytes = 0;
    double _peakDownBps = 0.0;
    double _peakUpBps = 0.0;
    int64_t _prevNetQpc = 0;

    int _tickCount = 0;
    int _lastProcTick = 0;
    std::unordered_map<uint32_t, int64_t> _prevProcTicks;
    int64_t _prevProcQpc = 0;
    int _cachedProcCount = 0;
    std::vector<ProcessUsageItem> _cachedTopCpu;
    std::vector<ProcessUsageItem> _cachedTopRam;

    bool _gpuInitAttempted = false;
    std::string _cpuName;
    std::string _gpuName;
    std::vector<GpuAdapterState> _gpuAdapters;
    int64_t _prevGpuQpc = 0;
    int64_t _qpcFreq = 1;
};

} // namespace pn
