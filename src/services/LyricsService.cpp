#include "services/LyricsService.hpp"
#include "core/JsonLite.hpp"

#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <unordered_set>

namespace pn {

namespace {

std::string TrimCopy(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && (static_cast<unsigned char>(s[start]) <= ' ')) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && (static_cast<unsigned char>(s[end - 1]) <= ' ')) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool ContainsInsensitive(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) return true;
    std::string h = ToLowerAscii(haystack);
    std::string n = ToLowerAscii(needle);
    return h.find(n) != std::string::npos;
}

std::string UrlEncode(const std::string& value) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(value.size() * 3 / 2 + 8);
    for (unsigned char c : value) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[(c >> 4) & 0x0F]);
            out.push_back(hex[c & 0x0F]);
        }
    }
    return out;
}

std::string Base64Decode(const std::string& input) {
    static const int T[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    std::string out;
    int val = 0, valb = -8;
    for (unsigned char c : input) {
        if (T[c] == -1) continue;
        val = (val << 6) + T[c];
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<char>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

bool IsHanziCodepoint(wchar_t c) {
    return (c >= 0x4E00 && c <= 0x9FFF) ||
           (c >= 0x3400 && c <= 0x4DBF) ||
           (c >= 0xF900 && c <= 0xFAFF);
}

bool IsAsianCodepoint(wchar_t c) {
    return IsHanziCodepoint(c) ||
           (c >= 0x3040 && c <= 0x30FF) ||
           (c >= 0xAC00 && c <= 0xD7AF);
}

bool ContainsAsianScript(const std::string& utf8) {
    std::wstring w = Utf8ToWide(utf8);
    for (wchar_t c : w) {
        if (IsAsianCodepoint(c)) return true;
    }
    return false;
}

std::string StripPipeSuffix(const std::string& raw) {
    size_t pos = raw.find('|');
    if (pos != std::string::npos) {
        return raw.substr(0, pos);
    }
    return raw;
}

std::string StripBracketNoise(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    size_t i = 0;
    while (i < raw.size()) {
        if (raw[i] == '(' || raw[i] == '[') {
            char close = (raw[i] == '(') ? ')' : ']';
            size_t end = raw.find(close, i + 1);
            if (end != std::string::npos) {
                std::string inner = ToLowerAscii(raw.substr(i + 1, end - i - 1));
                static const char* kNoise[] = {
                    "official", "lyric", "lyrics", "video", "audio", "mv",
                    "hd", "4k", "remaster", "live", "version", "explicit", "visualizer"
                };
                bool noise = false;
                for (const char* kw : kNoise) {
                    if (inner.find(kw) != std::string::npos) {
                        noise = true;
                        break;
                    }
                }
                if (noise) {
                    i = end + 1;
                    continue;
                }
            }
        }
        out.push_back(raw[i]);
        ++i;
    }
    return out;
}

std::string StripFeaturingAndTopic(const std::string& s, bool stripTopic) {
    std::string work = s;
    if (stripTopic) {
        std::string low = ToLowerAscii(work);
        const char* topicTag = " - topic";
        size_t pos = low.find(topicTag);
        if (pos != std::string::npos) {
            work.erase(pos, 8);
        }
    }
    std::string low = ToLowerAscii(work);
    const char* featKeys[] = { " feat.", " feat ", " ft.", " ft ", " featuring ", " with ", " x " };
    for (const char* fk : featKeys) {
        size_t pos = low.find(fk);
        if (pos != std::string::npos) {
            work = work.substr(0, pos);
            low = ToLowerAscii(work);
        }
    }
    return TrimCopy(work);
}

std::vector<std::string> NormalizeToTokens(const std::string& text) {
    std::wstring w = Utf8ToWide(text);
    std::wstring cur;
    std::vector<std::string> tokens;
    auto flushToken = [&]() {
        if (!cur.empty()) {
            tokens.push_back(WideToUtf8(cur));
            cur.clear();
        }
    };

    for (wchar_t ch : w) {
        if (IsAsianCodepoint(ch)) {
            flushToken();
            std::wstring single(1, ch);
            tokens.push_back(WideToUtf8(single));
        } else if ((ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9')) {
            cur.push_back(ch);
        } else if (ch >= L'A' && ch <= L'Z') {
            cur.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
        } else if (iswalnum(ch)) {
            cur.push_back(towlower(ch));
        } else {
            flushToken();
        }
    }
    flushToken();
    return tokens;
}

std::string JoinTokens(const std::vector<std::string>& toks) {
    std::string s;
    for (size_t i = 0; i < toks.size(); ++i) {
        if (i > 0) s.push_back(' ');
        s += toks[i];
    }
    return s;
}

double ComputePhraseSimilarity(const std::string& qNorm, const std::vector<std::string>& qTokens,
                               const std::string& cNorm, const std::vector<std::string>& cTokens) {
    if (qTokens.empty() || cTokens.empty()) return 0.0;
    if (qNorm == cNorm) return 1.0;

    std::unordered_set<std::string> qSet(qTokens.begin(), qTokens.end());
    std::unordered_set<std::string> cSet(cTokens.begin(), cTokens.end());

    int qMatch = 0;
    for (const auto& t : qSet) {
        if (cSet.contains(t)) ++qMatch;
    }
    int cMatch = 0;
    for (const auto& t : cSet) {
        if (qSet.contains(t)) ++cMatch;
    }

    double recall = static_cast<double>(qMatch) / static_cast<double>(qSet.size());
    double precision = static_cast<double>(cMatch) / static_cast<double>(cSet.size());
    double score = (2.0 * recall * precision) / std::max(0.001, recall + precision);

    if (cNorm.find(qNorm) != std::string::npos || qNorm.find(cNorm) != std::string::npos) {
        score = std::max(score, 0.85 * std::min(recall, 1.0));
    }
    return score;
}

double ComputeArtistSimilarity(const std::string& qNorm, const std::vector<std::string>& qTokens,
                               const std::string& cNorm, const std::vector<std::string>& cTokens) {
    double sim = ComputePhraseSimilarity(qNorm, qTokens, cNorm, cTokens);
    if (!qNorm.empty() && !cNorm.empty() &&
        (cNorm.find(qNorm) != std::string::npos || qNorm.find(cNorm) != std::string::npos)) {
        sim = std::max(sim, 0.82);
    }
    return sim;
}

bool StartsWithInsensitive(const std::string& s, const char* prefix) {
    size_t plen = std::strlen(prefix);
    if (s.size() < plen) return false;
    for (size_t i = 0; i < plen; ++i) {
        char a = s[i];
        char b = prefix[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

bool IsMetadataCreditLine(const std::string& text) {
    std::string t = TrimCopy(text);
    if (t.empty()) return false;
    static const char* kPrefixes[] = {
        "\xE4\xBD\x9C\xE8\xAF\x8D", // 作词
        "\xE8\xAF\x8D\xEF\xBC\x9A", // 词：
        "\xE8\xAF\x8D:",             // 词:
        "\xE4\xBD\x9C\xE6\x9B\xB2", // 作曲
        "\xE6\x9B\xB2\xEF\xBC\x9A", // 曲：
        "\xE6\x9B\xB2:",             // 曲:
        "\xE7\xBC\x96\xE6\x9B\xB2", // 编曲
        "\xE5\x88\xB6\xE4\xBD\x9C", // 制作
        "\xE6\xB7\xB7\xE9\x9F\xB3", // 混音
        "\xE6\xAF\x8D\xE5\xB8\xA6", // 母带
        "\xE7\xBF\xBB\xE8\xAF\x91", // 翻译
        "\xE7\x9B\x91\xE5\x88\xB6", // 监制
        "\xE7\xBB\x9F\xE7\xAD\xB9", // 统筹
        "\xE5\x87\xBA\xE5\x93\x81", // 出品
        "[ti:", "[ar:", "[al:", "[by:", "lrc by"
    };
    for (const char* p : kPrefixes) {
        if (StartsWithInsensitive(t, p)) return true;
    }
    return false;
}

bool IsInstrumentalPlaceholderLine(const std::string& text) {
    std::string t = TrimCopy(text);
    if (t.empty()) return false;
    std::string low = ToLowerAscii(t);
    return t.find("\xE7\xBA\xAF\xE9\x9F\xB3\xE4\xB9\x90") != std::string::npos ||
           t.find("\xE6\xB2\xA1\xE6\x9C\x89\xE5\xA1\xAB\xE8\xAF\x8D") != std::string::npos ||
           low == "instrumental" ||
           low == "[instrumental]" ||
           low.find("no lyrics") != std::string::npos;
}

bool HttpRequestImpl(const std::wstring& method, const std::string& url,
                     const std::string& formBody, const std::string& extraHeaders,
                     std::string& outBody, const std::atomic<uint64_t>& activeGen, uint64_t myGen) {
    outBody.clear();
    if (activeGen.load() != myGen) return false;

    std::wstring wUrl = Utf8ToWide(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.dwSchemeLength = static_cast<DWORD>(-1);
    uc.dwHostNameLength = static_cast<DWORD>(-1);
    uc.dwUrlPathLength = static_cast<DWORD>(-1);
    uc.dwExtraInfoLength = static_cast<DWORD>(-1);

    if (!WinHttpCrackUrl(wUrl.c_str(), static_cast<DWORD>(wUrl.size()), 0, &uc)) {
        return false;
    }

    std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring path;
    if (uc.dwUrlPathLength > 0) path.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.dwExtraInfoLength > 0) path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    if (path.empty()) path = L"/";

    HINTERNET hSession = WinHttpOpen(L"PillNotch/1.0 (https://github.com/pillnotch)",
                                     WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;

    WinHttpSetTimeouts(hSession, 4500, 5000, 6000, 7500);
    DWORD decomp = WINHTTP_DECOMPRESSION_FLAG_ALL;
    WinHttpSetOption(hSession, WINHTTP_OPTION_DECOMPRESSION, &decomp, sizeof(decomp));

    bool ok = false;
    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), uc.nPort, 0);
    if (hConnect) {
        DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET hReq = WinHttpOpenRequest(hConnect, method.c_str(), path.c_str(),
                                            nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (hReq) {
            std::wstring wHeaders = Utf8ToWide(extraHeaders);
            if (!wHeaders.empty()) {
                WinHttpAddRequestHeaders(hReq, wHeaders.c_str(), static_cast<DWORD>(wHeaders.size()),
                                         WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
            }

            const void* bodyPtr = formBody.empty() ? WINHTTP_NO_REQUEST_DATA : formBody.data();
            DWORD bodyLen = static_cast<DWORD>(formBody.size());

            if (activeGen.load() == myGen &&
                WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                   const_cast<void*>(bodyPtr), bodyLen, bodyLen, 0) &&
                WinHttpReceiveResponse(hReq, nullptr)) {
                DWORD status = 0;
                DWORD sz = sizeof(status);
                WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);

                if (status >= 200 && status < 300) {
                    DWORD avail = 0;
                    char buf[8192];
                    while (activeGen.load() == myGen && WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                        DWORD toRead = std::min<DWORD>(avail, sizeof(buf));
                        DWORD read = 0;
                        if (!WinHttpReadData(hReq, buf, toRead, &read) || read == 0) break;
                        outBody.append(buf, read);
                        if (outBody.size() > 1024 * 1024) break; // guard 1 MB cap
                    }
                    ok = (activeGen.load() == myGen) && !outBody.empty();
                }
            }
            WinHttpCloseHandle(hReq);
        }
        WinHttpCloseHandle(hConnect);
    }
    WinHttpCloseHandle(hSession);
    return ok;
}

} // namespace

LyricsService::~LyricsService() {
    Shutdown();
}

void LyricsService::Initialize(HWND notifyHwnd, UINT notifyMsg) {
    _notifyHwnd = notifyHwnd;
    _notifyMsg = notifyMsg;
    _shuttingDown.store(false);
}

void LyricsService::Shutdown() {
    _shuttingDown.store(true);
    _requestGen.fetch_add(1);
    if (_activeWorker.joinable()) {
        _activeWorker.join();
    }
}

std::string LyricsService::BuildTrackKey(const std::string& title, const std::string& artist) {
    return TrimCopy(title) + "|" + TrimCopy(artist);
}

void LyricsService::Clear() {
    _requestGen.fetch_add(1);
    {
        std::lock_guard lock(_mutex);
        _current = {};
    }
    if (_notifyHwnd && _notifyMsg) {
        PostMessageW(_notifyHwnd, _notifyMsg, 0, 0);
    }
}

LyricsResult LyricsService::CurrentResult() const {
    std::lock_guard lock(_mutex);
    return _current;
}

void LyricsService::RequestLyrics(const std::string& title,
                                  const std::string& artist,
                                  const std::string& album,
                                  double durationSec,
                                  bool includeAsianSources,
                                  bool forceRefresh) {
    std::string trimmedTitle = TrimCopy(title);
    if (trimmedTitle.empty() || trimmedTitle == "Tidak ada media") {
        Clear();
        return;
    }

    std::string key = BuildTrackKey(trimmedTitle, artist);

    {
        std::lock_guard lock(_mutex);
        if (forceRefresh) {
            std::erase_if(_cache, [&](const LyricsResult& r) { return r.trackKey == key; });
        } else {
            if (_current.trackKey == key && (_current.isLoading || !_current.lines.empty() || _current.notFound)) {
                return;
            }
            for (const auto& cached : _cache) {
                if (cached.trackKey == key) {
                    _current = cached;
                    if (_notifyHwnd && _notifyMsg) {
                        PostMessageW(_notifyHwnd, _notifyMsg, 0, 0);
                    }
                    return;
                }
            }
        }
        _current = {};
        _current.trackKey = key;
        _current.isLoading = true;
    }

    if (_notifyHwnd && _notifyMsg) {
        PostMessageW(_notifyHwnd, _notifyMsg, 0, 0);
    }

    uint64_t myGen = _requestGen.fetch_add(1) + 1;
    if (_activeWorker.joinable()) {
        _activeWorker.join();
    }

    _activeWorker = std::jthread([this, trimmedTitle, artist, album, durationSec, includeAsianSources, key, myGen]() {
        LyricsResult res = FetchBestLyrics(trimmedTitle, artist, album, durationSec, includeAsianSources, _requestGen, myGen);
        res.trackKey = key;
        res.isLoading = false;

        if (_shuttingDown.load() || _requestGen.load() != myGen) {
            return;
        }

        {
            std::lock_guard lock(_mutex);
            if (_requestGen.load() != myGen) return;
            _current = res;
            if (!res.lines.empty() || res.notFound) {
                if (_cache.size() >= 8) _cache.erase(_cache.begin());
                _cache.push_back(res);
            }
        }

        if (_notifyHwnd && _notifyMsg && !_shuttingDown.load()) {
            PostMessageW(_notifyHwnd, _notifyMsg, 0, 0);
        }
    });
}

int LyricsService::FindActiveLineIndex(const std::vector<LyricLine>& lines, double positionSec) {
    if (lines.empty()) return -1;
    double target = positionSec + 0.15;
    int best = -1;
    for (int i = 0; i < static_cast<int>(lines.size()); ++i) {
        if (lines[i].timestampSec <= target) {
            best = i;
        } else {
            break;
        }
    }
    return best;
}

std::string LyricsService::CleanTitle(const std::string& raw) {
    std::string s = StripPipeSuffix(raw);
    s = StripBracketNoise(s);
    // Strip leading "01. " / "01 - "
    size_t i = 0;
    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
    if (i >= 1 && i <= 2) {
        size_t j = i;
        while (j < s.size() && s[j] == ' ') ++j;
        if (j < s.size() && (s[j] == '.' || s[j] == '-')) {
            ++j;
            while (j < s.size() && s[j] == ' ') ++j;
            s = s.substr(j);
        }
    }
    std::string collapsed;
    bool prevSpace = false;
    for (char c : s) {
        if (static_cast<unsigned char>(c) <= ' ') {
            if (!prevSpace) { collapsed.push_back(' '); prevSpace = true; }
        } else {
            collapsed.push_back(c);
            prevSpace = false;
        }
    }
    while (!collapsed.empty() && (collapsed.front() == ' ' || collapsed.front() == '-' || collapsed.front() == '|')) {
        collapsed.erase(collapsed.begin());
    }
    while (!collapsed.empty() && (collapsed.back() == ' ' || collapsed.back() == '-' || collapsed.back() == '|')) {
        collapsed.pop_back();
    }
    return collapsed;
}

bool LyricsService::TrySplitArtistTitle(const std::string& cleanTitle, std::string& outArtist, std::string& outTitle) {
    static const char* kSeps[] = { " - ", " \xE2\x80\x93 ", " \xE2\x80\x94 " };
    for (const char* sep : kSeps) {
        size_t idx = cleanTitle.find(sep);
        if (idx != std::string::npos && idx > 0 && idx < cleanTitle.size() - std::strlen(sep)) {
            outArtist = TrimCopy(cleanTitle.substr(0, idx));
            outTitle = TrimCopy(cleanTitle.substr(idx + std::strlen(sep)));
            if (!outArtist.empty() && !outTitle.empty()) {
                return true;
            }
        }
    }
    return false;
}

std::vector<LyricsService::TrackQuery> LyricsService::BuildQueries(const std::string& rawTitle, const std::string& rawArtist) {
    std::vector<TrackQuery> result;
    std::unordered_set<std::string> seen;

    auto addCand = [&](const std::string& a, const std::string& t) {
        std::string ct = TrimCopy(t);
        std::string ca = TrimCopy(a);
        if (ct.empty()) return;
        std::string key = ToLowerAscii(ca) + "|" + ToLowerAscii(ct);
        if (seen.insert(key).second) {
            result.push_back({ ct, ca, ca.empty() ? ct : (ca + " " + ct) });
        }
    };

    std::string cleanTitle = CleanTitle(rawTitle);
    std::string cleanArtist = StripFeaturingAndTopic(TrimCopy(rawArtist), true);
    std::string splitArtist, splitTitle;
    bool splitMatched = TrySplitArtistTitle(cleanTitle, splitArtist, splitTitle);

    if (splitMatched) {
        if (cleanArtist.empty() || !ContainsInsensitive(cleanArtist, splitArtist)) {
            addCand(splitArtist, splitTitle);
            addCand(cleanArtist, cleanTitle);
        } else {
            addCand(cleanArtist, splitTitle);
            addCand(splitArtist, splitTitle);
            addCand(cleanArtist, cleanTitle);
        }
    } else {
        addCand(cleanArtist, cleanTitle);
    }

    std::string noFeat = StripFeaturingAndTopic(splitMatched ? splitTitle : cleanTitle, false);
    std::string effArtist = (splitMatched && cleanArtist.empty()) ? splitArtist : cleanArtist;
    if (!noFeat.empty()) {
        addCand(splitMatched ? splitArtist : effArtist, noFeat);
    }
    if (splitMatched) {
        addCand("", splitArtist + " " + splitTitle);
    } else if (!noFeat.empty() && !cleanArtist.empty()) {
        addCand("", noFeat);
    }
    return result;
}

bool LyricsService::EvaluateQueryMatch(const TrackQuery& q, const std::string& candTitle, const std::string& candArtist,
                                       double candDurationSec, double targetDurationSec, bool isSynced, double& outScore) {
    outScore = 0.0;
    auto qTok = NormalizeToTokens(CleanTitle(q.title));
    auto cTok = NormalizeToTokens(CleanTitle(candTitle));
    if (qTok.empty() || cTok.empty()) return false;

    std::string qNorm = JoinTokens(qTok);
    std::string cNorm = JoinTokens(cTok);
    double titleSim = ComputePhraseSimilarity(qNorm, qTok, cNorm, cTok);

    if (TrimCopy(q.artist).empty() && !TrimCopy(candArtist).empty()) {
        auto cComb = NormalizeToTokens(CleanTitle(candArtist) + " " + CleanTitle(candTitle));
        if (!cComb.empty()) {
            titleSim = std::max(titleSim, ComputePhraseSimilarity(qNorm, qTok, JoinTokens(cComb), cComb));
        }
    }

    if (titleSim < 0.62) return false;

    double durationDiff = 0.0;
    bool bothHaveDur = (targetDurationSec > 10.0 && candDurationSec > 10.0);
    if (bothHaveDur) {
        durationDiff = std::abs(targetDurationSec - candDurationSec);
        if (durationDiff > 25.0) return false;
    }

    double artistSim = -1.0;
    if (!TrimCopy(q.artist).empty()) {
        auto qArt = NormalizeToTokens(StripFeaturingAndTopic(q.artist, true));
        auto cArt = NormalizeToTokens(StripFeaturingAndTopic(candArtist, true));
        if (!qArt.empty() && !cArt.empty()) {
            artistSim = ComputeArtistSimilarity(JoinTokens(qArt), qArt, JoinTokens(cArt), cArt);
            if (artistSim < 0.45) {
                if (qTok.size() <= 1) return false;
                bool tightYt = (titleSim >= 0.90 && bothHaveDur && durationDiff <= 4.5);
                if (!tightYt) return false;
            }
        } else if (!qArt.empty() && cArt.empty()) {
            bool strongTitle = (titleSim >= 0.85 && (!bothHaveDur || durationDiff <= 8.0));
            if (!strongTitle) return false;
        }
    } else {
        if (titleSim < 0.82) return false;
        if (bothHaveDur && durationDiff > 10.0) return false;
    }

    outScore = (titleSim * 100.0) + (artistSim >= 0.0 ? artistSim * 60.0 : 15.0) + (isSynced ? 25.0 : 0.0);
    if (bothHaveDur) {
        if (durationDiff <= 2.5) outScore += 45.0;
        else if (durationDiff <= 6.0) outScore += 25.0;
        else if (durationDiff <= 15.0) outScore += 5.0;
        else outScore -= 25.0;
    }
    return true;
}

bool LyricsService::IsScriptCompatible(const std::string& rawTitle, const std::string& rawArtist, const std::vector<LyricLine>& lines) {
    if (lines.empty()) return false;
    if (ContainsAsianScript(rawTitle) || ContainsAsianScript(rawArtist)) return true;

    int hanzi = 0;
    int totalLetters = 0;
    for (const auto& line : lines) {
        std::wstring w = Utf8ToWide(line.text);
        for (wchar_t c : w) {
            if (iswalpha(c) || IsHanziCodepoint(c)) {
                ++totalLetters;
                if (IsHanziCodepoint(c)) ++hanzi;
            }
        }
    }
    if (totalLetters == 0) return false;
    if (hanzi >= 4) return false;
    if (static_cast<double>(hanzi) / static_cast<double>(totalLetters) > 0.10) return false;
    return true;
}

bool LyricsService::HasMeaningfulLines(const std::vector<LyricLine>& lines) {
    int count = 0;
    for (const auto& l : lines) {
        std::string t = TrimCopy(l.text);
        if (!t.empty() && !IsMetadataCreditLine(t) && !IsInstrumentalPlaceholderLine(t)) {
            if (++count >= 3) return true;
        }
    }
    return false;
}

std::vector<LyricLine> LyricsService::ParseLrc(const std::string& rawLrc) {
    std::vector<LyricLine> entries;
    if (TrimCopy(rawLrc).empty()) return entries;

    double offsetMs = 0.0;
    std::string lowAll = ToLowerAscii(rawLrc);
    size_t offPos = lowAll.find("[offset:");
    if (offPos != std::string::npos) {
        size_t closePos = lowAll.find(']', offPos + 8);
        if (closePos != std::string::npos) {
            try {
                offsetMs = std::stod(lowAll.substr(offPos + 8, closePos - offPos - 8));
            } catch (...) {}
        }
    }

    std::istringstream iss(rawLrc);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();

        std::vector<double> stampsMs;
        std::string text;
        size_t pos = 0;
        while (pos < line.size()) {
            if (line[pos] == '[') {
                size_t close = line.find(']', pos + 1);
                if (close != std::string::npos) {
                    std::string tag = line.substr(pos + 1, close - pos - 1);
                    int p1 = 0, p2 = 0, p3 = 0;
                    int frac = 0;
                    int fracDigits = 0;
                    bool parsed = false;

                    // Parse [hh:mm:ss(.fff)] or [mm:ss(.ff)]
                    size_t c1 = tag.find(':');
                    if (c1 != std::string::npos && c1 > 0) {
                        size_t c2 = tag.find(':', c1 + 1);
                        try {
                            if (c2 != std::string::npos) {
                                p1 = std::stoi(tag.substr(0, c1));
                                p2 = std::stoi(tag.substr(c1 + 1, c2 - c1 - 1));
                                std::string secPart = tag.substr(c2 + 1);
                                size_t dot = secPart.find_first_of(".:");
                                if (dot != std::string::npos) {
                                    p3 = std::stoi(secPart.substr(0, dot));
                                    std::string fs = secPart.substr(dot + 1);
                                    if (fs.size() > 3) fs.resize(3);
                                    fracDigits = static_cast<int>(fs.size());
                                    frac = fs.empty() ? 0 : std::stoi(fs);
                                } else {
                                    p3 = std::stoi(secPart);
                                }
                                parsed = true;
                            } else {
                                p2 = std::stoi(tag.substr(0, c1));
                                std::string secPart = tag.substr(c1 + 1);
                                size_t dot = secPart.find_first_of(".:");
                                if (dot != std::string::npos) {
                                    p3 = std::stoi(secPart.substr(0, dot));
                                    std::string fs = secPart.substr(dot + 1);
                                    if (fs.size() > 3) fs.resize(3);
                                    fracDigits = static_cast<int>(fs.size());
                                    frac = fs.empty() ? 0 : std::stoi(fs);
                                } else {
                                    p3 = std::stoi(secPart);
                                }
                                parsed = true;
                            }
                        } catch (...) {
                            parsed = false;
                        }
                    }

                    if (parsed) {
                        int ms = 0;
                        if (fracDigits == 1) ms = frac * 100;
                        else if (fracDigits == 2) ms = frac * 10;
                        else if (fracDigits >= 3) ms = frac;
                        double totalMs = ((p1 * 3600.0) + (p2 * 60.0) + p3) * 1000.0 + ms - offsetMs;
                        if (totalMs < 0.0) totalMs = 0.0;
                        stampsMs.push_back(totalMs);
                        pos = close + 1;
                        continue;
                    }
                }
            }
            text += line.substr(pos);
            break;
        }

        if (stampsMs.empty()) continue;

        // Remove inline enhanced <mm:ss.xx> tags
        std::string clean;
        clean.reserve(text.size());
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '<') {
                size_t close = text.find('>', i + 1);
                if (close != std::string::npos && (close - i) <= 14 && text.find(':', i) < close) {
                    i = close;
                    continue;
                }
            }
            clean.push_back(text[i]);
        }
        clean = TrimCopy(clean);
        if (IsMetadataCreditLine(clean) || IsInstrumentalPlaceholderLine(clean)) continue;

        for (double ms : stampsMs) {
            entries.push_back({ ms / 1000.0, clean });
        }
    }

    std::sort(entries.begin(), entries.end(), [](const LyricLine& a, const LyricLine& b) {
        return a.timestampSec < b.timestampSec;
    });
    return entries;
}

std::vector<LyricLine> LyricsService::ParsePlainText(const std::string& plain) {
    std::vector<LyricLine> lines;
    std::istringstream iss(plain);
    std::string row;
    while (std::getline(iss, row)) {
        if (!row.empty() && row.back() == '\r') row.pop_back();
        std::string t = TrimCopy(row);
        if (!t.empty() && !IsMetadataCreditLine(t) && !IsInstrumentalPlaceholderLine(t)) {
            lines.push_back({ 0.0, t });
        }
    }
    return lines;
}

bool LyricsService::HttpGet(const std::string& url, const std::string& extraHeaders, std::string& outBody,
                            const std::atomic<uint64_t>& activeGen, uint64_t myGen) {
    return HttpRequestImpl(L"GET", url, "", extraHeaders, outBody, activeGen, myGen);
}

bool LyricsService::HttpPostForm(const std::string& url, const std::string& formBody, const std::string& extraHeaders,
                                 std::string& outBody, const std::atomic<uint64_t>& activeGen, uint64_t myGen) {
    std::string hdr = extraHeaders;
    if (hdr.find("Content-Type:") == std::string::npos) {
        if (!hdr.empty() && hdr.back() != '\n') hdr += "\r\n";
        hdr += "Content-Type: application/x-www-form-urlencoded\r\n";
    }
    return HttpRequestImpl(L"POST", url, formBody, hdr, outBody, activeGen, myGen);
}

LyricsResult LyricsService::FetchBestLyrics(
    const std::string& rawTitle, const std::string& rawArtist, const std::string& rawAlbum,
    double durationSec, bool includeAsianSources,
    const std::atomic<uint64_t>& activeGen, uint64_t myGen) {

    auto queries = BuildQueries(rawTitle, rawArtist);
    LyricsResult bestPlain;
    bool hasBestPlain = false;

    auto accept = [&](LyricsResult& cand) -> bool {
        if (cand.isSynced) return true;
        if (!hasBestPlain && !cand.lines.empty()) {
            bestPlain = cand;
            hasBestPlain = true;
        }
        return false;
    };

    LyricsResult tmp;
    if (TryFetchLrcLib(rawTitle, rawArtist, rawAlbum, queries, durationSec, activeGen, myGen, tmp) && accept(tmp)) return tmp;
    if (activeGen.load() != myGen) return {};
    if (TryFetchSimpMusic(rawTitle, rawArtist, queries, durationSec, activeGen, myGen, tmp) && accept(tmp)) return tmp;
    if (activeGen.load() != myGen) return {};
    if (TryFetchMegalobiz(rawTitle, rawArtist, queries, durationSec, activeGen, myGen, tmp) && accept(tmp)) return tmp;
    if (activeGen.load() != myGen) return {};

    if (includeAsianSources) {
        if (TryFetchKuGou(rawTitle, rawArtist, queries, durationSec, activeGen, myGen, tmp) && accept(tmp)) return tmp;
        if (activeGen.load() != myGen) return {};
        if (TryFetchNetEase(rawTitle, rawArtist, queries, durationSec, activeGen, myGen, tmp) && accept(tmp)) return tmp;
        if (activeGen.load() != myGen) return {};
    }

    if (TryFetchLyrist(rawTitle, rawArtist, queries, activeGen, myGen, tmp) && accept(tmp)) return tmp;
    if (activeGen.load() != myGen) return {};
    if (TryFetchLyricsOvh(rawTitle, rawArtist, queries, activeGen, myGen, tmp) && accept(tmp)) return tmp;

    if (hasBestPlain) return bestPlain;

    LyricsResult nf;
    nf.notFound = true;
    return nf;
}

bool LyricsService::TryFetchLrcLib(
    const std::string& rawTitle, const std::string& rawArtist, const std::string& rawAlbum,
    const std::vector<TrackQuery>& queries, double durationSec,
    const std::atomic<uint64_t>& activeGen, uint64_t myGen, LyricsResult& outRes) {

    auto parseItem = [&](const JsonValue& item, LyricsResult& res) -> bool {
        if (!item.IsObject()) return false;
        std::string synced = item.GetString("syncedLyrics");
        int id = item.GetInt("id", 0);
        std::string refUrl = id > 0 ? ("https://lrclib.net/lyrics/" + std::to_string(id)) : "https://lrclib.net";

        if (!TrimCopy(synced).empty()) {
            auto lines = ParseLrc(synced);
            if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines)) {
                res = {};
                res.source = "LRCLIB";
                res.sourceUrl = refUrl;
                res.sourceDetail = "LRCLIB Synced";
                res.isSynced = true;
                res.lines = std::move(lines);
                return true;
            }
        }
        std::string plain = item.GetString("plainLyrics");
        if (!TrimCopy(plain).empty()) {
            auto lines = ParsePlainText(plain);
            if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines)) {
                res = {};
                res.source = "LRCLIB";
                res.sourceUrl = refUrl;
                res.sourceDetail = "LRCLIB Plain";
                res.isSynced = false;
                res.lines = std::move(lines);
                return true;
            }
        }
        return false;
    };

    LyricsResult plainBackup;
    bool hasPlain = false;

    for (size_t qi = 0; qi < queries.size() && qi < 3; ++qi) {
        if (activeGen.load() != myGen) return false;
        const auto& q = queries[qi];

        if (!q.artist.empty()) {
            std::string url = "https://lrclib.net/api/get?track_name=" + UrlEncode(q.title) +
                              "&artist_name=" + UrlEncode(q.artist);
            if (!TrimCopy(rawAlbum).empty()) url += "&album_name=" + UrlEncode(rawAlbum);
            if (durationSec > 5.0) url += "&duration=" + std::to_string(static_cast<int>(std::llround(durationSec)));

            std::string body;
            if (HttpGet(url, "", body, activeGen, myGen)) {
                JsonValue doc;
                if (ParseJson(body, doc) && parseItem(doc, outRes)) {
                    if (outRes.isSynced) return true;
                    if (!hasPlain) { plainBackup = outRes; hasPlain = true; }
                }
            }
        }

        if (activeGen.load() != myGen) return false;
        std::string sUrl = q.artist.empty()
            ? ("https://lrclib.net/api/search?q=" + UrlEncode(q.title))
            : ("https://lrclib.net/api/search?track_name=" + UrlEncode(q.title) + "&artist_name=" + UrlEncode(q.artist));

        std::string sBody;
        if (HttpGet(sUrl, "", sBody, activeGen, myGen)) {
            JsonValue arr;
            if (ParseJson(sBody, arr) && arr.IsArray()) {
                double bestSyncedScore = -1.0;
                LyricsResult bestSynced;
                for (const auto& item : arr.arrVal) {
                    std::string tn = item.GetString("trackName");
                    std::string an = item.GetString("artistName");
                    double dur = item.GetDouble("duration", 0.0);
                    bool hasSynced = !TrimCopy(item.GetString("syncedLyrics")).empty();
                    double sc = 0.0;
                    if (!EvaluateQueryMatch(q, tn, an, dur, durationSec, hasSynced, sc)) continue;

                    LyricsResult cand;
                    if (parseItem(item, cand)) {
                        if (cand.isSynced && sc > bestSyncedScore) {
                            bestSyncedScore = sc;
                            bestSynced = std::move(cand);
                        } else if (!cand.isSynced && !hasPlain) {
                            plainBackup = std::move(cand);
                            hasPlain = true;
                        }
                    }
                }
                if (bestSyncedScore >= 0.0) {
                    outRes = std::move(bestSynced);
                    return true;
                }
            }
        }
    }

    if (hasPlain) {
        outRes = std::move(plainBackup);
        return true;
    }
    return false;
}

