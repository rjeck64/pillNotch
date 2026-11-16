#include "services/HardwareMonitorService.hpp"
#include "core/JsonLite.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dxgi.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <powrprof.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <winrt/base.h>

#include <algorithm>
#include <chrono>
#include <cstring>

namespace pn {

namespace {

constexpr int kD3dkmtQueryTypeAdapter = 0;
constexpr int kD3dkmtQueryTypeNode = 5;

typedef int(WINAPI* D3DKMTQueryStatisticsFn)(void* pData);

D3DKMTQueryStatisticsFn ResolveD3dKmtQuery() {
    static D3DKMTQueryStatisticsFn fn = []() -> D3DKMTQueryStatisticsFn {
        HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
        if (!gdi) gdi = LoadLibraryW(L"gdi32.dll");
        if (!gdi) return nullptr;
        return reinterpret_cast<D3DKMTQueryStatisticsFn>(GetProcAddress(gdi, "D3DKMTQueryStatistics"));
    }();
    return fn;
}

uint64_t FileTimeToU64(const FILETIME& ft) {
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

std::string ReadCpuBrandNameReg() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &key) != ERROR_SUCCESS) {
        return "";
    }
    wchar_t buf[256]{};
    DWORD sz = sizeof(buf);
    DWORD type = 0;
    std::string res;
    if (RegQueryValueExW(key, L"ProcessorNameString", nullptr, &type, reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        std::string raw = WideToUtf8(buf);
        // Collapse repeated whitespace
        std::string collapsed;
        bool prevSpace = true;
        for (char c : raw) {
            if (c == ' ' || c == '\t') {
                if (!prevSpace) { collapsed.push_back(' '); prevSpace = true; }
            } else {
                collapsed.push_back(c);
                prevSpace = false;
            }
        }
        if (!collapsed.empty() && collapsed.back() == ' ') collapsed.pop_back();
        res = std::move(collapsed);
    }
    RegCloseKey(key);
    return res;
}

struct PROCESSOR_POWER_INFORMATION_NATIVE {
    ULONG Number;
    ULONG MaxMhz;
    ULONG CurrentMhz;
    ULONG MhzLimit;
    ULONG MaxIdleState;
    ULONG CurrentIdleState;
};

int64_t ReadD3dKmtNodeRunningTime(uint32_t luidLow, int32_t luidHigh, uint32_t nodeId) {
    auto fn = ResolveD3dKmtQuery();
    if (!fn) return -1;

    uint8_t buf[1024]{};
    constexpr size_t resultOff = sizeof(void*) == 8 ? 24 : 16;
    constexpr size_t nodeInOff = sizeof(void*) == 8 ? 800 : 792;

    std::memcpy(buf + 0, &kD3dkmtQueryTypeNode, sizeof(int));
    std::memcpy(buf + 4, &luidLow, sizeof(uint32_t));
    std::memcpy(buf + 8, &luidHigh, sizeof(int32_t));
    std::memcpy(buf + nodeInOff, &nodeId, sizeof(uint32_t));

    if (fn(buf) != 0) return -1;
    int64_t runningTime = 0;
    std::memcpy(&runningTime, buf + resultOff, sizeof(int64_t));
    return runningTime;
}

uint32_t QueryD3dKmtAdapterNodeCount(uint32_t luidLow, int32_t luidHigh) {
    auto fn = ResolveD3dKmtQuery();
    if (!fn) return 0;

    uint8_t buf[1024]{};
    constexpr size_t resultOff = sizeof(void*) == 8 ? 24 : 16;

    std::memcpy(buf + 0, &kD3dkmtQueryTypeAdapter, sizeof(int));
    std::memcpy(buf + 4, &luidLow, sizeof(uint32_t));
    std::memcpy(buf + 8, &luidHigh, sizeof(int32_t));

    if (fn(buf) != 0) return 0;
    uint32_t nodes = 0;
    std::memcpy(&nodes, buf + resultOff, sizeof(uint32_t));
    return std::min(nodes, 32u);
}

} // namespace

HardwareMonitorService::HardwareMonitorService(int intervalMs)
    : _intervalMs(std::clamp(intervalMs, 500, 10000)) {
    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    _qpcFreq = std::max<int64_t>(1, f.QuadPart);
}

HardwareMonitorService::~HardwareMonitorService() {
    Stop();
}

