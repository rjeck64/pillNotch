cmake_minimum_required(VERSION 3.24)
if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
endif()
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
project(PillNotchNative LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(PillNotch WIN32
    src/main.cpp
    src/core/JsonLite.cpp
    src/config/NotchSettings.cpp
    src/services/Win32Helper.cpp
    src/services/TrayService.cpp
    src/services/PersistenceServices.cpp
    src/services/HardwareMonitorService.cpp
    src/services/DeviceBatteryService.cpp
    src/services/MediaControlService.cpp
    src/services/LyricsService.cpp
    src/services/NotificationListenerService.cpp
    src/services/SystemOsdService.cpp
    src/ui/D2DRenderer.cpp
    src/ui/VectorIcons.cpp
    src/ui/OwnedTextPopup.cpp
    src/ui/NotchWindow.cpp
    src/ui/NotchTabs.cpp
    src/ui/SettingsWindow.cpp
    src/resources.rc
)

target_include_directories(PillNotch PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(PillNotch PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00
    NTDDI_VERSION=0x0A00000C
)

if(MSVC)
    target_compile_options(PillNotch PRIVATE
        /utf-8
        /permissive-
        /EHsc
        /W3
        $<$<CONFIG:Release>:/O2 /Oi /GL /Gy>
    )
    target_link_options(PillNotch PRIVATE
        /SUBSYSTEM:WINDOWS
        /MANIFEST:NO
        /DELAYLOAD:winhttp.dll
        /DELAYLOAD:winsqlite3.dll
        /DELAYLOAD:dxva2.dll
        /DELAYLOAD:comdlg32.dll
        /DELAYLOAD:dxgi.dll
        /DELAYLOAD:powrprof.dll
        /DELAYLOAD:iphlpapi.dll
        $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>
    )
endif()

target_link_libraries(PillNotch PRIVATE
    delayimp
    d2d1
    dwrite
    windowscodecs
    dwmapi
    dxgi
    dxva2
    gdi32
    user32
    shell32
    ole32
    oleaut32
    winhttp
    winmm
    powrprof
    iphlpapi
    shcore
    cfgmgr32
    setupapi
    hid
    advapi32
    comdlg32
    comctl32
    winsqlite3
    windowsapp
    wbemuuid
)