bool LyricsService::TryFetchSimpMusic(
    const std::string& rawTitle, const std::string& rawArtist,
    const std::vector<TrackQuery>& queries, double durationSec,
    const std::atomic<uint64_t>& activeGen, uint64_t myGen, LyricsResult& outRes) {

    auto parseEl = [&](const JsonValue& el, const std::string& refUrl, LyricsResult& res) -> bool {
        if (!el.IsObject()) return false;
        std::string synced = el.GetString("syncedLyrics");
        if (TrimCopy(synced).empty()) synced = el.GetString("synced_lyrics");
        if (TrimCopy(synced).empty()) synced = el.GetString("richSyncLyrics");
        if (!TrimCopy(synced).empty()) {
            auto lines = ParseLrc(synced);
            if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines)) {
                res = {};
                res.source = "SimpMusic";
                res.sourceUrl = refUrl;
                res.sourceDetail = "SimpMusic Community Lyrics";
                res.isSynced = true;
                res.lines = std::move(lines);
                return true;
            }
        }
        std::string plain = el.GetString("plainLyrics");
        if (TrimCopy(plain).empty()) plain = el.GetString("plain_lyrics");
        if (TrimCopy(plain).empty()) plain = el.GetString("lyrics");
        if (!TrimCopy(plain).empty()) {
            auto lines = ParsePlainText(plain);
            if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines)) {
                res = {};
                res.source = "SimpMusic";
                res.sourceUrl = refUrl;
                res.sourceDetail = "SimpMusic Community Lyrics";
                res.isSynced = false;
                res.lines = std::move(lines);
                return true;
            }
        }
        return false;
    };

    LyricsResult plainBackup;
    bool hasPlain = false;

    for (size_t qi = 0; qi < queries.size() && qi < 3; ++qi) {
        if (activeGen.load() != myGen) return false;
        const auto& q = queries[qi];
        std::string sUrl = "https://api-lyrics.simpmusic.org/v1/search?q=" + UrlEncode(q.combined);
        std::string body;
        if (!HttpGet(sUrl, "", body, activeGen, myGen)) continue;

        JsonValue doc;
        if (!ParseJson(body, doc)) continue;
        const JsonValue* data = doc.Find("data");
        if (!data || !data->IsArray()) continue;

        struct Cand { const JsonValue* el; std::string vid; double score; };
        std::vector<Cand> cands;
        for (const auto& item : data->arrVal) {
            std::string t = item.GetString("songTitle");
            std::string a = item.GetString("artistName");
            double dur = item.GetDouble("durationSeconds", 0.0);
            double sc = 0.0;
            if (EvaluateQueryMatch(q, t, a, dur, durationSec, true, sc)) {
                cands.push_back({ &item, item.GetString("videoId"), sc });
            }
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
        if (cands.size() > 2) cands.resize(2);

        for (const auto& c : cands) {
            if (activeGen.load() != myGen) return false;
            std::string refUrl = c.vid.empty() ? "https://simpmusic.org" : ("https://music.youtube.com/watch?v=" + c.vid);
            LyricsResult direct;
            if (parseEl(*c.el, refUrl, direct)) {
                if (direct.isSynced) { outRes = std::move(direct); return true; }
                if (!hasPlain) { plainBackup = std::move(direct); hasPlain = true; }
            }
            if (!c.vid.empty()) {
                std::string vBody;
                if (!HttpGet("https://api-lyrics.simpmusic.org/v1/" + UrlEncode(c.vid), "", vBody, activeGen, myGen)) continue;
                JsonValue vDoc;
                if (!ParseJson(vBody, vDoc)) continue;
                const JsonValue* vData = vDoc.Find("data");
                if (!vData) continue;
                if (vData->IsArray()) {
                    for (const auto& entry : vData->arrVal) {
                        LyricsResult parsed;
                        if (parseEl(entry, refUrl, parsed)) {
                            if (parsed.isSynced) { outRes = std::move(parsed); return true; }
                            if (!hasPlain) { plainBackup = std::move(parsed); hasPlain = true; }
                        }
                    }
                } else if (vData->IsObject()) {
                    LyricsResult parsed;
                    if (parseEl(*vData, refUrl, parsed)) {
                        if (parsed.isSynced) { outRes = std::move(parsed); return true; }
                        if (!hasPlain) { plainBackup = std::move(parsed); hasPlain = true; }
                    }
                }
            }
        }
    }

    if (hasPlain) { outRes = std::move(plainBackup); return true; }
    return false;
}