void HardwareMonitorService::SetIntervalMs(int intervalMs) {
    {
        std::lock_guard<std::mutex> lk(_loopMutex);
        _intervalMs = std::clamp(intervalMs, 500, 10000);
        if (_demandMode != HardwareDemandMode::Paused) {
            _wakeRequested = true;
        }
    }
    _loopCv.notify_all();
}

void HardwareMonitorService::SetDemandMode(HardwareDemandMode mode, bool triggerRefresh) {
    bool needStart = false;
    {
        std::lock_guard<std::mutex> lk(_loopMutex);
        HardwareDemandMode prev = _demandMode;
        _demandMode = mode;
        if (mode == HardwareDemandMode::Paused) {
            _loopCv.notify_all();
            return;
        }
        if (!_worker.joinable()) {
            needStart = true;
        }
        if (triggerRefresh && (prev == HardwareDemandMode::Paused || static_cast<int>(mode) > static_cast<int>(prev))) {
            _wakeRequested = true;
        }
    }
    if (needStart) Start();
    _loopCv.notify_all();
}

void HardwareMonitorService::Start() {
    std::lock_guard<std::mutex> lk(_loopMutex);
    if (_worker.joinable() || _stopRequested) return;
    _worker = std::thread(&HardwareMonitorService::WorkerLoop, this);
}

void HardwareMonitorService::Stop() {
    {
        std::lock_guard<std::mutex> lk(_loopMutex);
        _stopRequested = true;
    }
    _loopCv.notify_all();
    if (_worker.joinable()) _worker.join();
    CleanupGpuCounters();
}

HardwareSnapshot HardwareMonitorService::LatestSnapshot() const {
    std::lock_guard<std::mutex> lk(_snapshotMutex);
    return _latestSnapshot;
}

void HardwareMonitorService::WorkerLoop() {
    InitializeLightCounters();

    while (true) {
        HardwareDemandMode mode = HardwareDemandMode::Paused;
        {
            std::unique_lock<std::mutex> lk(_loopMutex);
            while (!_stopRequested && _demandMode == HardwareDemandMode::Paused) {
                lk.unlock();
                CleanupGpuCounters();
                lk.lock();
                if (_stopRequested || _demandMode != HardwareDemandMode::Paused) break;
                _loopCv.wait(lk);
            }
            if (_stopRequested) break;
            _wakeRequested = false;
            mode = _demandMode;
        }

        SampleAndPublish(mode);

        {
            std::unique_lock<std::mutex> lk(_loopMutex);
            if (_stopRequested) break;
            if (_wakeRequested || _demandMode == HardwareDemandMode::Paused) {
                _wakeRequested = false;
                continue;
            }
            _loopCv.wait_for(lk, std::chrono::milliseconds(_intervalMs), [&]() {
                return _stopRequested || _wakeRequested || _demandMode == HardwareDemandMode::Paused;
            });
            if (_stopRequested) break;
        }
    }

    CleanupGpuCounters();
}

void HardwareMonitorService::InitializeLightCounters() {
    FILETIME idle{}, kernel{}, user{};
    if (GetSystemTimes(&idle, &kernel, &user)) {
        _prevIdleTicks = static_cast<int64_t>(FileTimeToU64(idle));
        _prevKernelTicks = static_cast<int64_t>(FileTimeToU64(kernel));
        _prevUserTicks = static_cast<int64_t>(FileTimeToU64(user));
        _hasCpuBaseline = true;
    }

    uint64_t rx = 0, tx = 0;
    std::string lbl, det;
    ReadTotalNetworkBytes(rx, tx, lbl, det);
    _prevRxBytes = rx;
    _prevTxBytes = tx;
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    _prevNetQpc = now.QuadPart;
    _hasNetBaseline = true;
}

void HardwareMonitorService::EnsureNativeGpuInitialized() {
    if (_gpuInitAttempted) return;
    _gpuInitAttempted = true;
    _cpuName = ReadCpuBrandNameReg();

    winrt::com_ptr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.put()))) || !factory) return;

    uint64_t bestVram = 0;
    std::string bestName;

    for (UINT i = 0; ; ++i) {
        winrt::com_ptr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(i, adapter.put()) != S_OK || !adapter) break;
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc))) {
            if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) continue;
            std::string name = WideToUtf8(desc.Description);
            if (name.empty()) continue;

            uint64_t vram = static_cast<uint64_t>(desc.DedicatedVideoMemory);
            if (bestName.empty() || vram > bestVram) {
                bestName = name;
                bestVram = vram;
            }

            uint32_t nodes = QueryD3dKmtAdapterNodeCount(desc.AdapterLuid.LowPart, desc.AdapterLuid.HighPart);
            if (nodes > 0) {
                GpuAdapterState st;
                st.name = name;
                st.luidLow = desc.AdapterLuid.LowPart;
                st.luidHigh = desc.AdapterLuid.HighPart;
                st.nodeCount = nodes;
                st.prevRunningTime.resize(nodes, -1);
                for (uint32_t n = 0; n < nodes; ++n) {
                    st.prevRunningTime[n] = ReadD3dKmtNodeRunningTime(st.luidLow, st.luidHigh, n);
                }
                _gpuAdapters.push_back(std::move(st));
            }
        }
    }

    _gpuName = std::move(bestName);
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    _prevGpuQpc = now.QuadPart;
}

