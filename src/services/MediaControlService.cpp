#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wincodec.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

#include "services/MediaControlService.hpp"
#include "core/StringUtil.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <mutex>
#include <thread>

namespace winrt_wmc = winrt::Windows::Media::Control;
namespace winrt_streams = winrt::Windows::Storage::Streams;

namespace pn {

namespace {

struct ScopedMta {
    ScopedMta() { winrt::init_apartment(winrt::apartment_type::multi_threaded); }
    ~ScopedMta() { winrt::uninit_apartment(); }
    ScopedMta(const ScopedMta&) = delete;
    ScopedMta& operator=(const ScopedMta&) = delete;
};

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

std::string LowerTrim(std::string_view s) {
    return ToLowerAscii(TrimAscii(s));
}

std::string BuildTrackSig(std::string_view title, std::string_view artist) {
    return LowerTrim(title) + "|" + LowerTrim(artist);
}

uint64_t HashBytesFnv1a64(const std::vector<uint8_t>& data) {
    uint64_t h = 14695981039346656037ULL;
    for (uint8_t b : data) {
        h ^= static_cast<uint64_t>(b);
        h *= 1099511628211ULL;
    }
    return h;
}

bool ReadThumbnailBytes(const winrt_streams::IRandomAccessStreamReference& ref, std::vector<uint8_t>& outEncoded) {
    outEncoded.clear();
    if (!ref) return false;

    try {
        auto stream = ref.OpenReadAsync().get();
        if (!stream || stream.Size() == 0) return false;

        uint64_t sz = std::min<uint64_t>(stream.Size(), 4 * 1024 * 1024);
        winrt_streams::DataReader reader(stream);
        uint32_t loaded = reader.LoadAsync(static_cast<uint32_t>(sz)).get();
        if (loaded == 0) return false;

        outEncoded.resize(loaded);
        reader.ReadBytes(outEncoded);
        reader.Close();
        stream.Close();
        return true;
    } catch (...) {
        outEncoded.clear();
        return false;
    }
}

bool DecodeWicFromBytes(const std::vector<uint8_t>& encoded, int& outW, int& outH, std::vector<uint8_t>& outBgra) {
    outW = 0;
    outH = 0;
    outBgra.clear();
    if (encoded.empty()) return false;

    try {
        winrt::com_ptr<IWICImagingFactory> wic;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.put()))) || !wic) {
            return false;
        }

        winrt::com_ptr<IWICStream> wicStream;
        if (FAILED(wic->CreateStream(wicStream.put()))) return false;
        if (FAILED(wicStream->InitializeFromMemory(const_cast<BYTE*>(encoded.data()), static_cast<DWORD>(encoded.size())))) return false;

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
            double rate = (playbackRate >= 0.25 && playbackRate <= 4.0) ? playbackRate : 1.0;
            pos += elapsed * rate;
        }
    }
    if (pos < 0.0) pos = 0.0;
    if (durationSec > 0.0 && pos > durationSec) pos = durationSec;
    return pos;
}

struct MediaControlService::Impl : std::enable_shared_from_this<Impl> {
    HWND notifyHwnd = nullptr;
    UINT notifyMsg = 0;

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
    std::atomic<bool> pendingArtFetch{false};
    std::thread initThread;

    NotchMediaState currentState;
    uint64_t artVersionCounter = 0;
    uint64_t lastArtHash = 0;
    size_t lastArtSize = 0;
    int64_t lastPausedTimelineTicks = 0;