bool LyricsService::TryFetchMegalobiz(
    const std::string& rawTitle, const std::string& rawArtist,
    const std::vector<TrackQuery>& queries, double durationSec,
    const std::atomic<uint64_t>& activeGen, uint64_t myGen, LyricsResult& outRes) {

    for (size_t qi = 0; qi < queries.size() && qi < 3; ++qi) {
        if (activeGen.load() != myGen) return false;
        const auto& q = queries[qi];
        std::string url = "https://api.megalobiz.com/api/public/v1/search?";
        if (!q.artist.empty()) {
            url += "title=" + UrlEncode(q.title) + "&artist=" + UrlEncode(q.artist);
        } else {
            url += "q=" + UrlEncode(q.title);
        }
        if (durationSec > 5.0) {
            url += "&duration=" + std::to_string(static_cast<int>(std::llround(durationSec)));
        }
        url += "&limit=5";

        std::string body;
        if (!HttpGet(url, "", body, activeGen, myGen)) continue;
        JsonValue doc;
        if (!ParseJson(body, doc)) continue;
        const JsonValue* resEl = doc.Find("results");
        if (!resEl || !resEl->IsArray()) continue;

        struct Cand { int64_t id; std::string url; double score; };
        std::vector<Cand> cands;
        for (const auto& r : resEl->arrVal) {
            int64_t id = static_cast<int64_t>(r.GetDouble("id", 0.0));
            std::string t = r.GetString("title");
            std::string a = r.GetString("artist");
            double dur = r.GetDouble("duration", 0.0);
            double sc = 0.0;
            if (id > 0 && EvaluateQueryMatch(q, t, a, dur, durationSec, true, sc)) {
                cands.push_back({ id, r.GetString("url"), sc });
            }
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
        if (cands.size() > 2) cands.resize(2);

        for (const auto& c : cands) {
            if (activeGen.load() != myGen) return false;
            std::string lrcBody;
            if (!HttpGet("https://api.megalobiz.com/api/public/v1/lrc/" + std::to_string(c.id), "", lrcBody, activeGen, myGen)) continue;
            std::string trimmed = TrimCopy(lrcBody);
            std::string rawLrc = trimmed;
            if (!trimmed.empty() && trimmed.front() == '{') {
                JsonValue j;
                if (ParseJson(trimmed, j)) {
                    rawLrc = j.GetString("lrc");
                    if (TrimCopy(rawLrc).empty()) rawLrc = j.GetString("lyrics");
                    if (TrimCopy(rawLrc).empty()) rawLrc = j.GetString("content");
                }
            }
            if (TrimCopy(rawLrc).empty()) continue;
            auto lines = ParseLrc(rawLrc);
            if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines)) {
                std::string pageUrl = TrimCopy(c.url).empty() ? "https://www.megalobiz.com/lrc/maker" : c.url;
                outRes = {};
                outRes.source = "Megalobiz";
                outRes.sourceUrl = pageUrl;
                outRes.sourceDetail = "Megalobiz (" + pageUrl + ")";
                outRes.isSynced = true;
                outRes.lines = std::move(lines);
                return true;
            }
        }
    }
    return false;
}