void HardwareMonitorService::CleanupGpuCounters() {
    _gpuAdapters.clear();
    _gpuInitAttempted = false;
}

void HardwareMonitorService::SampleAndPublish(HardwareDemandMode mode) {
    ++_tickCount;
    if (mode == HardwareDemandMode::FullMetrics) {
        EnsureNativeGpuInitialized();
    }

    HardwareSnapshot snap;
    SYSTEM_INFO sysInfo{};
    GetSystemInfo(&sysInfo);
    snap.logicalCores = static_cast<int>(sysInfo.dwNumberOfProcessors);
    snap.cpuPercent = std::clamp(ReadCpuPercent(), 0.0, 100.0);
    ReadMemory(snap.ramPercent, snap.ramUsedGb, snap.ramTotalGb);
    snap.ramPercent = std::clamp(snap.ramPercent, 0.0, 100.0);

    HardwareSnapshot prev = LatestSnapshot();
    if (mode == HardwareDemandMode::FullMetrics) {
        ReadNetworkDetails(snap.downloadBytesPerSec, snap.uploadBytesPerSec, snap.networkAdapterLabel, snap.networkAdapterDetail);
        snap.hasCpuClock = ReadCpuClockGhz(snap.cpuClockGhz);
        ReadGpuMetrics(snap.hasGpuPercent, snap.gpuPercent);
        snap.cpuName = _cpuName;
        snap.gpuName = _gpuName;

        if (_lastProcTick == 0 || (_tickCount - _lastProcTick) >= 2) {
            _lastProcTick = _tickCount;
            UpdateTopProcesses();
        }
    } else {
        snap.downloadBytesPerSec = prev.downloadBytesPerSec;
        snap.uploadBytesPerSec = prev.uploadBytesPerSec;
        snap.networkAdapterLabel = prev.networkAdapterLabel;
        snap.networkAdapterDetail = prev.networkAdapterDetail;
        snap.hasCpuClock = prev.hasCpuClock;
        snap.cpuClockGhz = prev.cpuClockGhz;
        snap.cpuName = _cpuName;
        snap.gpuName = _gpuName;
    }

    snap.sessionDownloadBytes = _sessionRxBytes;
    snap.sessionUploadBytes = _sessionTxBytes;
    snap.peakDownloadBytesPerSec = _peakDownBps;
    snap.peakUploadBytesPerSec = _peakUpBps;
    snap.processCount = _cachedProcCount;
    snap.topCpuProcesses = _cachedTopCpu;
    snap.topRamProcesses = _cachedTopRam;

    {
        std::lock_guard<std::mutex> lk(_snapshotMutex);
        _latestSnapshot = snap;
    }
    if (onSnapshotUpdated) {
        onSnapshotUpdated(snap);
    }
}

double HardwareMonitorService::ReadCpuPercent() {
    FILETIME idle{}, kernel{}, user{};
    if (!GetSystemTimes(&idle, &kernel, &user)) return 0.0;
    int64_t i = static_cast<int64_t>(FileTimeToU64(idle));
    int64_t k = static_cast<int64_t>(FileTimeToU64(kernel));
    int64_t u = static_cast<int64_t>(FileTimeToU64(user));

    if (!_hasCpuBaseline) {
        _prevIdleTicks = i;
        _prevKernelTicks = k;
        _prevUserTicks = u;
        _hasCpuBaseline = true;
        return 0.0;
    }

    int64_t di = i - _prevIdleTicks;
    int64_t dk = k - _prevKernelTicks;
    int64_t du = u - _prevUserTicks;
    _prevIdleTicks = i;
    _prevKernelTicks = k;
    _prevUserTicks = u;

    int64_t total = dk + du;
    if (total <= 0) return 0.0;
    return std::clamp(((total - di) / static_cast<double>(total)) * 100.0, 0.0, 100.0);
}

