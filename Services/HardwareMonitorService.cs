using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.Net.NetworkInformation;
using System.Runtime.InteropServices;
using System.Security.Principal;
using System.Threading;
using System.Threading.Tasks;
using LibreHardwareMonitor.Hardware;

namespace PillNotch.Services
{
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

        private readonly CancellationTokenSource _cts = new();
        private readonly UpdateVisitor _visitor = new();
        private readonly bool _isAdmin;

        private PerformanceCounter? _cpuCounter;
        private Computer? _computer;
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
        }

        public void Start()
        {
            if (_pollingTask != null) return;

            _pollingTask = Task.Run(() => PollingLoopAsync(_cts.Token), _cts.Token);
        }

        private async Task PollingLoopAsync(CancellationToken ct)
        {
            InitializeCounters();

            try
            {
                // Initial sample right away (second sample gives accurate CPU & Net deltas).
                SampleAndPublish();

                while (!ct.IsCancellationRequested)
                {
                    await Task.Delay(_intervalMs, ct).ConfigureAwait(false);
                    SampleAndPublish();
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

        private void InitializeCounters()
        {
            try
            {
                _cpuCounter = new PerformanceCounter("Processor", "% Processor Time", "_Total");
                _ = _cpuCounter.NextValue(); // Prime first reading.
            }
            catch
            {
                _cpuCounter = null;
            }

            try
            {
                _computer = new Computer
                {
                    IsCpuEnabled = true,
                    IsGpuEnabled = true
                };
                _computer.Open();
            }
            catch
            {
                _computer = null;
            }

            var initNet = ReadTotalNetworkBytes();
            _prevRxBytes = initNet.rxBytes;
            _prevTxBytes = initNet.txBytes;
            _prevNetTimeUtc = DateTime.UtcNow;
            _hasInitialNetSample = true;
        }

        private void SampleAndPublish()
        {
            _tickCount++;

            double cpuPercent = ReadCpuPercent();
            var (ramPercent, ramUsedGb, ramTotalGb) = ReadMemory();
            var net = ReadNetworkDetails();
            var hw = ReadHardwareMetrics();

            if (cpuPercent <= 0 && hw.CpuLoadFallback.HasValue)
            {
                cpuPercent = hw.CpuLoadFallback.Value;
            }

            double? cpuClockGhz = hw.CpuClockMhz.HasValue && hw.CpuClockMhz.Value > 0
                ? hw.CpuClockMhz.Value / 1000.0
                : ReadCpuClockGhz();

            // Sample top processes on ticks 1, 2, and then every 2nd tick (~3s) to keep overhead near zero.
            if (_tickCount <= 2 || _tickCount % 2 == 0)
            {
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
            if (_cpuCounter == null) return 0;
            try
            {
                return _cpuCounter.NextValue();
            }
            catch
            {
                return 0;
            }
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

            Process[] procs;
            try
            {
                procs = Process.GetProcesses();
                procCount = procs.Length;
            }
            catch
            {
                return;
            }

            foreach (var p in procs)
            {
                try
                {
                    int pid = p.Id;
                    if (pid <= 4) continue;

                    string name = p.ProcessName;
                    if (string.IsNullOrWhiteSpace(name) ||
                        name.Equals("Idle", StringComparison.OrdinalIgnoreCase) ||
                        name.Equals("Memory Compression", StringComparison.OrdinalIgnoreCase))
                    {
                        continue;
                    }

                    double memMb = p.WorkingSet64 / (1024.0 * 1024.0);
                    double cpuPct = 0;

                    IntPtr handle = OpenProcess(0x1000, false, pid); // PROCESS_QUERY_LIMITED_INFORMATION
                    if (handle != IntPtr.Zero)
                    {
                        try
                        {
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

                    if (byName.TryGetValue(name, out var existing))
                    {
                        byName[name] = (existing.CpuPct + cpuPct, existing.MemMb + memMb);
                    }
                    else
                    {
                        byName[name] = (cpuPct, memMb);
                    }
                }
                catch
                {
                    // Ignore exited processes.
                }
                finally
                {
                    p.Dispose();
                }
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

                        var tempSensors = hw.Sensors
                            .Where(s => s.SensorType == SensorType.Temperature && s.Value.HasValue)
                            .ToList();

                        var preferred = tempSensors.FirstOrDefault(s =>
                            s.Name.Contains("Package", StringComparison.OrdinalIgnoreCase) ||
                            s.Name.Contains("Tctl", StringComparison.OrdinalIgnoreCase) ||
                            s.Name.Contains("Average", StringComparison.OrdinalIgnoreCase));

                        cpuTemp ??= preferred?.Value ?? tempSensors.FirstOrDefault()?.Value;

                        var totalLoad = hw.Sensors.FirstOrDefault(s =>
                            s.SensorType == SensorType.Load &&
                            s.Name.Contains("Total", StringComparison.OrdinalIgnoreCase) &&
                            s.Value.HasValue);

                        cpuLoad ??= totalLoad?.Value;

                        var clockSensors = hw.Sensors
                            .Where(s => s.SensorType == SensorType.Clock &&
                                        !s.Name.Contains("Bus", StringComparison.OrdinalIgnoreCase) &&
                                        s.Value.HasValue &&
                                        s.Value.Value > 0)
                            .Select(s => s.Value!.Value)
                            .ToList();
                        if (clockSensors.Count > 0)
                        {
                            cpuClockMhz ??= clockSensors.Average();
                        }
                    }
                    else if (hw.HardwareType is HardwareType.GpuNvidia or HardwareType.GpuAmd or HardwareType.GpuIntel)
                    {
                        if (string.IsNullOrEmpty(gpuName)) gpuName = hw.Name;

                        var gpuTempSensor = hw.Sensors.FirstOrDefault(s =>
                            s.SensorType == SensorType.Temperature && s.Value.HasValue);
                        gpuTemp ??= gpuTempSensor?.Value;

                        var gpuClockSensor = hw.Sensors.FirstOrDefault(s =>
                            s.SensorType == SensorType.Clock &&
                            s.Name.Contains("Core", StringComparison.OrdinalIgnoreCase) &&
                            s.Value.HasValue &&
                            s.Value.Value > 0);
                        gpuClockMhz ??= gpuClockSensor?.Value;

                        var gpuLoadSensors = hw.Sensors
                            .Where(s => s.SensorType == SensorType.Load && s.Value.HasValue)
                            .ToList();
                        if (gpuLoadSensors.Count > 0)
                        {
                            var coreLoad = gpuLoadSensors.FirstOrDefault(s =>
                                s.Name.Contains("GPU Core", StringComparison.OrdinalIgnoreCase));
                            double bestLoad = coreLoad?.Value ?? gpuLoadSensors.Max(s => s.Value ?? 0f);
                            double clamped = Math.Clamp(bestLoad, 0, 100);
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

        private void CleanupCounters()
        {
            try { _cpuCounter?.Dispose(); } catch { }
            _cpuCounter = null;

            try { _computer?.Close(); } catch { }
            _computer = null;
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

