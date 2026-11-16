#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wincodec.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

#include "services/MediaControlService.hpp"
#include "core/JsonLite.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <thread>

namespace winrt_wmc = winrt::Windows::Media::Control;
namespace winrt_streams = winrt::Windows::Storage::Streams;

namespace pn {

namespace {

int64_t QpcNow() {
    LARGE_INTEGER li{};
    QueryPerformanceCounter(&li);
    return li.QuadPart;
}

int64_t QpcFreq() {
    static int64_t f = []() {
        LARGE_INTEGER li{};
        QueryPerformanceFrequency(&li);
        return std::max<int64_t>(1, li.QuadPart);
    }();
    return f;
}

std::string LowerTrim(std::string s) {
    size_t a = 0;
    while (a < s.size() && (unsigned char)s[a] <= ' ') ++a;
    size_t b = s.size();
    while (b > a && (unsigned char)s[b - 1] <= ' ') --b;
    s = s.substr(a, b - a);
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string BuildTrackSig(const std::string& title, const std::string& artist) {
    return LowerTrim(title) + "|" + LowerTrim(artist);
}

bool DecodeWicThumbnail(const winrt_streams::IRandomAccessStreamReference& ref, int& outW, int& outH, std::vector<uint8_t>& outBgra) {
    outW = 0;
    outH = 0;
    outBgra.clear();
    if (!ref) return false;

    try {
        auto stream = ref.OpenReadAsync().get();
        if (!stream || stream.Size() == 0) return false;

        uint64_t sz = std::min<uint64_t>(stream.Size(), 4 * 1024 * 1024);
        winrt_streams::DataReader reader(stream);
        uint32_t loaded = reader.LoadAsync(static_cast<uint32_t>(sz)).get();
        if (loaded == 0) return false;

        std::vector<uint8_t> encoded(loaded);
        reader.ReadBytes(encoded);
        reader.Close();
        stream.Close();

        winrt::com_ptr<IWICImagingFactory> wic;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.put()))) || !wic) {
            return false;
        }

        winrt::com_ptr<IWICStream> wicStream;
        if (FAILED(wic->CreateStream(wicStream.put()))) return false;
        if (FAILED(wicStream->InitializeFromMemory(encoded.data(), static_cast<DWORD>(encoded.size())))) return false;

        winrt::com_ptr<IWICBitmapDecoder> decoder;
        if (FAILED(wic->CreateDecoderFromStream(wicStream.get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.put()))) return false;

        winrt::com_ptr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, frame.put()))) return false;

        UINT origW = 0, origH = 0;
        frame->GetSize(&origW, &origH);
        if (origW == 0 || origH == 0) return false;

        constexpr UINT kTargetSize = 128;
        UINT dstW = kTargetSize, dstH = kTargetSize;
        if (origW >= origH) {
            dstW = kTargetSize;
            dstH = std::max<UINT>(1, static_cast<UINT>(std::lround((static_cast<double>(origH) / origW) * kTargetSize)));
        } else {
            dstH = kTargetSize;
            dstW = std::max<UINT>(1, static_cast<UINT>(std::lround((static_cast<double>(origW) / origH) * kTargetSize)));
        }

        winrt::com_ptr<IWICBitmapScaler> scaler;
        if (FAILED(wic->CreateBitmapScaler(scaler.put()))) return false;
        if (FAILED(scaler->Initialize(frame.get(), dstW, dstH, WICBitmapInterpolationModeFant))) return false;

        winrt::com_ptr<IWICFormatConverter> converter;
        if (FAILED(wic->CreateFormatConverter(converter.put()))) return false;
        if (FAILED(converter->Initialize(scaler.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
            return false;
        }

        outW = static_cast<int>(dstW);
        outH = static_cast<int>(dstH);
        UINT stride = dstW * 4;
        outBgra.resize(static_cast<size_t>(stride) * dstH);
        if (FAILED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(outBgra.size()), outBgra.data()))) {
            outW = outH = 0;
            outBgra.clear();
            return false;
        }
        return true;
    } catch (...) {
        outW = outH = 0;
        outBgra.clear();
        return false;
    }
}

} // namespace

double NotchMediaState::GetEstimatedPositionSec() const {
    if (!hasSession) return 0.0;
    double pos = positionSec;
    if (isPlaying && positionUpdatedQpc > 0) {
        double elapsed = (QpcNow() - positionUpdatedQpc) / static_cast<double>(QpcFreq());
        if (elapsed > 0.0 && elapsed < 14400.0) {
            pos += elapsed;
        }
    }
    if (pos < 0.0) pos = 0.0;
    if (durationSec > 0.0 && pos > durationSec) pos = durationSec;
    return pos;
}