bool LyricsService::TryFetchKuGou(
    const std::string& rawTitle, const std::string& rawArtist,
    const std::vector<TrackQuery>& queries, double durationSec,
    const std::atomic<uint64_t>& activeGen, uint64_t myGen, LyricsResult& outRes) {

    for (size_t qi = 0; qi < queries.size() && qi < 3; ++qi) {
        if (activeGen.load() != myGen) return false;
        const auto& q = queries[qi];
        std::string durParam = (durationSec > 5.0)
            ? ("&duration=" + std::to_string(static_cast<long long>(std::llround(durationSec * 1000.0))))
            : "";
        std::string sUrl = "https://lyrics.kugou.com/search?ver=1&man=yes&client=pc&keyword=" +
                           UrlEncode(q.combined) + durParam + "&hash=";

        std::string body;
        if (!HttpGet(sUrl, "", body, activeGen, myGen)) continue;
        JsonValue doc;
        if (!ParseJson(body, doc)) continue;
        const JsonValue* candsEl = doc.Find("candidates");
        if (!candsEl || !candsEl->IsArray()) continue;

        struct Cand { std::string id; std::string key; double score; };
        std::vector<Cand> cands;
        for (const auto& c : candsEl->arrVal) {
            std::string id = c.GetString("id");
            std::string key = c.GetString("accesskey");
            double dur = c.GetDouble("duration", 0.0) / 1000.0;
            double sc = 0.0;
            if (!id.empty() && !key.empty() &&
                EvaluateQueryMatch(q, c.GetString("song"), c.GetString("singer"), dur, durationSec, true, sc)) {
                cands.push_back({ id, key, sc });
            }
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
        if (cands.size() > 2) cands.resize(2);

        for (const auto& c : cands) {
            if (activeGen.load() != myGen) return false;
            std::string dlUrl = "https://lyrics.kugou.com/download?ver=1&client=pc&id=" + UrlEncode(c.id) +
                                "&accesskey=" + UrlEncode(c.key) + "&fmt=lrc&charset=utf8";
            std::string dlBody;
            if (!HttpGet(dlUrl, "", dlBody, activeGen, myGen)) continue;
            JsonValue dlDoc;
            if (!ParseJson(dlBody, dlDoc)) continue;
            std::string b64 = dlDoc.GetString("content");
            if (TrimCopy(b64).empty()) continue;

            std::string lrc = Base64Decode(b64);
            auto lines = ParseLrc(lrc);
            if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines)) {
                outRes = {};
                outRes.source = "KuGou";
                outRes.sourceUrl = "https://www.kugou.com";
                outRes.sourceDetail = "KuGou Music";
                outRes.isSynced = true;
                outRes.lines = std::move(lines);
                return true;
            }
        }
    }
    return false;
}

