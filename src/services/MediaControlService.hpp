#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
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
    double positionSec = 0.0;
    double durationSec = 0.0;
    int64_t positionUpdatedQpc = 0;

    // Decoded 128x128 (or scaled) premultiplied BGRA bitmap pixels
    int artWidth = 0;
    int artHeight = 0;
    std::vector<uint8_t> artBgra;

    double GetEstimatedPositionSec() const;
};

class MediaControlService {
public:
    std::function<void()> onStateChanged;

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
    Impl* _impl = nullptr;
};

} // namespace pn