struct MediaControlService::Impl {
    HWND notifyHwnd = nullptr;
    UINT notifyMsg = 0;
    std::function<void()>* onChangedPtr = nullptr;

    mutable std::mutex sessionMutex;
    mutable std::mutex stateMutex;

    winrt_wmc::GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
    winrt_wmc::GlobalSystemMediaTransportControlsSession currentSession{nullptr};
    winrt::event_token managerToken{};
    winrt::event_token propsToken{};
    winrt::event_token playbackToken{};
    winrt::event_token timelineToken{};

    std::atomic<bool> disposed{false};
    std::atomic<int64_t> refreshGen{0};
    std::thread initThread;

    NotchMediaState currentState;

    // Seek resilience anchor
    bool hasSeekAnchor = false;
    std::string seekTrackSig;
    std::string seekTitleNorm;
    double seekTargetSec = 0.0;
    int64_t seekOriginalQpc = 0;
    int64_t seekAnchorSetQpc = 0;
    double preSeekRawSec = 0.0;
    double lastRawPosSec = 0.0;
    int64_t lastRawUpdatedUtc100ns = 0;

    void NotifyUi() {
        if (!disposed && notifyHwnd && notifyMsg) {
            PostMessageW(notifyHwnd, notifyMsg, 0, 0);
        }
    }

    void AttachSession(winrt_wmc::GlobalSystemMediaTransportControlsSession next) {
        std::lock_guard<std::mutex> lk(sessionMutex);
        if (currentSession) {
            try {
                currentSession.MediaPropertiesChanged(propsToken);
                currentSession.PlaybackInfoChanged(playbackToken);
                currentSession.TimelinePropertiesChanged(timelineToken);
            } catch (...) {}
        }
        currentSession = next;
        if (currentSession) {
            try {
                propsToken = currentSession.MediaPropertiesChanged([this](auto&&, auto&&) { RefreshStateAsync(); });
                playbackToken = currentSession.PlaybackInfoChanged([this](auto&&, auto&&) { RefreshStateAsync(); });
                timelineToken = currentSession.TimelinePropertiesChanged([this](auto&& s, auto&&) { OnTimelineChanged(s); });
            } catch (...) {}
        }
    }

    double ResolveEffectiveTimelineLocked(
        const std::string& title,
        const std::string& artist,
        bool isPlaying,
        double rawPos,
        double rawDur,
        int64_t rawUpdatedUtc100ns,
        double duration,
        int64_t& outUpdatedQpc) {
        int64_t nowQpc = QpcNow();
        lastRawPosSec = rawPos;
        lastRawUpdatedUtc100ns = rawUpdatedUtc100ns;
        outUpdatedQpc = nowQpc;

        if (!hasSeekAnchor) return rawPos;

        double sinceSeekSec = (nowQpc - seekAnchorSetQpc) / static_cast<double>(QpcFreq());
        bool sameTrack = BuildTrackSig(title, artist) == seekTrackSig ||
                         (!seekTitleNorm.empty() && LowerTrim(title) == seekTitleNorm);

        if (!sameTrack || sinceSeekSec > 35.0) {
            hasSeekAnchor = false;
            return rawPos;
        }

        double anchorEst = seekTargetSec;
        if (isPlaying && seekAnchorSetQpc > 0) {
            double e = sinceSeekSec;
            if (e > 0.0 && e < 14400.0) anchorEst += e;
        }
        if (duration > 0.0 && anchorEst > duration) anchorEst = duration;

        bool smtcMatched = sinceSeekSec >= 4.0 && rawDur > 0.0 && rawPos > 1.5 && std::abs(rawPos - anchorEst) <= 3.5 &&
                           std::abs(rawPos - preSeekRawSec) > 1.0;
        bool loopedEnd = duration > 5.0 && anchorEst >= duration - 2.0 && rawPos < 3.0 && sinceSeekSec > 2.0;

        if (smtcMatched || loopedEnd) {
            hasSeekAnchor = false;
            return rawPos;
        }
        return anchorEst;
    }