bool HardwareMonitorService::ReadCpuClockGhz(double& outGhz) {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    uint32_t count = std::max<DWORD>(1, si.dwNumberOfProcessors);
    std::vector<PROCESSOR_POWER_INFORMATION_NATIVE> buf(count);
    ULONG bytes = static_cast<ULONG>(count * sizeof(PROCESSOR_POWER_INFORMATION_NATIVE));
    if (CallNtPowerInformation(ProcessorInformation, nullptr, 0, buf.data(), bytes) == 0) {
        double sum = 0.0;
        int valid = 0;
        for (const auto& p : buf) {
            if (p.CurrentMhz > 0) {
                sum += p.CurrentMhz;
                ++valid;
            }
        }
        if (valid > 0) {
            outGhz = (sum / valid) / 1000.0;
            return true;
        }
    }
    outGhz = 0.0;
    return false;
}

void HardwareMonitorService::ReadMemory(double& outPct, double& outUsedGb, double& outTotalGb) {
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (!GlobalMemoryStatusEx(&mem) || mem.ullTotalPhys == 0) {
        outPct = outUsedGb = outTotalGb = 0.0;
        return;
    }
    constexpr double kGib = 1024.0 * 1024.0 * 1024.0;
    outTotalGb = mem.ullTotalPhys / kGib;
    double availGb = mem.ullAvailPhys / kGib;
    outUsedGb = std::max(0.0, outTotalGb - availGb);
    outPct = (outUsedGb / outTotalGb) * 100.0;
}

void HardwareMonitorService::ReadTotalNetworkBytes(uint64_t& outRx, uint64_t& outTx, std::string& outLabel, std::string& outDetail) {
    outRx = 0;
    outTx = 0;
    outLabel = "Offline";
    outDetail = "Tidak ada koneksi aktif";
    uint64_t bestScore = 0;
    bool foundAny = false;

    PMIB_IF_TABLE2 table = nullptr;
    if (GetIfTable2(&table) != NO_ERROR || !table) return;

    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const auto& row = table->Table[i];
        if (row.OperStatus != IfOperStatusUp) continue;
        if (row.InterfaceAndOperStatusFlags.FilterInterface) continue;
        if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK || row.Type == IF_TYPE_TUNNEL) continue;
        if (!row.InterfaceAndOperStatusFlags.HardwareInterface) continue;

        uint64_t rx = row.InOctets;
        uint64_t tx = row.OutOctets;
        outRx += rx;
        outTx += tx;

        uint64_t score = rx + tx;
        if (!foundAny || score > bestScore) {
            foundAny = true;
            bestScore = score;
            if (row.Type == IF_TYPE_IEEE80211) outLabel = "Wi-Fi";
            else if (row.Type == IF_TYPE_ETHERNET_CSMACD) outLabel = "LAN";
            else outLabel = "Net";
            outDetail = WideToUtf8(row.Description);
            if (outDetail.empty()) outDetail = WideToUtf8(row.Alias);
        }
    }

    FreeMibTable(table);
}

void HardwareMonitorService::ReadNetworkDetails(double& outDownBps, double& outUpBps, std::string& outLabel, std::string& outDetail) {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    double elapsed = (now.QuadPart - _prevNetQpc) / static_cast<double>(_qpcFreq);

    uint64_t rx = 0, tx = 0;
    ReadTotalNetworkBytes(rx, tx, outLabel, outDetail);

    if (!_hasNetBaseline || elapsed <= 0.1) {
        _prevRxBytes = rx;
        _prevTxBytes = tx;
        _prevNetQpc = now.QuadPart;
        _hasNetBaseline = true;
        outDownBps = 0.0;
        outUpBps = 0.0;
        return;
    }

    uint64_t deltaRx = rx >= _prevRxBytes ? (rx - _prevRxBytes) : 0;
    uint64_t deltaTx = tx >= _prevTxBytes ? (tx - _prevTxBytes) : 0;

    outDownBps = deltaRx / elapsed;
    outUpBps = deltaTx / elapsed;

    _sessionRxBytes += deltaRx;
    _sessionTxBytes += deltaTx;
    if (outDownBps > _peakDownBps) _peakDownBps = outDownBps;
    if (outUpBps > _peakUpBps) _peakUpBps = outUpBps;

    _prevRxBytes = rx;
    _prevTxBytes = tx;
    _prevNetQpc = now.QuadPart;
}