    // Seek resilience anchor
    bool hasSeekAnchor = false;
    std::string seekTrackSig;
    std::string seekTitleNorm;
    double seekTargetSec = 0.0;
    int64_t seekAnchorSetQpc = 0;
    double preSeekRawSec = 0.0;
    double lastRawPosSec = 0.0;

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
        if (currentSession && !disposed) {
            std::weak_ptr<Impl> weakSelf = shared_from_this();
            try {
                propsToken = currentSession.MediaPropertiesChanged([weakSelf](auto&&, auto&&) {
                    if (auto self = weakSelf.lock()) self->RefreshStateAsync(true);
                });
                playbackToken = currentSession.PlaybackInfoChanged([weakSelf](auto&&, auto&&) {
                    if (auto self = weakSelf.lock()) self->RefreshStateAsync(false);
                });
                timelineToken = currentSession.TimelinePropertiesChanged([weakSelf](auto&& s, auto&&) {
                    if (auto self = weakSelf.lock()) self->OnTimelineChanged(s);
                });
            } catch (...) {}
        }
    }

    double ResolveEffectiveTimelineLocked(
        const std::string& title,
        const std::string& artist,
        bool isPlaying,
        double playbackRate,
        double rawPos,
        double rawDur,
        double duration,
        int64_t& outUpdatedQpc) {
        int64_t nowQpc = QpcNow();
        lastRawPosSec = rawPos;
        outUpdatedQpc = nowQpc;

        if (!hasSeekAnchor) return rawPos;

        double sinceSeekSec = (nowQpc - seekAnchorSetQpc) / static_cast<double>(QpcFreq());
        bool sameTrack = BuildTrackSig(title, artist) == seekTrackSig ||
                         (!seekTitleNorm.empty() && LowerTrim(title) == seekTitleNorm);

        if (!sameTrack || sinceSeekSec > 35.0) {
            hasSeekAnchor = false;
            return rawPos;
        }

        double rate = (playbackRate >= 0.25 && playbackRate <= 4.0) ? playbackRate : 1.0;
        double anchorEst = seekTargetSec;
        if (isPlaying && seekAnchorSetQpc > 0) {
            double e = sinceSeekSec;
            if (e > 0.0 && e < 14400.0) anchorEst += e * rate;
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

    static double ExtractPlaybackRate(const winrt_wmc::GlobalSystemMediaTransportControlsSessionPlaybackInfo& playback) {
        if (!playback) return 1.0;
        try {
            if (auto pr = playback.PlaybackRate()) {
                double v = pr.Value();
                if (v >= 0.25 && v <= 4.0) return v;
            }
        } catch (...) {}
        return 1.0;
    }

    double CompensateTimelinePositionLocked(
        double basePos,
        double rawDur,
        int64_t lastUpdTicks,
        double ageSec,
        bool isPlaying,
        double rate,
        bool hadSession,
        bool prevPlaying) {
        if (!isPlaying) {
            if (lastUpdTicks > 0) lastPausedTimelineTicks = lastUpdTicks;
            return basePos;
        }
        bool canExtrapolate = (lastUpdTicks > 0) &&
                              (!hadSession || prevPlaying || lastUpdTicks > lastPausedTimelineTicks);
        if (canExtrapolate && ageSec > 0.0 && ageSec < 14400.0) {
            double compensated = basePos + ageSec * rate;
            if (rawDur > 0.0 && compensated > rawDur) compensated = rawDur;
            return compensated;
        }
        return basePos;
    }

    void OnTimelineChanged(const winrt_wmc::GlobalSystemMediaTransportControlsSession& sender) {
        if (disposed || !sender) return;
        try {
            auto tl = sender.GetTimelineProperties();
            if (!tl) return;
            double basePos = std::max(0.0, tl.Position().count() / 10000000.0);
            double rawDur = std::max(0.0, tl.EndTime().count() / 10000000.0);
            auto lastUpd = tl.LastUpdatedTime();
            int64_t lastUpdTicks = lastUpd.time_since_epoch().count();
            double ageSec = (lastUpdTicks > 0)
                ? std::chrono::duration<double>(winrt::clock::now() - lastUpd).count()
                : 0.0;

            bool hasPlaybackInfo = false;
            bool pbPlaying = false;
            double pbRate = 1.0;
            try {
                if (auto pb = sender.GetPlaybackInfo()) {
                    hasPlaybackInfo = true;
                    pbPlaying = pb.PlaybackStatus() == winrt_wmc::GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
                    pbRate = ExtractPlaybackRate(pb);
                }
            } catch (...) {}

            {
                std::lock_guard<std::mutex> lk(stateMutex);
                if (!currentState.hasSession) return;
                bool prevPlaying = currentState.isPlaying;
                if (hasPlaybackInfo) {
                    currentState.isPlaying = pbPlaying;
                    currentState.playbackRate = pbRate;
                }
                double rate = (currentState.playbackRate >= 0.25 && currentState.playbackRate <= 4.0)
                    ? currentState.playbackRate : 1.0;
                double rawPos = CompensateTimelinePositionLocked(
                    basePos, rawDur, lastUpdTicks, ageSec,
                    currentState.isPlaying, rate, true, prevPlaying);
                double dur = rawDur > 0.0 ? rawDur : currentState.durationSec;
                int64_t effQpc = QpcNow();
                double effPos = ResolveEffectiveTimelineLocked(
                    currentState.title, currentState.artist, currentState.isPlaying, rate,
                    rawPos, rawDur, dur, effQpc);
                currentState.positionSec = effPos;
                currentState.durationSec = dur;
                currentState.positionUpdatedQpc = effQpc;
            }
            NotifyUi();
        } catch (...) {}
    }

    void RefreshStateSync(int64_t myGen, bool fetchArt) {
        if (disposed) return;
        bool wantArt = fetchArt || pendingArtFetch.load();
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
                currentState.artVersion = ++artVersionCounter;
                lastArtHash = 0;
                lastArtSize = 0;
                lastPausedTimelineTicks = 0;
                pendingArtFetch.store(false);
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

            bool sameTrackNow = false;
            bool hasExistingArt = false;
            uint64_t prevHash = 0;
            size_t prevSize = 0;
            {
                std::lock_guard<std::mutex> lk(stateMutex);
                std::string candidateTitle = !rawTitle.empty() ? rawTitle : (currentState.hasSession ? currentState.title : "Media Aktif");
                std::string candidateArtist = !rawArtist.empty() ? rawArtist : (currentState.hasSession ? currentState.artist : "");
                sameTrackNow = currentState.hasSession &&
                               BuildTrackSig(candidateTitle, candidateArtist) == BuildTrackSig(currentState.title, currentState.artist);
                hasExistingArt = currentState.artBgra && !currentState.artBgra->empty();
                prevHash = lastArtHash;
                prevSize = lastArtSize;
            }
            if (!sameTrackNow || !hasExistingArt) {
                wantArt = true;
            }

            int artW = 0, artH = 0;
            std::vector<uint8_t> decodedArt;
            uint64_t newArtHash = 0;
            size_t newArtSize = 0;
            bool reusedSameArt = false;

            if (wantArt && props && props.Thumbnail()) {
                std::vector<uint8_t> encodedBytes;
                if (ReadThumbnailBytes(props.Thumbnail(), encodedBytes) && !encodedBytes.empty()) {
                    if (disposed || refreshGen.load() != myGen) return;
                    newArtHash = HashBytesFnv1a64(encodedBytes);
                    newArtSize = encodedBytes.size();
                    if (hasExistingArt && newArtHash == prevHash && newArtSize == prevSize) {
                        reusedSameArt = true;
                    } else {
                        DecodeWicFromBytes(encodedBytes, artW, artH, decodedArt);
                        if (disposed || refreshGen.load() != myGen) return;
                    }
                }
            }

            auto playback = session.GetPlaybackInfo();
            bool isPlaying = playback && playback.PlaybackStatus() == winrt_wmc::GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
            double playbackRate = ExtractPlaybackRate(playback);

            double basePos = 0.0, rawDur = 0.0;
            int64_t lastUpdTicks = 0;
            double ageSec = 0.0;
            try {
                auto tl = session.GetTimelineProperties();
                if (tl) {
                    basePos = std::max(0.0, tl.Position().count() / 10000000.0);
                    rawDur = std::max(0.0, tl.EndTime().count() / 10000000.0);
                    auto lastUpd = tl.LastUpdatedTime();
                    lastUpdTicks = lastUpd.time_since_epoch().count();
                    if (lastUpdTicks > 0) {
                        ageSec = std::chrono::duration<double>(winrt::clock::now() - lastUpd).count();
                    }
                }
            } catch (...) {}

            std::string appId = winrt::to_string(session.SourceAppUserModelId());

            bool scheduleDelayedArtRecheck = false;
            std::string recheckTrackSig;
            uint64_t recheckArtVer = 0;

            {
                std::lock_guard<std::mutex> lk(stateMutex);
                if (refreshGen.load() != myGen) return;

                bool hadSession = currentState.hasSession;
                bool prevPlaying = currentState.isPlaying;
                std::string title = !rawTitle.empty() ? rawTitle : (currentState.hasSession ? currentState.title : "Media Aktif");
                std::string artist = !rawArtist.empty() ? rawArtist : (currentState.hasSession ? currentState.artist : "");
                bool sameTrack = currentState.hasSession && BuildTrackSig(title, artist) == BuildTrackSig(currentState.title, currentState.artist);
                if (!sameTrack) {
                    lastPausedTimelineTicks = 0;
                }
                double rawPos = CompensateTimelinePositionLocked(
                    basePos, rawDur, lastUpdTicks, ageSec,
                    isPlaying, playbackRate, hadSession && sameTrack, prevPlaying);
                double dur = rawDur > 0.0 ? rawDur : (sameTrack ? currentState.durationSec : 0.0);

                int64_t effQpc = QpcNow();
                double effPos = ResolveEffectiveTimelineLocked(title, artist, isPlaying, playbackRate, rawPos, rawDur, dur, effQpc);

                currentState.hasSession = true;
                currentState.title = std::move(title);
                currentState.artist = std::move(artist);
                currentState.albumTitle = !rawAlbum.empty() ? std::move(rawAlbum) : (sameTrack ? currentState.albumTitle : "");
                currentState.sourceAppId = std::move(appId);
                currentState.isPlaying = isPlaying;
                currentState.playbackRate = playbackRate;
                currentState.positionSec = effPos;
                currentState.durationSec = dur;
                currentState.positionUpdatedQpc = effQpc;

                if (!decodedArt.empty()) {
                    currentState.artWidth = artW;
                    currentState.artHeight = artH;
                    currentState.artBgra = std::make_shared<std::vector<uint8_t>>(std::move(decodedArt));
                    currentState.artVersion = ++artVersionCounter;
                    lastArtHash = newArtHash;
                    lastArtSize = newArtSize;
                } else if (reusedSameArt) {
                    // Keep existing decoded bitmap; if track just changed, browser SMTC may still hold previous song's cover
                    if (!sameTrack) {
                        scheduleDelayedArtRecheck = true;
                        recheckTrackSig = BuildTrackSig(currentState.title, currentState.artist);
                        recheckArtVer = currentState.artVersion;
                    }
                } else if (!sameTrack) {
                    currentState.artWidth = 0;
                    currentState.artHeight = 0;
                    currentState.artBgra.reset();
                    currentState.artVersion = ++artVersionCounter;
                    lastArtHash = 0;
                    lastArtSize = 0;
                    scheduleDelayedArtRecheck = true;
                    recheckTrackSig = BuildTrackSig(currentState.title, currentState.artist);
                    recheckArtVer = currentState.artVersion;
                }

                if (wantArt && refreshGen.load() == myGen) {
                    pendingArtFetch.store(false);
                }
            }
            NotifyUi();

            if (scheduleDelayedArtRecheck && !disposed) {
                std::weak_ptr<Impl> weakSelf = shared_from_this();
                std::thread([weakSelf, recheckTrackSig, recheckArtVer]() {
                    for (int i = 0; i < 14; ++i) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(50));
                        auto self = weakSelf.lock();
                        if (!self || self->disposed) return;
                    }
                    auto self = weakSelf.lock();
                    if (!self || self->disposed) return;
                    bool stillStale = false;
                    {
                        std::lock_guard<std::mutex> lk(self->stateMutex);
                        stillStale = self->currentState.hasSession &&
                                     self->currentState.artVersion == recheckArtVer &&
                                     BuildTrackSig(self->currentState.title, self->currentState.artist) == recheckTrackSig;
                    }
                    if (stillStale) {
                        self->RefreshStateAsync(true);
                    }
                }).detach();
            }
        } catch (...) {}
    }

    void RefreshStateAsync(bool fetchArt) {
        if (disposed) return;
        if (fetchArt) pendingArtFetch.store(true);
        int64_t gen = ++refreshGen;
        std::weak_ptr<Impl> weakSelf = shared_from_this();
        std::thread([weakSelf, gen, fetchArt]() {
            ScopedMta mta;
            if (auto self = weakSelf.lock()) {
                self->RefreshStateSync(gen, fetchArt);
            }
        }).detach();
    }

    template <typename Fn>
    void RunSessionCommand(Fn&& fn) {
        winrt_wmc::GlobalSystemMediaTransportControlsSession s{nullptr};
        {
            std::lock_guard<std::mutex> lk(sessionMutex);
            s = currentSession;
        }
        if (!s) return;
        std::thread([s, fn = std::forward<Fn>(fn)]() mutable {
            ScopedMta mta;
            try { fn(s); } catch (...) {}
        }).detach();
    }
};