    void OnTimelineChanged(const winrt_wmc::GlobalSystemMediaTransportControlsSession& sender) {
        if (disposed || !sender) return;
        try {
            auto tl = sender.GetTimelineProperties();
            if (!tl) return;
            double rawPos = std::max(0.0, tl.Position().count() / 10000000.0);
            double rawDur = std::max(0.0, tl.EndTime().count() / 10000000.0);
            int64_t rawUpd = tl.LastUpdatedTime().time_since_epoch().count();

            {
                std::lock_guard<std::mutex> lk(stateMutex);
                if (!currentState.hasSession) return;
                double dur = rawDur > 0.0 ? rawDur : currentState.durationSec;
                int64_t effQpc = QpcNow();
                double effPos = ResolveEffectiveTimelineLocked(
                    currentState.title, currentState.artist, currentState.isPlaying,
                    rawPos, rawDur, rawUpd, dur, effQpc);
                currentState.positionSec = effPos;
                currentState.durationSec = dur;
                currentState.positionUpdatedQpc = effQpc;
            }
            NotifyUi();
        } catch (...) {}
    }

    void RefreshStateSync(int64_t myGen) {
        if (disposed) return;
        winrt_wmc::GlobalSystemMediaTransportControlsSession session{nullptr};
        {
            std::lock_guard<std::mutex> lk(sessionMutex);
            session = currentSession;
        }

        if (!session) {
            {
                std::lock_guard<std::mutex> lk(stateMutex);
                hasSeekAnchor = false;
                currentState = NotchMediaState{};
            }
            NotifyUi();
            return;
        }

        try {
            auto props = session.TryGetMediaPropertiesAsync().get();
            if (disposed || refreshGen.load() != myGen) return;

            std::string rawTitle = props ? winrt::to_string(props.Title()) : "";
            std::string rawArtist = props ? winrt::to_string(props.Artist()) : "";
            std::string rawAlbum = props ? winrt::to_string(props.AlbumTitle()) : "";

            int artW = 0, artH = 0;
            std::vector<uint8_t> artBgra;
            if (props && props.Thumbnail()) {
                DecodeWicThumbnail(props.Thumbnail(), artW, artH, artBgra);
                if (disposed || refreshGen.load() != myGen) return;
            }

            auto playback = session.GetPlaybackInfo();
            bool isPlaying = playback && playback.PlaybackStatus() == winrt_wmc::GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;

            double rawPos = 0.0, rawDur = 0.0;
            int64_t rawUpd = 0;
            try {
                auto tl = session.GetTimelineProperties();
                if (tl) {
                    rawPos = std::max(0.0, tl.Position().count() / 10000000.0);
                    rawDur = std::max(0.0, tl.EndTime().count() / 10000000.0);
                    rawUpd = tl.LastUpdatedTime().time_since_epoch().count();
                }
            } catch (...) {}

            std::string appId = winrt::to_string(session.SourceAppUserModelId());

            {
                std::lock_guard<std::mutex> lk(stateMutex);
                if (refreshGen.load() != myGen) return;

                std::string title = !rawTitle.empty() ? rawTitle : (currentState.hasSession ? currentState.title : "Media Aktif");
                std::string artist = !rawArtist.empty() ? rawArtist : (currentState.hasSession ? currentState.artist : "");
                bool sameTrack = currentState.hasSession && BuildTrackSig(title, artist) == BuildTrackSig(currentState.title, currentState.artist);
                double dur = rawDur > 0.0 ? rawDur : (sameTrack ? currentState.durationSec : 0.0);

                int64_t effQpc = QpcNow();
                double effPos = ResolveEffectiveTimelineLocked(title, artist, isPlaying, rawPos, rawDur, rawUpd, dur, effQpc);

                currentState.hasSession = true;
                currentState.title = std::move(title);
                currentState.artist = std::move(artist);
                currentState.albumTitle = !rawAlbum.empty() ? std::move(rawAlbum) : (sameTrack ? currentState.albumTitle : "");
                currentState.sourceAppId = std::move(appId);
                currentState.isPlaying = isPlaying;
                currentState.positionSec = effPos;
                currentState.durationSec = dur;
                currentState.positionUpdatedQpc = effQpc;
                if (!artBgra.empty()) {
                    currentState.artWidth = artW;
                    currentState.artHeight = artH;
                    currentState.artBgra = std::move(artBgra);
                } else if (!sameTrack) {
                    currentState.artWidth = currentState.artHeight = 0;
                    currentState.artBgra.clear();
                }
            }
            NotifyUi();
        } catch (...) {}
    }

    void RefreshStateAsync() {
        int64_t gen = ++refreshGen;
        std::thread([this, gen]() {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            RefreshStateSync(gen);
        }).detach();
    }
};

