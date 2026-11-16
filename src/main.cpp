#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#include <shellscalingapi.h>
#include <winrt/base.h>

#include "config/NotchSettings.hpp"
#include "services/TrayService.hpp"
#include "services/Win32Helper.hpp"
#include "ui/NotchWindow.hpp"
#include "ui/SettingsWindow.hpp"

#include <cstdio>
#include <cstring>

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    winrt::init_apartment(winrt::apartment_type::single_threaded);

    bool memProbe = lpCmdLine && wcsstr(lpCmdLine, L"--mem-probe") != nullptr;

    HANDLE singleInstanceMutex = nullptr;
    if (!memProbe) {
        singleInstanceMutex = CreateMutexW(nullptr, FALSE, L"PillNotch_SingleInstance_Mutex");
        if (singleInstanceMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            CloseHandle(singleInstanceMutex);
            return 0;
        }
    }

    pn::NotchSettings settings = pn::NotchSettings::Load();
    if (!memProbe) {
        settings.Save();
    }

    pn::NotchWindow notch(settings);
    if (!notch.Create(hInstance)) {
        if (singleInstanceMutex) CloseHandle(singleInstanceMutex);
        return 1;
    }

    pn::TrayService tray;
    pn::SettingsWindow settingsWin(settings);
    settingsWin.onSettingsChanged = [&]() {
        notch.ApplySettings();
        if (!memProbe) {
            tray.UpdateState(notch.IsPinned(), settings.displayMode == pn::NotchDisplayMode::AttachedNotch,
                             settings.visibilityMode != pn::NotchVisibilityMode::AlwaysVisible);
        }
    };
    settingsWin.onRecenterRequested = [&]() { notch.RecenterWindow(); };
    settingsWin.onTestNotificationRequested = [&]() { notch.TriggerNotificationPreview(); };

    if (!memProbe) {
        tray.Initialize(hInstance);
        tray.onToggleExpand = [&]() { notch.ToggleExpandFromTray(); };
        tray.onTogglePin = [&]() { notch.TogglePin(); };
        tray.onToggleMode = [&]() { notch.ToggleDisplayMode(); };
        tray.onToggleAutoHide = [&]() { notch.ToggleAutoHideMode(); };
        tray.onRecenter = [&]() { notch.RecenterWindow(); };
        tray.onOpenSettings = [&](const std::string& sec) { settingsWin.Show(hInstance, sec); };
        tray.onExit = []() { PostQuitMessage(0); };
        notch.onStateChanged = [&](bool pinned, bool notchMode, bool autoHide) {
            tray.UpdateState(pinned, notchMode, autoHide);
        };
        notch.onOpenSettings = [&](const std::string& sec) { settingsWin.Show(hInstance, sec); };
        tray.UpdateState(notch.IsPinned(), settings.displayMode == pn::NotchDisplayMode::AttachedNotch, settings.visibilityMode != pn::NotchVisibilityMode::AlwaysVisible);
    }

    notch.onExitRequested = []() { PostQuitMessage(0); };

    if (memProbe) {
        SetTimer(notch.Handle(), 99, 1200, nullptr);
        MSG msg{};
        int probeStep = 0;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_TIMER && msg.wParam == 99) {
                ++probeStep;
                PROCESS_MEMORY_COUNTERS_EX pmc{};
                pmc.cb = sizeof(pmc);
                GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc));
                if (probeStep == 1) {
                    char line[256];
                    std::snprintf(line, sizeof(line), "NativeBeforeTrim: WS=%.1fMB Priv=%.1fMB\n",
                        pmc.WorkingSetSize / 1048576.0, pmc.PrivateUsage / 1048576.0);
                    AttachConsole(ATTACH_PARENT_PROCESS);
                    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
                    DWORD wr = 0;
                    if (hOut != INVALID_HANDLE_VALUE) WriteFile(hOut, line, static_cast<DWORD>(std::strlen(line)), &wr, nullptr);
                    pn::Win32Helper::TrimProcessWorkingSet();
                } else if (probeStep >= 2) {
                    char line[256];
                    std::snprintf(line, sizeof(line), "NativeAfterTrim:  WS=%.1fMB Priv=%.1fMB\n",
                        pmc.WorkingSetSize / 1048576.0, pmc.PrivateUsage / 1048576.0);
                    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
                    DWORD wr = 0;
                    if (hOut != INVALID_HANDLE_VALUE) WriteFile(hOut, line, static_cast<DWORD>(std::strlen(line)), &wr, nullptr);
                    PostQuitMessage(0);
                }
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    } else {
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        settings.Save();
    }

    settingsWin.Close();
    tray.Shutdown();
    notch.Destroy();
    if (singleInstanceMutex) CloseHandle(singleInstanceMutex);
    winrt::uninit_apartment();
    return 0;
}