bool LyricsService::TryFetchNetEase(
    const std::string& rawTitle, const std::string& rawArtist,
    const std::vector<TrackQuery>& queries, double durationSec,
    const std::atomic<uint64_t>& activeGen, uint64_t myGen, LyricsResult& outRes) {

    for (size_t qi = 0; qi < queries.size() && qi < 3; ++qi) {
        if (activeGen.load() != myGen) return false;
        const auto& q = queries[qi];
        std::string form = "s=" + UrlEncode(q.combined) + "&type=1&offset=0&total=true&limit=5";
        std::string body;
        if (!HttpPostForm("https://music.163.com/api/search/get", form, "Referer: https://music.163.com\r\n",
                          body, activeGen, myGen)) {
            continue;
        }
        JsonValue doc;
        if (!ParseJson(body, doc)) continue;
        const JsonValue* resEl = doc.Find("result");
        const JsonValue* songsEl = resEl ? resEl->Find("songs") : nullptr;
        if (!songsEl || !songsEl->IsArray()) continue;

        struct Cand { int64_t id; double score; };
        std::vector<Cand> cands;
        for (const auto& s : songsEl->arrVal) {
            int64_t id = static_cast<int64_t>(s.GetDouble("id", 0.0));
            std::string name = s.GetString("name");
            std::string artist;
            if (const JsonValue* arts = s.Find("artists"); arts && arts->IsArray()) {
                for (const auto& a : arts->arrVal) {
                    if (!artist.empty()) artist.push_back(' ');
                    artist += a.GetString("name");
                }
            }
            double dur = s.GetDouble("duration", 0.0) / 1000.0;
            double sc = 0.0;
            if (id > 0 && EvaluateQueryMatch(q, name, artist, dur, durationSec, true, sc)) {
                cands.push_back({ id, sc });
            }
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
        if (cands.size() > 2) cands.resize(2);

        for (const auto& c : cands) {
            if (activeGen.load() != myGen) return false;
            std::string lrcUrl = "https://music.163.com/api/song/lyric?os=pc&id=" + std::to_string(c.id) + "&lv=-1&kv=-1&tv=-1";
            std::string lrcBody;
            if (!HttpGet(lrcUrl, "Referer: https://music.163.com\r\n", lrcBody, activeGen, myGen)) continue;
            JsonValue lrcDoc;
            if (!ParseJson(lrcBody, lrcDoc)) continue;
            const JsonValue* lrcObj = lrcDoc.Find("lrc");
            if (!lrcObj) continue;
            std::string rawLrc = lrcObj->GetString("lyric");
            if (TrimCopy(rawLrc).empty()) continue;

            auto lines = ParseLrc(rawLrc);
            if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines)) {
                outRes = {};
                outRes.source = "NetEase";
                outRes.sourceUrl = "https://music.163.com/#/song?id=" + std::to_string(c.id);
                outRes.sourceDetail = "NetEase Cloud Music";
                outRes.isSynced = true;
                outRes.lines = std::move(lines);
                return true;
            }
        }
    }
    return false;
}

