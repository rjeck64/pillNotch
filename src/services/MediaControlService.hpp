#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pn {

struct NotchMediaState {
    bool hasSession = false;
    std::string title = "Tidak ada media";
    std::string artist;
    std::string albumTitle;
    std::string sourceAppId;
    bool isPlaying = false;
    double playbackRate = 1.0;
    double positionSec = 0.0;
    double durationSec = 0.0;
    int64_t positionUpdatedQpc = 0;

    // Decoded 128x128 (or scaled) premultiplied BGRA bitmap pixels shared without deep copy
    int artWidth = 0;
    int artHeight = 0;
    uint64_t artVersion = 0;
    std::shared_ptr<const std::vector<uint8_t>> artBgra;

    double GetEstimatedPositionSec() const;
};

class MediaControlService {
public:
    MediaControlService() = default;
    ~MediaControlService();

    MediaControlService(const MediaControlService&) = delete;
    MediaControlService& operator=(const MediaControlService&) = delete;

    void InitializeAsync(HWND notifyHwnd, UINT notifyMsg);
    void Shutdown();

    NotchMediaState CurrentState() const;

    void TogglePlayPause();
    void Next();
    void Previous();
    void SeekSeconds(double sec);

private:
    struct Impl;
    std::shared_ptr<Impl> _impl;
};

} // namespace pn
