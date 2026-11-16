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
using LibreHardwareMonitor.Hardware;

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
        private void EnsureLibreHardwareMonitorInitialized()
        {
            if (_sensorReader != null || _sensorInitAttempted) return;
            _sensorInitAttempted = true;
            _sensorReader = CreateLibreSensorReader();
        }

        [MethodImpl(MethodImplOptions.NoInlining)]
        private static ISensorReader? CreateLibreSensorReader()
        {
            try
            {
                return new LibreSensorReader();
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
                EnsureLibreHardwareMonitorInitialized();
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

        private sealed class LibreSensorReader : ISensorReader
        {
            private sealed class UpdateVisitor : IVisitor
            {
                public void VisitComputer(IComputer computer) => computer.Traverse(this);

                public void VisitHardware(IHardware hardware)
                {
                    hardware.Update();
                    foreach (var sub in hardware.SubHardware)
                    {
                        sub.Accept(this);
                    }
                }

                public void VisitSensor(ISensor sensor) { }
                public void VisitParameter(IParameter parameter) { }
            }

            private readonly UpdateVisitor _visitor = new();
            private Computer? _computer;

            public LibreSensorReader()
            {
                _computer = new Computer
                {
                    IsCpuEnabled = true,
                    IsGpuEnabled = true
                };
                _computer.Open();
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
                if (_computer == null) return (null, null, null, null, string.Empty, null, null, string.Empty);

                float? cpuTemp = null;
                float? gpuTemp = null;
                float? cpuLoad = null;
                float? cpuClockMhz = null;
                string cpuName = string.Empty;
                double? gpuPercent = null;
                float? gpuClockMhz = null;
                string gpuName = string.Empty;

                try
                {
                    _computer.Accept(_visitor);

                    foreach (var hw in _computer.Hardware)
                    {
                        if (hw.HardwareType == HardwareType.Cpu)
                        {
                            if (string.IsNullOrEmpty(cpuName)) cpuName = hw.Name;

                            float? firstTemp = null;
                            float? preferredTemp = null;
                            double clockSum = 0;
                            int clockCount = 0;

                            foreach (var s in hw.Sensors)
                            {
                                if (!s.Value.HasValue) continue;
                                float val = s.Value.Value;

                                if (s.SensorType == SensorType.Temperature)
                                {
                                    firstTemp ??= val;
                                    if (preferredTemp == null &&
                                        (s.Name.Contains("Package", StringComparison.OrdinalIgnoreCase) ||
                                         s.Name.Contains("Tctl", StringComparison.OrdinalIgnoreCase) ||
                                         s.Name.Contains("Average", StringComparison.OrdinalIgnoreCase)))
                                    {
                                        preferredTemp = val;
                                    }
                                }
                                else if (s.SensorType == SensorType.Load &&
                                         cpuLoad == null &&
                                         s.Name.Contains("Total", StringComparison.OrdinalIgnoreCase))
                                {
                                    cpuLoad = val;
                                }
                                else if (s.SensorType == SensorType.Clock &&
                                         val > 0 &&
                                         !s.Name.Contains("Bus", StringComparison.OrdinalIgnoreCase))
                                {
                                    clockSum += val;
                                    clockCount++;
                                }
                            }

                            cpuTemp ??= preferredTemp ?? firstTemp;
                            if (clockCount > 0)
                            {
                                cpuClockMhz ??= (float)(clockSum / clockCount);
                            }
                        }
                        else if (hw.HardwareType is HardwareType.GpuNvidia or HardwareType.GpuAmd or HardwareType.GpuIntel)
                        {
                            if (string.IsNullOrEmpty(gpuName)) gpuName = hw.Name;

                            float? maxLoad = null;
                            float? coreLoad = null;

                            foreach (var s in hw.Sensors)
                            {
                                if (!s.Value.HasValue) continue;
                                float val = s.Value.Value;

                                if (s.SensorType == SensorType.Temperature && gpuTemp == null)
                                {
                                    gpuTemp = val;
                                }
                                else if (s.SensorType == SensorType.Clock &&
                                         gpuClockMhz == null &&
                                         val > 0 &&
                                         s.Name.Contains("Core", StringComparison.OrdinalIgnoreCase))
                                {
                                    gpuClockMhz = val;
                                }
                                else if (s.SensorType == SensorType.Load)
                                {
                                    if (maxLoad == null || val > maxLoad.Value) maxLoad = val;
                                    if (coreLoad == null && s.Name.Contains("GPU Core", StringComparison.OrdinalIgnoreCase))
                                    {
                                        coreLoad = val;
                                    }
                                }
                            }

                            if (coreLoad.HasValue || maxLoad.HasValue)
                            {
                                double clamped = Math.Clamp(coreLoad ?? maxLoad ?? 0f, 0, 100);
                                gpuPercent = gpuPercent.HasValue ? Math.Max(gpuPercent.Value, clamped) : clamped;
                            }
                        }
                    }
                }
                catch
                {
                    // Ignore transient sensor read issues.
                }

                return (cpuTemp, gpuTemp, cpuLoad, cpuClockMhz, cpuName, gpuPercent, gpuClockMhz, gpuName);
            }

            public void Dispose()
            {
                try { _computer?.Close(); } catch { }
                _computer = null;
            }
        }

        private void CleanupCounters()
        {
            try { _sensorReader?.Dispose(); } catch { }
            _sensorReader = null;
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

