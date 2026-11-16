using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.Net.NetworkInformation;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Security.Principal;
using System.Threading;
using System.Threading.Tasks;
using Microsoft.Win32;

namespace PillNotch.Services
{
    public enum HardwareDemandMode
    {
        Paused = 0,
        BasicMetrics = 1,
        FullMetrics = 2
    }

    public sealed record ProcessUsageItem(string Name, double CpuPercent, double MemoryMb);

    public sealed class HardwareSnapshot
    {
        public double CpuPercent { get; init; }
        public string CpuName { get; init; } = string.Empty;
        public double? CpuClockGhz { get; init; }
        public double RamPercent { get; init; }
        public double RamUsedGb { get; init; }
        public double RamTotalGb { get; init; }
        public double DownloadBytesPerSec { get; init; }
        public double UploadBytesPerSec { get; init; }
        public long SessionDownloadBytes { get; init; }
        public long SessionUploadBytes { get; init; }
        public double PeakDownloadBytesPerSec { get; init; }
        public double PeakUploadBytesPerSec { get; init; }
        public string NetworkAdapterLabel { get; init; } = "Offline";
        public string NetworkAdapterDetail { get; init; } = string.Empty;
        public float? CpuTempCelsius { get; init; }
        public float? GpuTempCelsius { get; init; }
        public double? GpuPercent { get; init; }
        public float? GpuClockMhz { get; init; }
        public string GpuName { get; init; } = string.Empty;
        public int ProcessCount { get; init; }
        public IReadOnlyList<ProcessUsageItem> TopCpuProcesses { get; init; } = Array.Empty<ProcessUsageItem>();
        public IReadOnlyList<ProcessUsageItem> TopRamProcesses { get; init; } = Array.Empty<ProcessUsageItem>();
        public bool IsAdmin { get; init; }
    }

