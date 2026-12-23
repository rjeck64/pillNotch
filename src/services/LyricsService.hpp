#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>

namespace pn {

struct LyricLine {
    double timestampSec = 0.0;
    std::string text;
};

struct LyricsResult {
    std::string trackKey;
    std::string source;
    std::string sourceUrl;
    std::string sourceDetail;
    bool isSynced = false;
    bool notFound = false;
    bool isLoading = false;
    double durationDiffSec = 999.0;
    std::vector<LyricLine> lines;
};

class LyricsService {
public:
    LyricsService() = default;
    ~LyricsService();

    LyricsService(const LyricsService&) = delete;
    LyricsService& operator=(const LyricsService&) = delete;

    void Initialize(HWND notifyHwnd, UINT notifyMsg);
    void Shutdown();

    void RequestLyrics(const std::string& title,
                       const std::string& artist,
                       const std::string& album,
                       double durationSec,
                       bool includeAsianSources,
                       bool forceRefresh = false);

    void Clear();
    LyricsResult CurrentResult() const;

    static int FindActiveLineIndex(const std::vector<LyricLine>& lines, double positionSec);
    static std::string BuildTrackKey(const std::string& title, const std::string& artist);

private:
    struct TrackQuery {
        std::string title;
        std::string artist;
        std::string combined;
    };

    static LyricsResult FetchBestLyrics(
        const std::string& rawTitle,
        const std::string& rawArtist,
        const std::string& rawAlbum,
        double durationSec,
        bool includeAsianSources,
        const std::atomic<uint64_t>& activeGen,
        uint64_t myGen);

    static std::vector<TrackQuery> BuildQueries(const std::string& rawTitle, const std::string& rawArtist);
    static std::string CleanTitle(const std::string& raw);
    static bool TrySplitArtistTitle(const std::string& cleanTitle, std::string& outArtist, std::string& outTitle);

    static bool EvaluateQueryMatch(
        const TrackQuery& q,
        const std::string& candTitle,
        const std::string& candArtist,
        double candDurationSec,
        double targetDurationSec,
        bool isSynced,
        double& outScore);

    static bool IsScriptCompatible(
        const std::string& rawTitle,
        const std::string& rawArtist,
        const std::vector<LyricLine>& lines);

    static std::vector<LyricLine> ParseLrc(const std::string& rawLrc);
    static std::vector<LyricLine> ParseTtml(const std::string& rawTtml, double& outDurSec);
    static std::vector<LyricLine> ParsePlainText(const std::string& plain);
    static bool HasMeaningfulLines(const std::vector<LyricLine>& lines);

    static bool HttpGet(HINTERNET hSession, const std::string& url, const std::string& extraHeaders, std::string& outBody,
                        const std::atomic<uint64_t>& activeGen, uint64_t myGen);
    static bool HttpPostForm(HINTERNET hSession, const std::string& url, const std::string& formBody, const std::string& extraHeaders,
                             std::string& outBody, const std::atomic<uint64_t>& activeGen, uint64_t myGen);

    static bool TryFetchBetterLyrics(HINTERNET hSession, const std::string& rawTitle, const std::string& rawArtist, const std::string& rawAlbum,
                                     const std::vector<TrackQuery>& queries, double durationSec,
                                     const std::atomic<uint64_t>& activeGen, uint64_t myGen, LyricsResult& outRes);
    static bool TryFetchLrcLib(HINTERNET hSession, const std::string& rawTitle, const std::string& rawArtist, const std::string& rawAlbum,
                               const std::vector<TrackQuery>& queries, double durationSec,
                               const std::atomic<uint64_t>& activeGen, uint64_t myGen, LyricsResult& outRes);
    static bool TryFetchSimpMusic(HINTERNET hSession, const std::string& rawTitle, const std::string& rawArtist,
                                  const std::vector<TrackQuery>& queries, double durationSec,
                                  const std::atomic<uint64_t>& activeGen, uint64_t myGen, LyricsResult& outRes);
    static bool TryFetchMegalobiz(HINTERNET hSession, const std::string& rawTitle, const std::string& rawArtist,
                                  const std::vector<TrackQuery>& queries, double durationSec,
                                  const std::atomic<uint64_t>& activeGen, uint64_t myGen, LyricsResult& outRes);
    static bool TryFetchQQMusic(HINTERNET hSession, const std::string& rawTitle, const std::string& rawArtist,
                                const std::vector<TrackQuery>& queries, double durationSec,
                                const std::atomic<uint64_t>& activeGen, uint64_t myGen, LyricsResult& outRes);
    static bool TryFetchKuGou(HINTERNET hSession, const std::string& rawTitle, const std::string& rawArtist,
                              const std::vector<TrackQuery>& queries, double durationSec,
                              const std::atomic<uint64_t>& activeGen, uint64_t myGen, LyricsResult& outRes);
    static bool TryFetchNetEase(HINTERNET hSession, const std::string& rawTitle, const std::string& rawArtist,
                                const std::vector<TrackQuery>& queries, double durationSec,
                                const std::atomic<uint64_t>& activeGen, uint64_t myGen, LyricsResult& outRes);
    static bool TryFetchLyrist(HINTERNET hSession, const std::string& rawTitle, const std::string& rawArtist,
                               const std::vector<TrackQuery>& queries,
                               const std::atomic<uint64_t>& activeGen, uint64_t myGen, LyricsResult& outRes);
    static bool TryFetchLyricsOvh(HINTERNET hSession, const std::string& rawTitle, const std::string& rawArtist,
                                  const std::vector<TrackQuery>& queries,
                                  const std::atomic<uint64_t>& activeGen, uint64_t myGen, LyricsResult& outRes);

    struct SharedState;
    std::shared_ptr<SharedState> _state;
};

} // namespace pn