MediaControlService::~MediaControlService() {
    Shutdown();
}

void MediaControlService::InitializeAsync(HWND notifyHwnd, UINT notifyMsg) {
    if (_impl) return;
    _impl = new Impl();
    _impl->notifyHwnd = notifyHwnd;
    _impl->notifyMsg = notifyMsg;

    _impl->initThread = std::thread([this]() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        try {
            auto mgr = winrt_wmc::GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
            if (_impl->disposed) return;
            _impl->manager = mgr;
            _impl->managerToken = mgr.CurrentSessionChanged([this](auto const& sender, auto&&) {
                if (_impl->disposed) return;
                try {
                    _impl->AttachSession(sender.GetCurrentSession());
                    _impl->RefreshStateAsync();
                } catch (...) {}
            });
            _impl->AttachSession(mgr.GetCurrentSession());
            _impl->RefreshStateSync(++_impl->refreshGen);
        } catch (...) {}
    });
}

void MediaControlService::Shutdown() {
    if (!_impl) return;
    _impl->disposed = true;
    if (_impl->initThread.joinable()) _impl->initThread.join();
    if (_impl->manager) {
        try { _impl->manager.CurrentSessionChanged(_impl->managerToken); } catch (...) {}
    }
    _impl->AttachSession(nullptr);
    delete _impl;
    _impl = nullptr;
}

NotchMediaState MediaControlService::CurrentState() const {
    if (!_impl) return {};
    std::lock_guard<std::mutex> lk(_impl->stateMutex);
    return _impl->currentState;
}

void MediaControlService::TogglePlayPause() {
    if (!_impl) return;
    winrt_wmc::GlobalSystemMediaTransportControlsSession s{nullptr};
    {
        std::lock_guard<std::mutex> lk(_impl->sessionMutex);
        s = _impl->currentSession;
    }
    if (!s) return;
    std::thread([s]() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        try { s.TryTogglePlayPauseAsync().get(); } catch (...) {}
    }).detach();
}

void MediaControlService::Next() {
    if (!_impl) return;
    winrt_wmc::GlobalSystemMediaTransportControlsSession s{nullptr};
    {
        std::lock_guard<std::mutex> lk(_impl->sessionMutex);
        s = _impl->currentSession;
    }
    if (!s) return;
    std::thread([s]() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        try { s.TrySkipNextAsync().get(); } catch (...) {}
    }).detach();
}

void MediaControlService::Previous() {
    if (!_impl) return;
    winrt_wmc::GlobalSystemMediaTransportControlsSession s{nullptr};
    {
        std::lock_guard<std::mutex> lk(_impl->sessionMutex);
        s = _impl->currentSession;
    }
    if (!s) return;
    std::thread([s]() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        try { s.TrySkipPreviousAsync().get(); } catch (...) {}
    }).detach();
}

void MediaControlService::SeekSeconds(double sec) {
    if (!_impl) return;
    winrt_wmc::GlobalSystemMediaTransportControlsSession s{nullptr};
    {
        std::lock_guard<std::mutex> lk(_impl->sessionMutex);
        s = _impl->currentSession;
    }
    if (!s) return;

    double clamped = std::max(0.0, sec);
    {
        std::lock_guard<std::mutex> lk(_impl->stateMutex);
        if (!_impl->currentState.hasSession) return;
        ++_impl->refreshGen;
        if (_impl->currentState.durationSec > 0.0 && clamped > _impl->currentState.durationSec) {
            clamped = _impl->currentState.durationSec;
        }
        int64_t now = QpcNow();
        _impl->hasSeekAnchor = true;
        _impl->seekTrackSig = BuildTrackSig(_impl->currentState.title, _impl->currentState.artist);
        _impl->seekTitleNorm = LowerTrim(_impl->currentState.title);
        _impl->seekTargetSec = clamped;
        _impl->seekOriginalQpc = now;
        _impl->seekAnchorSetQpc = now;
        _impl->preSeekRawSec = _impl->lastRawPosSec;
        _impl->currentState.positionSec = clamped;
        _impl->currentState.positionUpdatedQpc = now;
    }
    _impl->NotifyUi();

    int64_t ticks = static_cast<int64_t>(clamped * 10000000.0);
    std::thread([s, ticks]() {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        try { s.TryChangePlaybackPositionAsync(ticks).get(); } catch (...) {}
    }).detach();
}

} // namespace pn