bool LyricsService::TryFetchLyrist(
    const std::string& rawTitle, const std::string& rawArtist,
    const std::vector<TrackQuery>& queries,
    const std::atomic<uint64_t>& activeGen, uint64_t myGen, LyricsResult& outRes) {

    int tried = 0;
    for (const auto& q : queries) {
        if (TrimCopy(q.artist).empty()) continue;
        if (tried++ >= 2) break;
        if (activeGen.load() != myGen) return false;

        std::string url = "https://lyrist.vercel.app/api/" + UrlEncode(q.title) + "/" + UrlEncode(q.artist);
        std::string body;
        if (!HttpGet(url, "", body, activeGen, myGen)) continue;
        JsonValue doc;
        if (!ParseJson(body, doc)) continue;

        std::string rTitle = doc.GetString("title");
        std::string rArtist = doc.GetString("artist");
        std::string rSource = doc.GetString("source");
        std::string lyrics = doc.GetString("lyrics");
        if (TrimCopy(lyrics).empty()) continue;

        double unused = 0.0;
        if (!TrimCopy(rTitle).empty() && !EvaluateQueryMatch(q, rTitle, rArtist, 0.0, 0.0, false, unused)) {
            continue;
        }
        auto lines = ParsePlainText(lyrics);
        if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines)) {
            outRes = {};
            outRes.source = "Lyrist";
            outRes.sourceUrl = "https://lyrist.vercel.app";
            outRes.sourceDetail = TrimCopy(rSource).empty() ? "Lyrist (lyrist.vercel.app)" : ("Lyrist via " + rSource);
            outRes.isSynced = false;
            outRes.lines = std::move(lines);
            return true;
        }
    }
    return false;
}