void HardwareMonitorService::UpdateTopProcesses() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    double elapsedTicks = _prevProcQpc > 0
        ? ((now.QuadPart - _prevProcQpc) / static_cast<double>(_qpcFreq)) * 10000000.0 * std::max<DWORD>(1, si.dwNumberOfProcessors)
        : 0.0;

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;

    struct Acc { double cpuPct = 0.0; double memMb = 0.0; };
    std::unordered_map<std::string, Acc> byName;
    std::unordered_map<uint32_t, int64_t> nextTicks;
    int procCount = 0;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            ++procCount;
            uint32_t pid = pe.th32ProcessID;
            if (pid <= 4) continue;
            std::string exe = WideToUtf8(pe.szExeFile);
            if (exe.empty()) continue;
            if (exe.size() > 4 && _stricmp(exe.c_str() + exe.size() - 4, ".exe") == 0) {
                exe.resize(exe.size() - 4);
            }
            if (exe.empty() || _stricmp(exe.c_str(), "Idle") == 0 || _stricmp(exe.c_str(), "Memory Compression") == 0) {
                continue;
            }

            double memMb = 0.0;
            double cpuPct = 0.0;
            HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (hProc) {
                PROCESS_MEMORY_COUNTERS pmc{};
                pmc.cb = sizeof(pmc);
                if (GetProcessMemoryInfo(hProc, &pmc, sizeof(pmc))) {
                    memMb = pmc.WorkingSetSize / (1024.0 * 1024.0);
                }
                FILETIME cr{}, ex{}, kn{}, us{};
                if (GetProcessTimes(hProc, &cr, &ex, &kn, &us)) {
                    int64_t tot = static_cast<int64_t>(FileTimeToU64(kn) + FileTimeToU64(us));
                    nextTicks[pid] = tot;
                    if (elapsedTicks > 0.0) {
                        auto it = _prevProcTicks.find(pid);
                        if (it != _prevProcTicks.end() && tot > it->second) {
                            cpuPct = ((tot - it->second) / elapsedTicks) * 100.0;
                        }
                    }
                }
                CloseHandle(hProc);
            }

            auto& slot = byName[exe];
            slot.cpuPct += cpuPct;
            slot.memMb += memMb;
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);

    _prevProcTicks = std::move(nextTicks);
    _prevProcQpc = now.QuadPart;
    _cachedProcCount = procCount;

    std::vector<ProcessUsageItem> list;
    list.reserve(byName.size());
    for (const auto& [name, acc] : byName) {
        list.push_back({name, acc.cpuPct, acc.memMb});
    }

    auto byRam = list;
    std::sort(byRam.begin(), byRam.end(), [](const auto& a, const auto& b) { return a.memoryMb > b.memoryMb; });
    if (byRam.size() > 3) byRam.resize(3);
    _cachedTopRam = std::move(byRam);

    if (elapsedTicks > 0.0) {
        std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.cpuPercent > b.cpuPercent; });
        if (list.size() > 3) list.resize(3);
        for (auto& p : list) p.cpuPercent = std::clamp(p.cpuPercent, 0.0, 100.0);
        _cachedTopCpu = std::move(list);
    }
}

void HardwareMonitorService::ReadGpuMetrics(bool& outHasPct, double& outPct) {
    outHasPct = false;
    outPct = 0.0;
    if (_gpuAdapters.empty()) return;

    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    double elapsedSec = (now.QuadPart - _prevGpuQpc) / static_cast<double>(_qpcFreq);
    _prevGpuQpc = now.QuadPart;
    if (elapsedSec <= 0.01) {
        outHasPct = true;
        outPct = 0.0;
        return;
    }

    double elapsed100ns = elapsedSec * 10000000.0;
    double maxPct = 0.0;
    bool anyValid = false;

    for (auto& adapter : _gpuAdapters) {
        for (uint32_t n = 0; n < adapter.nodeCount; ++n) {
            int64_t cur = ReadD3dKmtNodeRunningTime(adapter.luidLow, adapter.luidHigh, n);
            int64_t prev = adapter.prevRunningTime[n];
            adapter.prevRunningTime[n] = cur;
            if (cur >= 0 && prev >= 0) {
                anyValid = true;
                int64_t delta = cur - prev;
                if (delta > 0) {
                    double pct = (delta / elapsed100ns) * 100.0;
                    if (pct > maxPct) maxPct = pct;
                }
            }
        }
    }

    if (anyValid) {
        outHasPct = true;
        outPct = std::clamp(maxPct, 0.0, 100.0);
    }
}

} // namespace pn