    public sealed class HardwareMonitorService : IDisposable
    {
        private interface ISensorReader : IDisposable
        {
            (
                float? CpuTemp,
                float? GpuTemp,
                float? CpuLoadFallback,
                float? CpuClockMhz,
                string CpuName,
                double? GpuPercent,
                float? GpuClockMhz,
                string GpuName) ReadMetrics();
        }

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Auto)]
        private struct MEMORYSTATUSEX
        {
            public uint dwLength;
            public uint dwMemoryLoad;
            public ulong ullTotalPhys;
            public ulong ullAvailPhys;
            public ulong ullTotalPageFile;
            public ulong ullAvailPageFile;
            public ulong ullTotalVirtual;
            public ulong ullAvailVirtual;
            public ulong ullAvailExtendedVirtual;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct PROCESSOR_POWER_INFORMATION
        {
            public uint Number;
            public uint MaxMhz;
            public uint CurrentMhz;
            public uint MhzLimit;
            public uint MaxIdleState;
            public uint CurrentIdleState;
        }

        [DllImport("kernel32.dll", CharSet = CharSet.Auto, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GlobalMemoryStatusEx(ref MEMORYSTATUSEX lpBuffer);

        [DllImport("powrprof.dll", SetLastError = true)]
        private static extern uint CallNtPowerInformation(
            int informationLevel,
            IntPtr inputBuffer,
            uint inputBufferLength,
            [Out] PROCESSOR_POWER_INFORMATION[] outputBuffer,
            uint outputBufferLength);

        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern IntPtr OpenProcess(uint dwDesiredAccess, bool bInheritHandle, int dwProcessId);

        [DllImport("kernel32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetProcessTimes(
            IntPtr hProcess,
            out long lpCreationTime,
            out long lpExitTime,
            out long lpKernelTime,
            out long lpUserTime);

        [DllImport("kernel32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool CloseHandle(IntPtr hObject);

        [DllImport("kernel32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetSystemTimes(out long lpIdleTime, out long lpKernelTime, out long lpUserTime);

        private const uint TH32CS_SNAPPROCESS = 0x00000002;
        private static readonly IntPtr INVALID_HANDLE_VALUE = new(-1);

        [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
        private struct PROCESSENTRY32W
        {
            public uint dwSize;
            public uint cntUsage;
            public uint th32ProcessID;
            public UIntPtr th32DefaultHeapID;
            public uint th32ModuleID;
            public uint cntThreads;
            public uint th32ParentProcessID;
            public int pcPriClassBase;
            public uint dwFlags;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)]
            public string szExeFile;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct PROCESS_MEMORY_COUNTERS
        {
            public uint cb;
            public uint PageFaultCount;
            public UIntPtr PeakWorkingSetSize;
            public UIntPtr WorkingSetSize;
            public UIntPtr QuotaPeakPagedPoolUsage;
            public UIntPtr QuotaPagedPoolUsage;
            public UIntPtr QuotaPeakNonPagedPoolUsage;
            public UIntPtr QuotaNonPagedPoolUsage;
            public UIntPtr PagefileUsage;
            public UIntPtr PeakPagefileUsage;
        }

        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern IntPtr CreateToolhelp32Snapshot(uint dwFlags, uint th32ProcessID);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool Process32FirstW(IntPtr hSnapshot, ref PROCESSENTRY32W lppe);

        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool Process32NextW(IntPtr hSnapshot, ref PROCESSENTRY32W lppe);

        [DllImport("kernel32.dll", SetLastError = true)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool K32GetProcessMemoryInfo(IntPtr process, out PROCESS_MEMORY_COUNTERS ppsmemCounters, uint cb);

        private readonly CancellationTokenSource _cts = new();
        private readonly object _loopLock = new();
        private CancellationTokenSource? _sleepCts;
        private bool _wakeRequested;
        private readonly bool _isAdmin;

        private ISensorReader? _sensorReader;
        private bool _sensorInitAttempted;
        private bool _hasCpuTimesBaseline;
        private long _prevSystemIdleTicks;
        private long _prevSystemKernelTicks;
        private long _prevSystemUserTicks;
        private volatile HardwareDemandMode _demandMode = HardwareDemandMode.Paused;
        private volatile int _lastFullTick;
        private long _prevRxBytes;
        private long _prevTxBytes;
        private bool _hasInitialNetSample;
        private long _sessionRxBytes;
        private long _sessionTxBytes;
        private double _peakDownBps;
        private double _peakUpBps;
        private DateTime _prevNetTimeUtc;

        private readonly Dictionary<int, long> _prevProcCpuTicks = new();
        private DateTime _prevProcSampleUtc = DateTime.MinValue;
        private int _tickCount;
        private int _cachedProcCount;
        private IReadOnlyList<ProcessUsageItem> _cachedTopCpu = Array.Empty<ProcessUsageItem>();
        private IReadOnlyList<ProcessUsageItem> _cachedTopRam = Array.Empty<ProcessUsageItem>();

        private Task? _pollingTask;
        private volatile int _intervalMs = 1500;

        public event Action<HardwareSnapshot>? SnapshotUpdated;

        public HardwareSnapshot LatestSnapshot { get; private set; } = new();

        public HardwareMonitorService(int intervalMs = 1500)
        {
            _isAdmin = CheckIsAdministrator();
            _intervalMs = Math.Clamp(intervalMs, 500, 10000);
        }

        public void SetIntervalMs(int intervalMs)
        {
            _intervalMs = Math.Clamp(intervalMs, 500, 10000);
            CancellationTokenSource? toCancel = null;
            lock (_loopLock)
            {
                if (_demandMode != HardwareDemandMode.Paused)
                {
                    _wakeRequested = true;
                    toCancel = _sleepCts;
                }
            }
            CancelSleepSafe(toCancel);
        }

        public void SetDemandMode(HardwareDemandMode mode, bool triggerRefresh = true)
        {
            CancellationTokenSource? toCancel = null;
            lock (_loopLock)
            {
                var previous = _demandMode;
                _demandMode = mode;

                if (mode == HardwareDemandMode.Paused)
                {
                    return;
                }

                if (_pollingTask == null || _pollingTask.IsCompleted)
                {
                    StartLocked();
                }

                if (triggerRefresh && (previous == HardwareDemandMode.Paused || mode > previous))
                {
                    _wakeRequested = true;
                    toCancel = _sleepCts;
                }
            }

            CancelSleepSafe(toCancel);
        }

        public void Start()
        {
            lock (_loopLock)
            {
                StartLocked();
            }
        }

        private void StartLocked()
        {
            if (_pollingTask != null && !_pollingTask.IsCompleted) return;
            if (_cts.IsCancellationRequested) return;

            _pollingTask = Task.Run(() => PollingLoopAsync(_cts.Token), _cts.Token);
        }

        private static void CancelSleepSafe(CancellationTokenSource? cts)
        {
            if (cts == null) return;
            try
            {
                cts.Cancel();
            }
            catch (ObjectDisposedException)
            {
                // Sleep CTS was already completed and disposed cleanly on the loop thread.
            }
        }

        private async Task PollingLoopAsync(CancellationToken ct)
        {
            InitializeLightCounters();

            try
            {
                while (!ct.IsCancellationRequested)
                {
                    HardwareDemandMode mode;
                    CancellationTokenSource? linkedPauseCts = null;

                    lock (_loopLock)
                    {
                        _wakeRequested = false;
                        mode = _demandMode;
                        if (mode == HardwareDemandMode.Paused)
                        {
                            linkedPauseCts = CancellationTokenSource.CreateLinkedTokenSource(ct);
                            _sleepCts = linkedPauseCts;
                        }
                    }

                    if (mode == HardwareDemandMode.Paused)
                    {
                        CleanupCounters();
                        try
                        {
                            await Task.Delay(Timeout.Infinite, linkedPauseCts!.Token).ConfigureAwait(false);
                        }
                        catch (OperationCanceledException) when (!ct.IsCancellationRequested)
                        {
                            // Woken cleanly by SetDemandMode transition out of Paused.
                        }
                        finally
                        {
                            lock (_loopLock)
                            {
                                if (_sleepCts == linkedPauseCts) _sleepCts = null;
                            }
                            linkedPauseCts!.Dispose();
                        }
                        continue;
                    }

                    try
                    {
                        SampleAndPublish(mode);
                    }
                    catch (Exception ex)
                    {
                        Debug.WriteLine($"[HardwareMonitorService] Sample tick failed: {ex.Message}");
                    }

                    CancellationTokenSource? linkedDelayCts;
                    int delayMs;
                    lock (_loopLock)
                    {
                        if (_wakeRequested || _demandMode == HardwareDemandMode.Paused)
                        {
                            _wakeRequested = false;
                            continue;
                        }

                        delayMs = _intervalMs;
                        linkedDelayCts = CancellationTokenSource.CreateLinkedTokenSource(ct);
                        _sleepCts = linkedDelayCts;
                    }

                    try
                    {
                        await Task.Delay(delayMs, linkedDelayCts.Token).ConfigureAwait(false);
                    }
                    catch (OperationCanceledException) when (!ct.IsCancellationRequested)
                    {
                        // Woken early by demand upgrade or interval update.
                    }
                    finally
                    {
                        lock (_loopLock)
                        {
                            if (_sleepCts == linkedDelayCts) _sleepCts = null;
                        }
                        linkedDelayCts.Dispose();
                    }
                }
            }
            catch (OperationCanceledException)
            {
                // Expected on shutdown.
            }
            finally
            {
                CleanupCounters();
            }
        }

        private void InitializeLightCounters()
        {
            if (GetSystemTimes(out long idle, out long kernel, out long user))
            {
                _prevSystemIdleTicks = idle;
                _prevSystemKernelTicks = kernel;
                _prevSystemUserTicks = user;
                _hasCpuTimesBaseline = true;
            }

            var initNet = ReadTotalNetworkBytes();
            _prevRxBytes = initNet.rxBytes;
            _prevTxBytes = initNet.txBytes;
            _prevNetTimeUtc = DateTime.UtcNow;
            _hasInitialNetSample = true;
        }

        [MethodImpl(MethodImplOptions.NoInlining)]
        private void EnsureNativeGpuMonitorInitialized()
        {
            if (_sensorReader != null || _sensorInitAttempted) return;
            _sensorInitAttempted = true;
            _sensorReader = CreateNativeGpuSensorReader();
        }

        [MethodImpl(MethodImplOptions.NoInlining)]
        private static ISensorReader? CreateNativeGpuSensorReader()
        {
            try
            {
                return new NativeGpuSensorReader();
            }
            catch
            {
                return null;
            }
        }

        private void SampleAndPublish(HardwareDemandMode mode)
        {
            _tickCount++;

            if (mode == HardwareDemandMode.FullMetrics)
            {
                EnsureNativeGpuMonitorInitialized();
            }

            double cpuPercent = ReadCpuPercent();
            var (ramPercent, ramUsedGb, ramTotalGb) = ReadMemory();

            (double downBps, double upBps, string label, string detail) net =
                mode == HardwareDemandMode.FullMetrics
                    ? ReadNetworkDetails()
                    : (LatestSnapshot.DownloadBytesPerSec, LatestSnapshot.UploadBytesPerSec, LatestSnapshot.NetworkAdapterLabel, LatestSnapshot.NetworkAdapterDetail);

            var hw = (mode == HardwareDemandMode.FullMetrics || _sensorReader != null)
                ? ReadHardwareMetrics()
                : (CpuTemp: (float?)null, GpuTemp: (float?)null, CpuLoadFallback: (float?)null, CpuClockMhz: (float?)null, CpuName: string.Empty, GpuPercent: (double?)null, GpuClockMhz: (float?)null, GpuName: string.Empty);

            if (cpuPercent <= 0 && hw.CpuLoadFallback.HasValue)
            {
                cpuPercent = hw.CpuLoadFallback.Value;
            }

            double? cpuClockGhz = hw.CpuClockMhz.HasValue && hw.CpuClockMhz.Value > 0
                ? hw.CpuClockMhz.Value / 1000.0
                : (mode == HardwareDemandMode.FullMetrics ? ReadCpuClockGhz() : LatestSnapshot.CpuClockGhz);

            // Sample processes only while System Stats tab is actively opened (and every 2nd tick)
            if (mode == HardwareDemandMode.FullMetrics &&
                (_lastFullTick == 0 || _tickCount - _lastFullTick >= 2))
            {
                _lastFullTick = _tickCount;
                UpdateTopProcesses();
            }

            var snapshot = new HardwareSnapshot
            {
                CpuPercent = Math.Clamp(cpuPercent, 0, 100),
                CpuName = hw.CpuName,
                CpuClockGhz = cpuClockGhz,
                RamPercent = Math.Clamp(ramPercent, 0, 100),
                RamUsedGb = ramUsedGb,
                RamTotalGb = ramTotalGb,
                DownloadBytesPerSec = net.downBps,
                UploadBytesPerSec = net.upBps,
                SessionDownloadBytes = _sessionRxBytes,
                SessionUploadBytes = _sessionTxBytes,
                PeakDownloadBytesPerSec = _peakDownBps,
                PeakUploadBytesPerSec = _peakUpBps,
                NetworkAdapterLabel = net.label,
                NetworkAdapterDetail = net.detail,
                CpuTempCelsius = hw.CpuTemp,
                GpuTempCelsius = hw.GpuTemp,
                GpuPercent = hw.GpuPercent,
                GpuClockMhz = hw.GpuClockMhz,
                GpuName = hw.GpuName,
                ProcessCount = _cachedProcCount,
                TopCpuProcesses = _cachedTopCpu,
                TopRamProcesses = _cachedTopRam,
                IsAdmin = _isAdmin
            };

            LatestSnapshot = snapshot;
            SnapshotUpdated?.Invoke(snapshot);
        }

        private double ReadCpuPercent()
        {
            if (!GetSystemTimes(out long idle, out long kernel, out long user))
            {
                return 0;
            }

            if (!_hasCpuTimesBaseline)
            {
                _prevSystemIdleTicks = idle;
                _prevSystemKernelTicks = kernel;
                _prevSystemUserTicks = user;
                _hasCpuTimesBaseline = true;
                return 0;
            }

            long dIdle = idle - _prevSystemIdleTicks;
            long dKernel = kernel - _prevSystemKernelTicks;
            long dUser = user - _prevSystemUserTicks;

            _prevSystemIdleTicks = idle;
            _prevSystemKernelTicks = kernel;
            _prevSystemUserTicks = user;

            long total = dKernel + dUser;
            if (total <= 0) return 0;

            return Math.Clamp(((total - dIdle) / (double)total) * 100.0, 0.0, 100.0);
        }

        private static double? ReadCpuClockGhz()
        {
            try
            {
                int count = Math.Max(1, Environment.ProcessorCount);
                var buf = new PROCESSOR_POWER_INFORMATION[count];
                uint size = (uint)(Marshal.SizeOf<PROCESSOR_POWER_INFORMATION>() * count);
                if (CallNtPowerInformation(11, IntPtr.Zero, 0, buf, size) == 0)
                {
                    double sumMhz = 0;
                    int valid = 0;
                    for (int i = 0; i < buf.Length; i++)
                    {
                        if (buf[i].CurrentMhz > 0)
                        {
                            sumMhz += buf[i].CurrentMhz;
                            valid++;
                        }
                    }
                    if (valid > 0)
                    {
                        return (sumMhz / valid) / 1000.0;
                    }
                }
            }
            catch
            {
                // Ignore unsupported power info queries.
            }
            return null;
        }

        private void UpdateTopProcesses()
        {
            var now = DateTime.UtcNow;
            double elapsedTicks = _prevProcSampleUtc != DateTime.MinValue
                ? (now - _prevProcSampleUtc).TotalSeconds * TimeSpan.TicksPerSecond * Math.Max(1, Environment.ProcessorCount)
                : 0;

            var byName = new Dictionary<string, (double CpuPct, double MemMb)>(StringComparer.OrdinalIgnoreCase);
            var nextCpuTicks = new Dictionary<int, long>();
            int procCount = 0;

            IntPtr snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (snapshot == INVALID_HANDLE_VALUE || snapshot == IntPtr.Zero)
            {
                return;
            }

            try
            {
                var pe = new PROCESSENTRY32W { dwSize = (uint)Marshal.SizeOf<PROCESSENTRY32W>() };
                if (Process32FirstW(snapshot, ref pe))
                {
                    uint pmcSize = (uint)Marshal.SizeOf<PROCESS_MEMORY_COUNTERS>();
                    do
                    {
                        procCount++;
                        int pid = (int)pe.th32ProcessID;
                        if (pid <= 4) continue;

                        string exe = pe.szExeFile ?? string.Empty;
                        if (string.IsNullOrWhiteSpace(exe)) continue;
                        if (exe.EndsWith(".exe", StringComparison.OrdinalIgnoreCase))
                        {
                            exe = exe[..^4];
                        }
                        if (string.IsNullOrWhiteSpace(exe) ||
                            exe.Equals("Idle", StringComparison.OrdinalIgnoreCase) ||
                            exe.Equals("Memory Compression", StringComparison.OrdinalIgnoreCase))
                        {
                            continue;
                        }

                        double memMb = 0;
                        double cpuPct = 0;
                        IntPtr handle = OpenProcess(0x1000, false, pid); // PROCESS_QUERY_LIMITED_INFORMATION
                        if (handle != IntPtr.Zero)
                        {
                            try
                            {
                                var pmc = new PROCESS_MEMORY_COUNTERS { cb = pmcSize };
                                if (K32GetProcessMemoryInfo(handle, out pmc, pmcSize))
                                {
                                    memMb = (double)pmc.WorkingSetSize.ToUInt64() / (1024.0 * 1024.0);
                                }

                                if (GetProcessTimes(handle, out _, out _, out long kernelTicks, out long userTicks))
                                {
                                    long totalTicks = kernelTicks + userTicks;
                                    nextCpuTicks[pid] = totalTicks;

                                    if (elapsedTicks > 0 && _prevProcCpuTicks.TryGetValue(pid, out long prevTicks))
                                    {
                                        long delta = totalTicks - prevTicks;
                                        if (delta > 0)
                                        {
                                            cpuPct = (delta / elapsedTicks) * 100.0;
                                        }
                                    }
                                }
                            }
                            finally
                            {
                                CloseHandle(handle);
                            }
                        }

                        if (byName.TryGetValue(exe, out var existing))
                        {
                            byName[exe] = (existing.CpuPct + cpuPct, existing.MemMb + memMb);
                        }
                        else
                        {
                            byName[exe] = (cpuPct, memMb);
                        }
                    }
                    while (Process32NextW(snapshot, ref pe));
                }
            }
            finally
            {
                CloseHandle(snapshot);
            }

            _prevProcCpuTicks.Clear();
            foreach (var kv in nextCpuTicks)
            {
                _prevProcCpuTicks[kv.Key] = kv.Value;
            }
            _prevProcSampleUtc = now;

            _cachedProcCount = procCount;
            _cachedTopRam = byName
                .OrderByDescending(kv => kv.Value.MemMb)
                .Take(3)
                .Select(kv => new ProcessUsageItem(kv.Key, kv.Value.CpuPct, kv.Value.MemMb))
                .ToArray();

            if (elapsedTicks > 0)
            {
                _cachedTopCpu = byName
                    .OrderByDescending(kv => kv.Value.CpuPct)
                    .Take(3)
                    .Select(kv => new ProcessUsageItem(kv.Key, Math.Clamp(kv.Value.CpuPct, 0, 100), kv.Value.MemMb))
                    .ToArray();
            }
        }

        private static (double percent, double usedGb, double totalGb) ReadMemory()
        {
            var mem = new MEMORYSTATUSEX { dwLength = (uint)Marshal.SizeOf<MEMORYSTATUSEX>() };
            if (!GlobalMemoryStatusEx(ref mem) || mem.ullTotalPhys == 0)
            {
                return (0, 0, 0);
            }

            double totalGb = mem.ullTotalPhys / (1024.0 * 1024.0 * 1024.0);
            double availGb = mem.ullAvailPhys / (1024.0 * 1024.0 * 1024.0);
            double usedGb = Math.Max(0, totalGb - availGb);
            double percent = (usedGb / totalGb) * 100.0;
            return (percent, usedGb, totalGb);
        }

        private (double downBps, double upBps, string label, string detail) ReadNetworkDetails()
        {
            var now = DateTime.UtcNow;
            var elapsed = (now - _prevNetTimeUtc).TotalSeconds;
            var net = ReadTotalNetworkBytes();

            if (!_hasInitialNetSample || elapsed <= 0.1)
            {
                _prevRxBytes = net.rxBytes;
                _prevTxBytes = net.txBytes;
                _prevNetTimeUtc = now;
                _hasInitialNetSample = true;
                return (0, 0, net.label, net.detail);
            }

            long deltaRx = Math.Max(0, net.rxBytes - _prevRxBytes);
            long deltaTx = Math.Max(0, net.txBytes - _prevTxBytes);

            double down = deltaRx / elapsed;
            double up = deltaTx / elapsed;

            _sessionRxBytes += deltaRx;
            _sessionTxBytes += deltaTx;
            if (down > _peakDownBps) _peakDownBps = down;
            if (up > _peakUpBps) _peakUpBps = up;

            _prevRxBytes = net.rxBytes;
            _prevTxBytes = net.txBytes;
            _prevNetTimeUtc = now;

            return (down, up, net.label, net.detail);
        }

        private static (long rxBytes, long txBytes, string label, string detail) ReadTotalNetworkBytes()
        {
            long rx = 0;
            long tx = 0;
            string bestLabel = "Offline";
            string bestDetail = "Tidak ada koneksi aktif";
            long bestScore = -1;

            try
            {
                foreach (var nic in NetworkInterface.GetAllNetworkInterfaces())
                {
                    if (nic.OperationalStatus != OperationalStatus.Up) continue;
                    if (nic.NetworkInterfaceType is NetworkInterfaceType.Loopback or NetworkInterfaceType.Tunnel) continue;

                    var stats = nic.GetIPStatistics();
                    long nicRx = stats.BytesReceived;
                    long nicTx = stats.BytesSent;
                    rx += nicRx;
                    tx += nicTx;

                    long score = nicRx + nicTx;
                    if (score > bestScore)
                    {
                        bestScore = score;
                        bestLabel = nic.NetworkInterfaceType == NetworkInterfaceType.Wireless80211
                            ? "Wi-Fi"
                            : (nic.NetworkInterfaceType == NetworkInterfaceType.Ethernet ? "LAN" : "Net");
                        bestDetail = string.IsNullOrWhiteSpace(nic.Description)
                            ? nic.Name
                            : $"{nic.Name} ({nic.Description})";
                    }
                }
            }
            catch
            {
                // Ignore transient network adapter changes.
            }

            return (rx, tx, bestLabel, bestDetail);
        }

        private (
            float? CpuTemp,
            float? GpuTemp,
            float? CpuLoadFallback,
            float? CpuClockMhz,
            string CpuName,
            double? GpuPercent,
            float? GpuClockMhz,
            string GpuName) ReadHardwareMetrics()
        {
            if (_sensorReader == null) return (null, null, null, null, string.Empty, null, null, string.Empty);
            return _sensorReader.ReadMetrics();
        }

        private sealed class NativeGpuSensorReader : ISensorReader
        {
            private const int ErrorSuccess = 0;
            private const uint DxgiAdapterFlagSoftware = 2;
            private const int D3dkmtQueryTypeAdapter = 0;
            private const int D3dkmtQueryTypeNode = 5;
            private static readonly Guid IidDxgiFactory1 = new("770aae78-f26f-4dba-a829-253c83d1b387");

            [UnmanagedFunctionPointer(CallingConvention.StdCall)]
            private delegate int EnumAdapters1Delegate(IntPtr factory, uint index, out IntPtr adapter);

            [UnmanagedFunctionPointer(CallingConvention.StdCall)]
            private delegate int GetDesc1Delegate(IntPtr adapter, out DXGI_ADAPTER_DESC1 desc);

            [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
            private struct DXGI_ADAPTER_DESC1
            {
                [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
                public string Description;
                public uint VendorId;
                public uint DeviceId;
                public uint SubSysId;
                public uint Revision;
                public UIntPtr DedicatedVideoMemory;
                public UIntPtr DedicatedSystemMemory;
                public UIntPtr SharedSystemMemory;
                public uint AdapterLuidLow;
                public int AdapterLuidHigh;
                public uint Flags;
            }

            [DllImport("dxgi.dll")]
            private static extern int CreateDXGIFactory1(ref Guid riid, out IntPtr ppFactory);

            [DllImport("gdi32.dll")]
            private static extern int D3DKMTQueryStatistics(IntPtr pData);

            private sealed class GpuAdapterState
            {
                public uint LuidLow { get; init; }
                public int LuidHigh { get; init; }
                public uint NodeCount { get; init; }
                public long[] PrevRunningTime { get; init; } = Array.Empty<long>();
            }

            private readonly string _cpuName;
            private readonly string _primaryGpuName;
            private readonly List<GpuAdapterState> _adapters = new();
            private IntPtr _queryBuffer;
            private long _prevSampleTicks;

            public NativeGpuSensorReader()
            {
                _cpuName = ReadCpuBrandName();
                _queryBuffer = Marshal.AllocHGlobal(1024);
                _primaryGpuName = DiscoverDxgiAndD3dKmtAdapters();
                SampleBaseline();
            }

            public (
                float? CpuTemp,
                float? GpuTemp,
                float? CpuLoadFallback,
                float? CpuClockMhz,
                string CpuName,
                double? GpuPercent,
                float? GpuClockMhz,
                string GpuName) ReadMetrics()
            {
                double? gpuPercent = ReadD3dKmtGpuUtilizationPercent();
                return (null, null, null, null, _cpuName, gpuPercent, null, _primaryGpuName);
            }

            private void SampleBaseline()
            {
                if (_queryBuffer == IntPtr.Zero || _adapters.Count == 0) return;

                _prevSampleTicks = Stopwatch.GetTimestamp();
                foreach (var adapter in _adapters)
                {
                    for (uint n = 0; n < adapter.NodeCount; n++)
                    {
                        adapter.PrevRunningTime[n] = ReadNodeRunningTime(adapter.LuidLow, adapter.LuidHigh, n);
                    }
                }
            }

            private double? ReadD3dKmtGpuUtilizationPercent()
            {
                if (_queryBuffer == IntPtr.Zero || _adapters.Count == 0) return null;

                long nowTicks = Stopwatch.GetTimestamp();
                double elapsedSec = (nowTicks - _prevSampleTicks) / (double)Stopwatch.Frequency;
                _prevSampleTicks = nowTicks;

                if (elapsedSec <= 0.01)
                {
                    return 0.0;
                }

                double elapsed100ns = elapsedSec * 10_000_000.0;
                double maxNodePct = 0.0;
                bool anyValid = false;

                foreach (var adapter in _adapters)
                {
                    for (uint n = 0; n < adapter.NodeCount; n++)
                    {
                        long cur = ReadNodeRunningTime(adapter.LuidLow, adapter.LuidHigh, n);
                        long prev = adapter.PrevRunningTime[n];
                        adapter.PrevRunningTime[n] = cur;

                        if (cur >= 0 && prev >= 0)
                        {
                            anyValid = true;
                            long delta = cur - prev;
                            if (delta > 0)
                            {
                                double pct = (delta / elapsed100ns) * 100.0;
                                if (pct > maxNodePct) maxNodePct = pct;
                            }
                        }
                    }
                }

                return anyValid ? Math.Clamp(maxNodePct, 0.0, 100.0) : null;
            }

            private long ReadNodeRunningTime(uint luidLow, int luidHigh, uint nodeId)
            {
                ZeroQueryBuffer();
                int resultOffset = IntPtr.Size == 8 ? 24 : 16;
                int nodeInputOffset = IntPtr.Size == 8 ? 800 : 792;

                Marshal.WriteInt32(_queryBuffer, 0, D3dkmtQueryTypeNode);
                Marshal.WriteInt32(_queryBuffer, 4, (int)luidLow);
                Marshal.WriteInt32(_queryBuffer, 8, luidHigh);
                Marshal.WriteInt32(_queryBuffer, nodeInputOffset, (int)nodeId);

                return D3DKMTQueryStatistics(_queryBuffer) == ErrorSuccess
                    ? Marshal.ReadInt64(_queryBuffer, resultOffset)
                    : -1;
            }

            private uint QueryAdapterNodeCount(uint luidLow, int luidHigh)
            {
                ZeroQueryBuffer();
                int resultOffset = IntPtr.Size == 8 ? 24 : 16;

                Marshal.WriteInt32(_queryBuffer, 0, D3dkmtQueryTypeAdapter);
                Marshal.WriteInt32(_queryBuffer, 4, (int)luidLow);
                Marshal.WriteInt32(_queryBuffer, 8, luidHigh);

                if (D3DKMTQueryStatistics(_queryBuffer) != ErrorSuccess) return 0;
                uint nodes = (uint)Marshal.ReadInt32(_queryBuffer, resultOffset);
                return Math.Clamp(nodes, 0u, 32u);
            }

            private void ZeroQueryBuffer()
            {
                for (int i = 0; i < 1024; i += 8)
                {
                    Marshal.WriteInt64(_queryBuffer, i, 0);
                }
            }

            private string DiscoverDxgiAndD3dKmtAdapters()
            {
                IntPtr factory = IntPtr.Zero;
                string bestName = string.Empty;
                ulong bestVram = 0;

                try
                {
                    Guid iid = IidDxgiFactory1;
                    if (CreateDXGIFactory1(ref iid, out factory) != ErrorSuccess || factory == IntPtr.Zero)
                    {
                        return string.Empty;
                    }

                    IntPtr vtable = Marshal.ReadIntPtr(factory);
                    var enumAdapters1 = Marshal.GetDelegateForFunctionPointer<EnumAdapters1Delegate>(
                        Marshal.ReadIntPtr(vtable, 12 * IntPtr.Size));

                    for (uint i = 0; enumAdapters1(factory, i, out IntPtr adapter) == ErrorSuccess && adapter != IntPtr.Zero; i++)
                    {
                        try
                        {
                            IntPtr adapterVtable = Marshal.ReadIntPtr(adapter);
                            var getDesc1 = Marshal.GetDelegateForFunctionPointer<GetDesc1Delegate>(
                                Marshal.ReadIntPtr(adapterVtable, 10 * IntPtr.Size));

                            if (getDesc1(adapter, out var desc) == ErrorSuccess)
                            {
                                if ((desc.Flags & DxgiAdapterFlagSoftware) != 0) continue;
                                string name = (desc.Description ?? string.Empty).Trim();
                                if (string.IsNullOrEmpty(name)) continue;

                                ulong vram = desc.DedicatedVideoMemory.ToUInt64();
                                if (string.IsNullOrEmpty(bestName) || vram > bestVram)
                                {
                                    bestName = name;
                                    bestVram = vram;
                                }

                                uint nodeCount = QueryAdapterNodeCount(desc.AdapterLuidLow, desc.AdapterLuidHigh);
                                if (nodeCount > 0)
                                {
                                    _adapters.Add(new GpuAdapterState
                                    {
                                        LuidLow = desc.AdapterLuidLow,
                                        LuidHigh = desc.AdapterLuidHigh,
                                        NodeCount = nodeCount,
                                        PrevRunningTime = new long[nodeCount]
                                    });
                                }
                            }
                        }
                        finally
                        {
                            Marshal.Release(adapter);
                        }
                    }
                }
                catch
                {
                    // Return whatever GPU info could be collected safely.
                }
                finally
                {
                    if (factory != IntPtr.Zero)
                    {
                        Marshal.Release(factory);
                    }
                }

                return bestName;
            }

            private static string ReadCpuBrandName()
            {
                try
                {
                    using var key = Registry.LocalMachine.OpenSubKey(@"HARDWARE\DESCRIPTION\System\CentralProcessor\0");
                    if (key?.GetValue("ProcessorNameString") is string raw && !string.IsNullOrWhiteSpace(raw))
                    {
                        return string.Join(' ', raw.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries));
                    }
                }
                catch { }
                return string.Empty;
            }

            public void Dispose()
            {
                if (_queryBuffer != IntPtr.Zero)
                {
                    Marshal.FreeHGlobal(_queryBuffer);
                    _queryBuffer = IntPtr.Zero;
                }
                _adapters.Clear();
            }
        }

        private void CleanupCounters()
        {
            try { _sensorReader?.Dispose(); } catch { }
            _sensorReader = null;
            _sensorInitAttempted = false;
        }

        public static bool CheckIsAdministrator()
        {
            try
            {
                using var identity = WindowsIdentity.GetCurrent();
                var principal = new WindowsPrincipal(identity);
                return principal.IsInRole(WindowsBuiltInRole.Administrator);
            }
            catch
            {
                return false;
            }
        }

        public static bool RestartAsAdministrator()
        {
            try
            {
                var exePath = Environment.ProcessPath;
                if (string.IsNullOrEmpty(exePath)) return false;

                var startInfo = new ProcessStartInfo
                {
                    FileName = exePath,
                    Arguments = "--elevated",
                    UseShellExecute = true,
                    Verb = "runas"
                };
                Process.Start(startInfo);
                return true;
            }
            catch
            {
                return false;
            }
        }

        public void Dispose()
        {
            _cts.Cancel();
            try
            {
                _pollingTask?.Wait(500);
            }
            catch { }
            _cts.Dispose();
            CleanupCounters();
        }
    }
}