bool LyricsService::TryFetchLyricsOvh(
    const std::string& rawTitle, const std::string& rawArtist,
    const std::vector<TrackQuery>& queries,
    const std::atomic<uint64_t>& activeGen, uint64_t myGen, LyricsResult& outRes) {

    int tried = 0;
    for (const auto& q : queries) {
        if (TrimCopy(q.artist).empty()) continue;
        if (tried++ >= 2) break;
        if (activeGen.load() != myGen) return false;

        std::string url = "https://api.lyrics.ovh/v1/" + UrlEncode(q.artist) + "/" + UrlEncode(q.title);
        std::string body;
        if (!HttpGet(url, "", body, activeGen, myGen)) continue;
        JsonValue doc;
        if (!ParseJson(body, doc)) continue;

        std::string lyrics = doc.GetString("lyrics");
        if (TrimCopy(lyrics).empty()) continue;
        auto lines = ParsePlainText(lyrics);
        if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines)) {
            outRes = {};
            outRes.source = "Lyrics.ovh";
            outRes.sourceUrl = "https://lyrics.ovh";
            outRes.sourceDetail = "Lyrics.ovh";
            outRes.isSynced = false;
            outRes.lines = std::move(lines);
            return true;
        }
    }
    return false;
}

} // namespace pn