MediaControlService::~MediaControlService() {
    Shutdown();
}

void MediaControlService::InitializeAsync(HWND notifyHwnd, UINT notifyMsg) {
    if (_impl) return;
    _impl = std::make_shared<Impl>();
    _impl->notifyHwnd = notifyHwnd;
    _impl->notifyMsg = notifyMsg;

    std::weak_ptr<Impl> weakSelf = _impl;
    _impl->initThread = std::thread([weakSelf]() {
        ScopedMta mta;
        auto self = weakSelf.lock();
        if (!self || self->disposed) return;
        try {
            auto mgr = winrt_wmc::GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
            if (self->disposed) return;
            self->manager = mgr;
            self->managerToken = mgr.CurrentSessionChanged([weakSelf](auto const& sender, auto&&) {
                auto locked = weakSelf.lock();
                if (!locked || locked->disposed) return;
                try {
                    locked->AttachSession(sender.GetCurrentSession());
                    locked->RefreshStateAsync(true);
                } catch (...) {}
            });
            self->AttachSession(mgr.GetCurrentSession());
            self->RefreshStateSync(++self->refreshGen, true);
        } catch (...) {}
    });
}

void MediaControlService::Shutdown() {
    if (!_impl) return;
    auto impl = _impl;
    impl->disposed = true;
    if (impl->initThread.joinable()) impl->initThread.join();
    if (impl->manager) {
        try { impl->manager.CurrentSessionChanged(impl->managerToken); } catch (...) {}
        impl->manager = nullptr;
    }
    impl->AttachSession(nullptr);
    _impl.reset();
}

