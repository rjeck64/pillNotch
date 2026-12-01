#pragma once

#include <d2d1.h>
#include <winrt/base.h>

namespace pn {

enum class VectorIconId {
    ChevronLeft = 0,
    ChevronRight,
    Pin,
    TabMusic,
    TabSystem,
    TabTimer,
    TabShelf,
    TabNotes,
    TabTodo,
    TabNotifications,
    MediaPrev,
    MediaNext,
    MediaPlay,
    MediaPause,
    LyricsBubble,
    SpeakerOn,
    SpeakerOff,
    BrightnessSun,
    KeyLock,
    PowerBolt,
    CheckMark,
    Plus,
    CloseX,
    UploadTray,
    EditPencil,
    RefreshSpin,
    FolderOpen,
    UndoArrow,
    RedoArrow,
    LapFlag,
    SwitchView,
    SearchGlass,
    CopyDocs,
    TabDevices,
    DeviceLaptop,
    DeviceMouse,
    DeviceHeadset,
    DeviceEarbuds,
    DeviceKeyboard,
    DeviceGamepad,
    DeviceBluetooth,
    SettingsGear,
    SettingsPalette,
    SettingsDisplay,
    SettingsWidgets,
    SettingsInfo
};

void DrawVectorIcon(
    ID2D1DCRenderTarget* rt,
    ID2D1Factory* factory,
    VectorIconId id,
    float left,
    float top,
    float size,
    const D2D1_COLOR_F& color,
    bool filled = false,
    float strokeWidth = 1.35f);

void FillGlassCard(
    ID2D1DCRenderTarget* rt,
    float x,
    float y,
    float w,
    float h,
    float radius,
    bool hovered,
    float alpha = 1.0f,
    bool frameless = false);

void FillSoftPill(
    ID2D1DCRenderTarget* rt,
    float x,
    float y,
    float w,
    float h,
    float radius,
    bool hovered,
    float alpha = 1.0f,
    const D2D1_COLOR_F* tint = nullptr);

void DrawSlimScrollbar(
    ID2D1DCRenderTarget* rt,
    float x,
    float y,
    float h,
    float scrollOffset,
    float maxScroll,
    float viewportH,
    float alpha = 1.0f);

void DrawRoundStrokedGeometry(
    ID2D1DCRenderTarget* rt,
    ID2D1Factory* factory,
    ID2D1Geometry* geom,
    ID2D1Brush* brush,
    float strokeWidth);

void DrawRoundedBitmap(
    ID2D1DCRenderTarget* rt,
    ID2D1Bitmap* bmp,
    float x,
    float y,
    float w,
    float h,
    float radius,
    float alpha = 1.0f);

void ReleaseVectorIconCache(ID2D1DCRenderTarget* rt, ID2D1Factory* factory);

} // namespace pn