NotchMediaState MediaControlService::CurrentState() const {
    if (!_impl) return {};
    std::lock_guard<std::mutex> lk(_impl->stateMutex);
    return _impl->currentState;
}

void MediaControlService::TogglePlayPause() {
    if (!_impl) return;
    _impl->RunSessionCommand([](const auto& s) { s.TryTogglePlayPauseAsync().get(); });
}

void MediaControlService::Next() {
    if (!_impl) return;
    _impl->RunSessionCommand([](const auto& s) { s.TrySkipNextAsync().get(); });
}

void MediaControlService::Previous() {
    if (!_impl) return;
    _impl->RunSessionCommand([](const auto& s) { s.TrySkipPreviousAsync().get(); });
}

void MediaControlService::SeekSeconds(double sec) {
    if (!_impl) return;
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
        _impl->seekAnchorSetQpc = now;
        _impl->preSeekRawSec = _impl->lastRawPosSec;
        _impl->currentState.positionSec = clamped;
        _impl->currentState.positionUpdatedQpc = now;
    }
    _impl->NotifyUi();

    int64_t ticks = static_cast<int64_t>(clamped * 10000000.0);
    _impl->RunSessionCommand([ticks](const auto& s) { s.TryChangePlaybackPositionAsync(ticks).get(); });
}

} // namespace pn
