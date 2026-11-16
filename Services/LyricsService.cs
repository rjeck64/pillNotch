using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;

namespace PillNotch.Services
{
    public sealed record LyricLine(TimeSpan Timestamp, string Text);

    public sealed record LyricsSourceReference(string Name, string Url, string Kind, bool IsAsianCatalog = false);

    public sealed class LyricsResult
    {
        public string Source { get; init; } = string.Empty;
        public string SourceUrl { get; init; } = string.Empty;
        public string SourceDetail { get; init; } = string.Empty;
        public bool IsSynced { get; init; }
        public bool IsInstrumental { get; init; }
        public IReadOnlyList<LyricLine> Lines { get; init; } = Array.Empty<LyricLine>();

        public bool HasLyrics => !IsInstrumental && Lines.Count > 0;

        /// <summary>
        /// Returns the active line index for a synced track at the given playback position,
        /// or -1 if the playback is still in the intro before the first timestamp.
        /// </summary>
        public int GetActiveLineIndex(TimeSpan position)
        {
            if (!IsSynced || Lines.Count == 0) return -1;

            // Slight +180ms lead compensation makes notch/lyric transitions feel responsive.
            var target = position + TimeSpan.FromMilliseconds(180);
            if (target < Lines[0].Timestamp) return -1;

            int lo = 0;
            int hi = Lines.Count - 1;
            int ans = 0;
            while (lo <= hi)
            {
                int mid = lo + ((hi - lo) / 2);
                if (Lines[mid].Timestamp <= target)
                {
                    ans = mid;
                    lo = mid + 1;
                }
                else
                {
                    hi = mid - 1;
                }
            }
            return ans;
        }
    }

    public sealed partial class LyricsService : IDisposable
    {
        public static readonly IReadOnlyList<LyricsSourceReference> AllSourceReferences = new LyricsSourceReference[]
        {
            new("LRCLIB", "https://lrclib.net", "Synced & Teks"),
            new("Karalyr", "https://karalyr.com", "Synced LRC"),
            new("SimpMusic", "https://simpmusic.org", "Synced & Teks"),
            new("Megalobiz", "https://www.megalobiz.com/lrc/maker", "Synced LRC"),
            new("Lyrist", "https://lyrist.vercel.app", "Teks (Musixmatch)"),
            new("KuGou", "https://www.kugou.com", "Synced LRC", IsAsianCatalog: true),
            new("NetEase", "https://music.163.com", "Synced LRC", IsAsianCatalog: true),
            new("Lyrics.ovh", "https://lyrics.ovh", "Teks")
        };

        private readonly HttpClient _http;
        private readonly ConcurrentDictionary<string, (LyricsResult? Result, DateTimeOffset ExpiresAtUtc)> _cache =
            new(StringComparer.OrdinalIgnoreCase);

        private sealed record TrackQuery(string Artist, string Title)
        {
            public string Combined => string.IsNullOrWhiteSpace(Artist) ? Title : $"{Artist} {Title}";
        }

        [GeneratedRegex(@"\s*[\(\[](?:official\s*(?:music\s*)?(?:video|audio|lyric\s*video|visualizer|mv)|lyrics?|lyric\s*video|audio|hd|hq|4k|explicit|clean|live(?:\s+at[^\)\]]*)?|mv|pv|music\s*video|topic|remastered(?:\s+\d+)?|feat\.?[^\)\]]*|ft\.?[^\)\]]*)[\)\]]", RegexOptions.IgnoreCase)]
        private static partial Regex BracketNoiseRegex();

        [GeneratedRegex(@"\s*\|\s*youtube.*$", RegexOptions.IgnoreCase)]
        private static partial Regex PipeSuffixRegex();

        [GeneratedRegex(@"\s+(?:feat\.?|ft\.?|featuring)\s+.+$", RegexOptions.IgnoreCase)]
        private static partial Regex FeaturingSuffixRegex();

        [GeneratedRegex(@"\s+-\s*Topic$", RegexOptions.IgnoreCase)]
        private static partial Regex TopicSuffixRegex();

        [GeneratedRegex(@"^\d{1,2}[\.\-\s]+(?=[A-Za-z])")]
        private static partial Regex LeadingTrackNumRegex();

        [GeneratedRegex(@"<(\d{1,2}:)?\d{1,2}:\d{2}(?:[\.:]\d{1,3})?>")]
        private static partial Regex EnhancedWordTagRegex();

        [GeneratedRegex(@"\[(\d{1,2}:)?(\d{1,3}):(\d{2})(?:[\.:](\d{1,3}))?\]")]
        private static partial Regex LrcTimestampRegex();

        [GeneratedRegex(@"\[offset\s*:\s*([+\-]?\d+)\]", RegexOptions.IgnoreCase)]
        private static partial Regex LrcOffsetRegex();

        [GeneratedRegex(@"[^\p{L}\p{N}]+")]
        private static partial Regex NonAlphaNumRegex();

        public LyricsService()
        {
            var handler = new HttpClientHandler
            {
                AutomaticDecompression = DecompressionMethods.GZip | DecompressionMethods.Deflate
            };
            _http = new HttpClient(handler)
            {
                Timeout = TimeSpan.FromSeconds(7)
            };
            _http.DefaultRequestHeaders.TryAddWithoutValidation("User-Agent", "PillNotch/1.3 (https://github.com/pillnotch)");
        }

        public static string BuildTrackKey(string? title, string? artist)
        {
            return $"{(title ?? string.Empty).Trim().ToLowerInvariant()}|{(artist ?? string.Empty).Trim().ToLowerInvariant()}";
        }

        public static string GetSourceReferenceSummary(bool includeAsianSources = true)
        {
            return string.Join(" • ", AllSourceReferences
                .Where(s => includeAsianSources || !s.IsAsianCatalog)
                .Select(s => s.Name));
        }

        public void InvalidateTrackCache(string rawTitle, string rawArtist)
        {
            string baseKey = BuildTrackKey(rawTitle, rawArtist);
            _cache.TryRemove($"{baseKey}|asian=1", out _);
            _cache.TryRemove($"{baseKey}|asian=0", out _);
        }

        public async Task<LyricsResult?> GetLyricsAsync(
            string rawTitle,
            string rawArtist,
            TimeSpan duration,
            CancellationToken cancellationToken,
            bool includeAsianSources = true)
        {
            if (string.IsNullOrWhiteSpace(rawTitle) ||
                rawTitle.Equals("Tidak ada media", StringComparison.OrdinalIgnoreCase) ||
                rawTitle.Equals("Media Aktif", StringComparison.OrdinalIgnoreCase))
            {
                return null;
            }

            string cacheKey = $"{BuildTrackKey(rawTitle, rawArtist)}|asian={(includeAsianSources ? "1" : "0")}";
            if (_cache.TryGetValue(cacheKey, out var cached) &&
                DateTimeOffset.UtcNow < cached.ExpiresAtUtc)
            {
                return cached.Result;
            }

            var queries = BuildQueryCandidates(rawTitle, rawArtist);
            if (queries.Count == 0) return null;

            double durationSec = duration.TotalSeconds;
            LyricsResult? plainFallback = null;

            void CapturePlain(LyricsResult? r)
            {
                if (r != null && !r.IsSynced && r.HasLyrics)
                {
                    plainFallback ??= r;
                }
            }

            // Source 1: LRCLIB (FOSS global synced + plain database)
            var lrclib = await TryFetchLrclibCompatibleAsync(
                "https://lrclib.net", "LRCLIB", "https://lrclib.net", "LRCLIB (lrclib.net)",
                rawTitle, rawArtist, queries, durationSec, cancellationToken);
            if (lrclib != null)
            {
                if (lrclib.IsSynced) { CacheResult(cacheKey, lrclib); return lrclib; }
                CapturePlain(lrclib);
            }

            // Source 2: SimpMusic Lyrics API (YouTube-friendly community synced/plain lyrics)
            var simpmusic = await TryFetchSimpMusicAsync(rawTitle, rawArtist, queries, durationSec, cancellationToken);
            if (simpmusic != null)
            {
                if (simpmusic.IsSynced) { CacheResult(cacheKey, simpmusic); return simpmusic; }
                CapturePlain(simpmusic);
            }

            // Source 3: Karalyr (LRCLIB-compatible synced karaoke/LRC archive)
            var karalyr = await TryFetchLrclibCompatibleAsync(
                "https://karalyr.com", "Karalyr", "https://karalyr.com", "Karalyr (karalyr.com)",
                rawTitle, rawArtist, queries, durationSec, cancellationToken);
            if (karalyr != null)
            {
                if (karalyr.IsSynced) { CacheResult(cacheKey, karalyr); return karalyr; }
                CapturePlain(karalyr);
            }

            // Source 4: Megalobiz (Community synced .lrc database)
            var megalobiz = await TryFetchMegalobizAsync(rawTitle, rawArtist, queries, durationSec, cancellationToken);
            if (megalobiz != null && megalobiz.IsSynced)
            {
                CacheResult(cacheKey, megalobiz);
                return megalobiz;
            }

            // Sources 5 & 6: Optional Asian synced catalogs (strictly match-validated & script-guarded)
            if (includeAsianSources)
            {
                var kugou = await TryFetchKuGouAsync(rawTitle, rawArtist, queries, durationSec, cancellationToken);
                if (kugou != null && kugou.IsSynced)
                {
                    CacheResult(cacheKey, kugou);
                    return kugou;
                }

                var netease = await TryFetchNetEaseAsync(rawTitle, rawArtist, queries, durationSec, cancellationToken);
                if (netease != null && netease.IsSynced)
                {
                    CacheResult(cacheKey, netease);
                    return netease;
                }
            }

            // Source 7: Lyrist (Global Musixmatch-backed plain lyrics fallback)
            if (plainFallback == null)
            {
                CapturePlain(await TryFetchLyristAsync(rawTitle, rawArtist, queries, cancellationToken));
            }

            // Source 8: Lyrics.ovh (Last plain-text fallback)
            if (plainFallback == null)
            {
                CapturePlain(await TryFetchLyricsOvhAsync(rawTitle, rawArtist, queries, cancellationToken));
            }

            CacheResult(cacheKey, plainFallback);
            return plainFallback;
        }

        private void CacheResult(string key, LyricsResult? result)
        {
            var now = DateTimeOffset.UtcNow;
            if (_cache.Count >= 48)
            {
                foreach (var entry in _cache)
                {
                    if (entry.Value.ExpiresAtUtc <= now)
                    {
                        _cache.TryRemove(entry.Key, out _);
                    }
                }
                if (_cache.Count >= 48)
                {
                    _cache.Clear();
                }
            }
            var ttl = result != null && result.IsSynced
                ? TimeSpan.FromMinutes(45)
                : (result != null ? TimeSpan.FromMinutes(10) : TimeSpan.FromSeconds(15));
            _cache[key] = (result, now + ttl);
        }

        private static List<TrackQuery> BuildQueryCandidates(string rawTitle, string rawArtist)
        {
            var result = new List<TrackQuery>();
            var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

            void AddCandidate(string a, string t)
            {
                a = TopicSuffixRegex().Replace(a ?? string.Empty, string.Empty).Trim();
                t = (t ?? string.Empty).Trim();
                if (string.IsNullOrWhiteSpace(t)) return;
                string k = $"{a}|{t}";
                if (seen.Add(k))
                {
                    result.Add(new TrackQuery(a, t));
                }
            }

            string cleanArtist = TopicSuffixRegex().Replace(rawArtist ?? string.Empty, string.Empty).Trim();
            string cleanTitle = CleanTitle(rawTitle);

            // Handle common "Artist - Track" YouTube/Chrome SMTC format (e.g. "J-Rocks - Ceria (Lyrics)" by channel "tamaryn")
            bool splitMatched = TrySplitArtistTitle(cleanTitle, out string splitArtist, out string splitTitle);

            if (splitMatched)
            {
                if (string.IsNullOrWhiteSpace(cleanArtist) ||
                    !cleanArtist.Contains(splitArtist, StringComparison.OrdinalIgnoreCase))
                {
                    AddCandidate(splitArtist, splitTitle);
                    AddCandidate(cleanArtist, cleanTitle);
                }
                else
                {
                    AddCandidate(cleanArtist, splitTitle);
                    AddCandidate(splitArtist, splitTitle);
                    AddCandidate(cleanArtist, cleanTitle);
                }
            }
            else
            {
                AddCandidate(cleanArtist, cleanTitle);
            }

            string noFeatTitle = FeaturingSuffixRegex().Replace(splitMatched ? splitTitle : cleanTitle, string.Empty).Trim();
            string effectiveArtist = splitMatched && string.IsNullOrWhiteSpace(cleanArtist) ? splitArtist : cleanArtist;
            if (!string.IsNullOrWhiteSpace(noFeatTitle))
            {
                AddCandidate(splitMatched ? splitArtist : effectiveArtist, noFeatTitle);
            }

            if (splitMatched)
            {
                AddCandidate(string.Empty, $"{splitArtist} {splitTitle}");
            }

            return result;
        }

        private static string CleanTitle(string raw)
        {
            string s = PipeSuffixRegex().Replace(raw ?? string.Empty, string.Empty);
            s = BracketNoiseRegex().Replace(s, string.Empty);
            s = LeadingTrackNumRegex().Replace(s, string.Empty);
            return Regex.Replace(s, @"\s{2,}", " ").Trim(' ', '-', '|');
        }

        private static bool TrySplitArtistTitle(string cleanTitle, out string artist, out string title)
        {
            artist = string.Empty;
            title = string.Empty;

            string[] separators = { " - ", " – ", " — " };
            foreach (var sep in separators)
            {
                int idx = cleanTitle.IndexOf(sep, StringComparison.Ordinal);
                if (idx > 0 && idx < cleanTitle.Length - sep.Length)
                {
                    artist = cleanTitle[..idx].Trim();
                    title = cleanTitle[(idx + sep.Length)..].Trim();
                    if (!string.IsNullOrWhiteSpace(artist) && !string.IsNullOrWhiteSpace(title))
                    {
                        return true;
                    }
                }
            }

            return false;
        }

        #region Shared Match & Language Guards
        public static bool IsStrongCandidateMatch(
            string queryTitle,
            string queryArtist,
            string candTitle,
            string candArtist,
            double candDurationSec,
            double targetDurationSec,
            bool isSynced,
            out double score)
        {
            score = 0;

            string[] qTitleTokens = NormalizeToTokens(CleanTitle(queryTitle));
            string[] cTitleTokens = NormalizeToTokens(CleanTitle(candTitle));
            if (qTitleTokens.Length == 0 || cTitleTokens.Length == 0) return false;

            string qNormTitle = string.Join(' ', qTitleTokens);
            string cNormTitle = string.Join(' ', cTitleTokens);

            double titleSim = ComputePhraseSimilarity(qNormTitle, qTitleTokens, cNormTitle, cTitleTokens);

            // When query has no separate artist (combined "artist title"), check against candidate "artist + title" too
            if (string.IsNullOrWhiteSpace(queryArtist) && !string.IsNullOrWhiteSpace(candArtist))
            {
                string[] cCombinedTokens = NormalizeToTokens($"{CleanTitle(candArtist)} {CleanTitle(candTitle)}");
                if (cCombinedTokens.Length > 0)
                {
                    double combSim = ComputePhraseSimilarity(
                        qNormTitle, qTitleTokens,
                        string.Join(' ', cCombinedTokens), cCombinedTokens);
                    titleSim = Math.Max(titleSim, combSim);
                }
            }

            if (titleSim < 0.62) return false;

            double durationDiff = 0;
            bool bothHaveDuration = targetDurationSec > 10 && candDurationSec > 10;
            if (bothHaveDuration)
            {
                durationDiff = Math.Abs(targetDurationSec - candDurationSec);
                if (durationDiff > 25.0) return false;
            }

            double artistSim = -1;
            if (!string.IsNullOrWhiteSpace(queryArtist))
            {
                string[] qArtTokens = NormalizeToTokens(FeaturingSuffixRegex().Replace(TopicSuffixRegex().Replace(queryArtist, string.Empty), string.Empty));
                string[] cArtTokens = NormalizeToTokens(FeaturingSuffixRegex().Replace(TopicSuffixRegex().Replace(candArtist, string.Empty), string.Empty));

                if (qArtTokens.Length > 0 && cArtTokens.Length > 0)
                {
                    artistSim = ComputeArtistSimilarity(string.Join(' ', qArtTokens), qArtTokens, string.Join(' ', cArtTokens), cArtTokens);

                    if (artistSim < 0.45)
                    {
                        // Single-word titles are too ambiguous across different artists: strictly require matching artist
                        if (qTitleTokens.Length <= 1) return false;

                        // Multi-word YouTube uploader edge case: allow only near-exact title + tight duration match
                        bool tightYouTubeMatch = titleSim >= 0.90 && bothHaveDuration && durationDiff <= 4.5;
                        if (!tightYouTubeMatch) return false;
                    }
                }
                else if (qArtTokens.Length > 0 && cArtTokens.Length == 0)
                {
                    bool strongTitle = titleSim >= 0.85 && (!bothHaveDuration || durationDiff <= 8.0);
                    if (!strongTitle) return false;
                }
            }
            else
            {
                if (titleSim < 0.82) return false;
                if (bothHaveDuration && durationDiff > 10.0) return false;
            }

            score = (titleSim * 100.0) + (artistSim >= 0 ? artistSim * 60.0 : 15.0) + (isSynced ? 25.0 : 0.0);
            if (bothHaveDuration)
            {
                if (durationDiff <= 2.5) score += 45.0;
                else if (durationDiff <= 6.0) score += 25.0;
                else if (durationDiff <= 15.0) score += 5.0;
                else score -= 25.0;
            }

            return true;
        }

        private static bool EvaluateQueryMatch(
            TrackQuery q,
            string candTitle,
            string candArtist,
            double candDurationSec,
            double targetDurationSec,
            bool isSynced,
            out double score)
        {
            return IsStrongCandidateMatch(q.Title, q.Artist, candTitle, candArtist, candDurationSec, targetDurationSec, isSynced, out score);
        }

        public static bool IsScriptCompatible(string rawTitle, string rawArtist, IReadOnlyList<LyricLine> lines)
        {
            if (lines.Count == 0) return false;

            if (ContainsAsianScript(rawTitle) || ContainsAsianScript(rawArtist))
            {
                return true;
            }

            int hanziChars = 0;
            int totalLetters = 0;

            for (int i = 0; i < lines.Count; i++)
            {
                string line = lines[i].Text;
                if (string.IsNullOrWhiteSpace(line)) continue;

                foreach (char c in line)
                {
                    if (char.IsLetter(c))
                    {
                        totalLetters++;
                        if (IsHanziChar(c))
                        {
                            hanziChars++;
                        }
                    }
                }
            }

            if (totalLetters == 0) return false;
            if (hanziChars >= 4) return false;
            if ((double)hanziChars / totalLetters > 0.10) return false;

            return true;
        }

        private static string[] NormalizeToTokens(string text)
        {
            if (string.IsNullOrWhiteSpace(text)) return Array.Empty<string>();
            string cleaned = NonAlphaNumRegex().Replace(text.ToLowerInvariant(), " ").Trim();
            return cleaned.Split(' ', StringSplitOptions.RemoveEmptyEntries);
        }

        private static double ComputePhraseSimilarity(string normA, string[] tokensA, string normB, string[] tokensB)
        {
            if (normA == normB) return 1.0;

            var setB = new HashSet<string>(tokensB, StringComparer.OrdinalIgnoreCase);
            int hit = tokensA.Count(t => setB.Contains(t));
            int maxLen = Math.Max(tokensA.Length, tokensB.Length);
            double jaccard = maxLen == 0 ? 0 : (double)hit / maxLen;

            if (tokensA.Length == tokensB.Length && hit == tokensA.Length) return 0.96;

            int minLen = Math.Min(tokensA.Length, tokensB.Length);
            bool boundedContain =
                minLen > 0 &&
                (double)minLen / maxLen >= 0.50 &&
                (normB.Contains(normA, StringComparison.Ordinal) || normA.Contains(normB, StringComparison.Ordinal));

            return boundedContain ? Math.Max(0.86, jaccard) : jaccard;
        }

        private static double ComputeArtistSimilarity(string normA, string[] tokensA, string normB, string[] tokensB)
        {
            if (normA == normB) return 1.0;
            if (normB.Contains(normA, StringComparison.Ordinal) || normA.Contains(normB, StringComparison.Ordinal)) return 0.88;

            var setB = new HashSet<string>(tokensB, StringComparer.OrdinalIgnoreCase);
            int hit = tokensA.Count(t => setB.Contains(t));
            if (hit == 0) return 0.0;

            int minLen = Math.Min(tokensA.Length, tokensB.Length);
            int maxLen = Math.Max(tokensA.Length, tokensB.Length);
            double coverage = (double)hit / minLen;
            double jaccard = (double)hit / maxLen;
            return (coverage * 0.65) + (jaccard * 0.35);
        }

        private static bool ContainsAsianScript(string? text)
        {
            if (string.IsNullOrWhiteSpace(text)) return false;
            foreach (char c in text)
            {
                if (IsHanziChar(c) ||
                    c is (>= '\u3040' and <= '\u30FF') || // Japanese Hiragana/Katakana
                    c is (>= '\uAC00' and <= '\uD7AF') || // Korean Hangul syllables
                    c is (>= '\u1100' and <= '\u11FF'))   // Korean Hangul Jamo
                {
                    return true;
                }
            }
            return false;
        }

        private static bool IsHanziChar(char c) =>
            c is (>= '\u4E00' and <= '\u9FFF')
                or (>= '\u3400' and <= '\u4DBF')
                or (>= '\uF900' and <= '\uFAFF');
        #endregion

        #region Sources 1 & 3: LRCLIB-Compatible (LRCLIB & Karalyr)
        private async Task<LyricsResult?> TryFetchLrclibCompatibleAsync(
            string baseUrl,
            string sourceName,
            string sourceUrl,
            string sourceDetail,
            string rawTitle,
            string rawArtist,
            List<TrackQuery> queries,
            double durationSec,
            CancellationToken ct)
        {
            LyricsResult? bestPlain = null;

            foreach (var q in queries.Take(3))
            {
                ct.ThrowIfCancellationRequested();

                // a) Exact /api/get when both artist & title exist
                if (!string.IsNullOrWhiteSpace(q.Artist))
                {
                    try
                    {
                        var sb = new StringBuilder(baseUrl).Append("/api/get?track_name=");
                        sb.Append(Uri.EscapeDataString(q.Title));
                        sb.Append("&artist_name=").Append(Uri.EscapeDataString(q.Artist));
                        if (durationSec > 5)
                        {
                            sb.Append("&duration=").Append(((int)Math.Round(durationSec)).ToString(CultureInfo.InvariantCulture));
                        }

                        using var resp = await _http.GetAsync(sb.ToString(), ct);
                        if (resp.IsSuccessStatusCode)
                        {
                            var json = await resp.Content.ReadAsStringAsync(ct);
                            using var doc = JsonDocument.Parse(json);
                            string itemTrack = GetJsonString(doc.RootElement, "trackName");
                            string itemArtist = GetJsonString(doc.RootElement, "artistName");
                            double itemDur = doc.RootElement.TryGetProperty("duration", out var dEl) && dEl.TryGetDouble(out var dVal) ? dVal : 0;

                            if (string.IsNullOrWhiteSpace(itemTrack) ||
                                EvaluateQueryMatch(q, itemTrack, itemArtist, itemDur, durationSec, true, out _))
                            {
                                var parsed = ParseLrclibRecord(doc.RootElement, sourceName, sourceUrl, sourceDetail, rawTitle, rawArtist);
                                if (parsed != null)
                                {
                                    if (parsed.IsSynced) return parsed;
                                    bestPlain ??= parsed;
                                }
                            }
                        }
                    }
                    catch (OperationCanceledException) { throw; }
                    catch { }
                }

                // b) Validated /api/search
                try
                {
                    string searchUrl = !string.IsNullOrWhiteSpace(q.Artist)
                        ? $"{baseUrl}/api/search?track_name={Uri.EscapeDataString(q.Title)}&artist_name={Uri.EscapeDataString(q.Artist)}"
                        : $"{baseUrl}/api/search?q={Uri.EscapeDataString(q.Title)}";

                    using var resp = await _http.GetAsync(searchUrl, ct);
                    if (!resp.IsSuccessStatusCode) continue;

                    var json = await resp.Content.ReadAsStringAsync(ct);
                    using var doc = JsonDocument.Parse(json);
                    if (doc.RootElement.ValueKind != JsonValueKind.Array) continue;

                    LyricsResult? bestSync = null;
                    double bestScore = double.MinValue;

                    foreach (var item in doc.RootElement.EnumerateArray())
                    {
                        string itemTrack = GetJsonString(item, "trackName");
                        string itemArtist = GetJsonString(item, "artistName");
                        double itemDur = item.TryGetProperty("duration", out var dEl) && dEl.TryGetDouble(out var dVal) ? dVal : 0;
                        bool hasSyncField = !string.IsNullOrWhiteSpace(GetJsonString(item, "syncedLyrics"));

                        if (!EvaluateQueryMatch(q, itemTrack, itemArtist, itemDur, durationSec, hasSyncField, out double score))
                        {
                            continue;
                        }

                        var rec = ParseLrclibRecord(item, sourceName, sourceUrl, sourceDetail, rawTitle, rawArtist);
                        if (rec == null) continue;

                        if (score > bestScore)
                        {
                            bestScore = score;
                            if (rec.IsSynced) bestSync = rec;
                            else bestPlain ??= rec;
                        }
                    }

                    if (bestSync != null)
                    {
                        return bestSync;
                    }
                }
                catch (OperationCanceledException) { throw; }
                catch { }
            }

            return bestPlain;
        }

        private static LyricsResult? ParseLrclibRecord(
            JsonElement el,
            string sourceName,
            string sourceUrl,
            string sourceDetail,
            string rawTitle,
            string rawArtist)
        {
            if (el.TryGetProperty("instrumental", out var instEl) && instEl.ValueKind == JsonValueKind.True)
            {
                return null;
            }

            string synced = GetJsonString(el, "syncedLyrics");
            if (!string.IsNullOrWhiteSpace(synced))
            {
                var lines = ParseLrc(synced);
                if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines))
                {
                    return new LyricsResult
                    {
                        Source = sourceName,
                        SourceUrl = sourceUrl,
                        SourceDetail = sourceDetail,
                        IsSynced = true,
                        Lines = lines
                    };
                }
            }

            string plain = GetJsonString(el, "plainLyrics");
            if (!string.IsNullOrWhiteSpace(plain))
            {
                var lines = ParsePlainText(plain);
                if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines))
                {
                    return new LyricsResult
                    {
                        Source = sourceName,
                        SourceUrl = sourceUrl,
                        SourceDetail = sourceDetail,
                        IsSynced = false,
                        Lines = lines
                    };
                }
            }

            return null;
        }
        #endregion

        #region Source 2: SimpMusic Lyrics API
        private async Task<LyricsResult?> TryFetchSimpMusicAsync(
            string rawTitle,
            string rawArtist,
            List<TrackQuery> queries,
            double durationSec,
            CancellationToken ct)
        {
            LyricsResult? bestPlain = null;

            foreach (var q in queries.Take(2))
            {
                ct.ThrowIfCancellationRequested();
                try
                {
                    string searchUrl = $"https://api-lyrics.simpmusic.org/v1/search?q={Uri.EscapeDataString(q.Combined)}&limit=5";
                    using var resp = await _http.GetAsync(searchUrl, ct);
                    if (!resp.IsSuccessStatusCode) continue;

                    var json = await resp.Content.ReadAsStringAsync(ct);
                    using var doc = JsonDocument.Parse(json);
                    if (!doc.RootElement.TryGetProperty("data", out var dataEl) ||
                        dataEl.ValueKind != JsonValueKind.Array)
                    {
                        continue;
                    }

                    var candidates = dataEl.EnumerateArray()
                        .Select(item =>
                        {
                            string t = GetJsonString(item, "songTitle");
                            string a = GetJsonString(item, "artistName");
                            double dur = item.TryGetProperty("durationSeconds", out var dEl) && dEl.TryGetDouble(out var dVal) ? dVal : 0;
                            bool matched = EvaluateQueryMatch(q, t, a, dur, durationSec, true, out double sc);
                            return new
                            {
                                Element = item,
                                VideoId = GetJsonString(item, "videoId"),
                                Matched = matched,
                                Score = sc
                            };
                        })
                        .Where(c => c.Matched)
                        .OrderByDescending(c => c.Score)
                        .Take(2)
                        .ToList();

                    foreach (var cand in candidates)
                    {
                        string refUrl = !string.IsNullOrWhiteSpace(cand.VideoId)
                            ? $"https://music.youtube.com/watch?v={cand.VideoId}"
                            : "https://simpmusic.org";

                        var direct = ParseSimpMusicElement(cand.Element, rawTitle, rawArtist, refUrl);
                        if (direct != null)
                        {
                            if (direct.IsSynced) return direct;
                            bestPlain ??= direct;
                        }

                        if (!string.IsNullOrWhiteSpace(cand.VideoId))
                        {
                            ct.ThrowIfCancellationRequested();
                            using var vResp = await _http.GetAsync($"https://api-lyrics.simpmusic.org/v1/{Uri.EscapeDataString(cand.VideoId)}", ct);
                            if (!vResp.IsSuccessStatusCode) continue;

                            var vJson = await vResp.Content.ReadAsStringAsync(ct);
                            using var vDoc = JsonDocument.Parse(vJson);
                            if (!vDoc.RootElement.TryGetProperty("data", out var vData)) continue;

                            if (vData.ValueKind == JsonValueKind.Array)
                            {
                                foreach (var entry in vData.EnumerateArray())
                                {
                                    var parsed = ParseSimpMusicElement(entry, rawTitle, rawArtist, refUrl);
                                    if (parsed == null) continue;
                                    if (parsed.IsSynced) return parsed;
                                    bestPlain ??= parsed;
                                }
                            }
                            else if (vData.ValueKind == JsonValueKind.Object)
                            {
                                var parsed = ParseSimpMusicElement(vData, rawTitle, rawArtist, refUrl);
                                if (parsed != null)
                                {
                                    if (parsed.IsSynced) return parsed;
                                    bestPlain ??= parsed;
                                }
                            }
                        }
                    }
                }
                catch (OperationCanceledException) { throw; }
                catch { }
            }

            return bestPlain;
        }

        private static LyricsResult? ParseSimpMusicElement(
            JsonElement el,
            string rawTitle,
            string rawArtist,
            string sourceUrl)
        {
            string synced = GetJsonString(el, "syncedLyrics");
            if (string.IsNullOrWhiteSpace(synced))
                synced = GetJsonString(el, "synced_lyrics");
            if (string.IsNullOrWhiteSpace(synced))
                synced = GetJsonString(el, "richSyncLyrics");

            if (!string.IsNullOrWhiteSpace(synced))
            {
                var lines = ParseLrc(synced);
                if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines))
                {
                    return new LyricsResult
                    {
                        Source = "SimpMusic",
                        SourceUrl = sourceUrl,
                        SourceDetail = "SimpMusic Community Lyrics",
                        IsSynced = true,
                        Lines = lines
                    };
                }
            }

            string plain = GetJsonString(el, "plainLyrics");
            if (string.IsNullOrWhiteSpace(plain))
                plain = GetJsonString(el, "plain_lyrics");
            if (string.IsNullOrWhiteSpace(plain))
                plain = GetJsonString(el, "lyrics");

            if (!string.IsNullOrWhiteSpace(plain))
            {
                var lines = ParsePlainText(plain);
                if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines))
                {
                    return new LyricsResult
                    {
                        Source = "SimpMusic",
                        SourceUrl = sourceUrl,
                        SourceDetail = "SimpMusic Community Lyrics",
                        IsSynced = false,
                        Lines = lines
                    };
                }
            }

            return null;
        }
        #endregion

        #region Source 4: Megalobiz Synced LRC Archive
        private async Task<LyricsResult?> TryFetchMegalobizAsync(
            string rawTitle,
            string rawArtist,
            List<TrackQuery> queries,
            double durationSec,
            CancellationToken ct)
        {
            foreach (var q in queries.Take(2))
            {
                ct.ThrowIfCancellationRequested();
                try
                {
                    var sb = new StringBuilder("https://api.megalobiz.com/api/public/v1/search?");
                    if (!string.IsNullOrWhiteSpace(q.Artist))
                    {
                        sb.Append("title=").Append(Uri.EscapeDataString(q.Title));
                        sb.Append("&artist=").Append(Uri.EscapeDataString(q.Artist));
                    }
                    else
                    {
                        sb.Append("q=").Append(Uri.EscapeDataString(q.Title));
                    }
                    if (durationSec > 5)
                    {
                        sb.Append("&duration=").Append(((int)Math.Round(durationSec)).ToString(CultureInfo.InvariantCulture));
                    }
                    sb.Append("&limit=5");

                    using var resp = await _http.GetAsync(sb.ToString(), ct);
                    if (!resp.IsSuccessStatusCode) continue;

                    var json = await resp.Content.ReadAsStringAsync(ct);
                    using var doc = JsonDocument.Parse(json);
                    if (!doc.RootElement.TryGetProperty("results", out var resultsEl) ||
                        resultsEl.ValueKind != JsonValueKind.Array)
                    {
                        continue;
                    }

                    var candidates = resultsEl.EnumerateArray()
                        .Select(r =>
                        {
                            long id = r.TryGetProperty("id", out var idEl) && idEl.TryGetInt64(out var idVal) ? idVal : 0;
                            string title = GetJsonString(r, "title");
                            string artist = GetJsonString(r, "artist");
                            string url = GetJsonString(r, "url");
                            double dur = r.TryGetProperty("duration", out var dEl) && dEl.TryGetDouble(out var dVal) ? dVal : 0;
                            double sc = 0;
                            bool matched = id > 0 && EvaluateQueryMatch(q, title, artist, dur, durationSec, true, out sc);
                            return new { Id = id, Url = url, Matched = matched, Score = sc };
                        })
                        .Where(c => c.Matched)
                        .OrderByDescending(c => c.Score)
                        .Take(2)
                        .ToList();

                    foreach (var cand in candidates)
                    {
                        ct.ThrowIfCancellationRequested();
                        using var lrcResp = await _http.GetAsync($"https://api.megalobiz.com/api/public/v1/lrc/{cand.Id}", ct);
                        if (!lrcResp.IsSuccessStatusCode) continue;

                        string body = await lrcResp.Content.ReadAsStringAsync(ct);
                        string rawLrc = ExtractRawLrcPayload(body);
                        if (string.IsNullOrWhiteSpace(rawLrc)) continue;

                        var lines = ParseLrc(rawLrc);
                        if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines))
                        {
                            string pageUrl = string.IsNullOrWhiteSpace(cand.Url) ? "https://www.megalobiz.com/lrc/maker" : cand.Url;
                            return new LyricsResult
                            {
                                Source = "Megalobiz",
                                SourceUrl = pageUrl,
                                SourceDetail = $"Megalobiz ({pageUrl})",
                                IsSynced = true,
                                Lines = lines
                            };
                        }
                    }
                }
                catch (OperationCanceledException) { throw; }
                catch { }
            }

            return null;
        }

        private static string ExtractRawLrcPayload(string body)
        {
            string trimmed = (body ?? string.Empty).Trim();
            if (!trimmed.StartsWith("{", StringComparison.Ordinal))
            {
                return trimmed;
            }

            try
            {
                using var doc = JsonDocument.Parse(trimmed);
                var root = doc.RootElement;
                string lrc = GetJsonString(root, "lrc");
                if (!string.IsNullOrWhiteSpace(lrc)) return lrc;
                lrc = GetJsonString(root, "lyrics");
                if (!string.IsNullOrWhiteSpace(lrc)) return lrc;
                lrc = GetJsonString(root, "content");
                if (!string.IsNullOrWhiteSpace(lrc)) return lrc;
            }
            catch { }

            return string.Empty;
        }
        #endregion

        #region Sources 5 & 6: KuGou & NetEase (Strict Match & Script-Guarded)
        private async Task<LyricsResult?> TryFetchKuGouAsync(
            string rawTitle,
            string rawArtist,
            List<TrackQuery> queries,
            double durationSec,
            CancellationToken ct)
        {
            foreach (var q in queries.Take(2))
            {
                ct.ThrowIfCancellationRequested();
                try
                {
                    string durParam = durationSec > 5 ? $"&duration={(long)Math.Round(durationSec * 1000)}" : string.Empty;
                    string searchUrl = $"https://lyrics.kugou.com/search?ver=1&man=yes&client=pc&keyword={Uri.EscapeDataString(q.Combined)}{durParam}&hash=";

                    using var resp = await _http.GetAsync(searchUrl, ct);
                    if (!resp.IsSuccessStatusCode) continue;

                    var json = await resp.Content.ReadAsStringAsync(ct);
                    using var doc = JsonDocument.Parse(json);
                    if (!doc.RootElement.TryGetProperty("candidates", out var candidates) ||
                        candidates.ValueKind != JsonValueKind.Array)
                    {
                        continue;
                    }

                    var ordered = candidates.EnumerateArray()
                        .Select(c =>
                        {
                            string id = GetJsonString(c, "id");
                            string key = GetJsonString(c, "accesskey");
                            string song = GetJsonString(c, "song");
                            string singer = GetJsonString(c, "singer");
                            double dur = c.TryGetProperty("duration", out var dEl) && dEl.TryGetDouble(out var ms) ? ms / 1000.0 : 0;
                            double sc = 0;
                            bool matched = !string.IsNullOrEmpty(id) && !string.IsNullOrEmpty(key) &&
                                           EvaluateQueryMatch(q, song, singer, dur, durationSec, true, out sc);
                            return new { Id = id, AccessKey = key, Matched = matched, Score = sc };
                        })
                        .Where(c => c.Matched)
                        .OrderByDescending(c => c.Score)
                        .Take(2)
                        .ToList();

                    foreach (var cand in ordered)
                    {
                        ct.ThrowIfCancellationRequested();
                        string dlUrl = $"https://lyrics.kugou.com/download?ver=1&client=pc&id={Uri.EscapeDataString(cand.Id)}&accesskey={Uri.EscapeDataString(cand.AccessKey)}&fmt=lrc&charset=utf8";
                        using var dlResp = await _http.GetAsync(dlUrl, ct);
                        if (!dlResp.IsSuccessStatusCode) continue;

                        var dlJson = await dlResp.Content.ReadAsStringAsync(ct);
                        using var dlDoc = JsonDocument.Parse(dlJson);
                        string contentB64 = GetJsonString(dlDoc.RootElement, "content");
                        if (string.IsNullOrWhiteSpace(contentB64)) continue;

                        string lrc = Encoding.UTF8.GetString(Convert.FromBase64String(contentB64));
                        var lines = ParseLrc(lrc);
                        if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines))
                        {
                            return new LyricsResult
                            {
                                Source = "KuGou",
                                SourceUrl = "https://www.kugou.com",
                                SourceDetail = "KuGou Music",
                                IsSynced = true,
                                Lines = lines
                            };
                        }
                    }
                }
                catch (OperationCanceledException) { throw; }
                catch { }
            }

            return null;
        }

        private async Task<LyricsResult?> TryFetchNetEaseAsync(
            string rawTitle,
            string rawArtist,
            List<TrackQuery> queries,
            double durationSec,
            CancellationToken ct)
        {
            foreach (var q in queries.Take(2))
            {
                ct.ThrowIfCancellationRequested();
                try
                {
                    using var req = new HttpRequestMessage(HttpMethod.Post, "https://music.163.com/api/search/get");
                    req.Headers.TryAddWithoutValidation("Referer", "https://music.163.com");
                    req.Content = new FormUrlEncodedContent(new[]
                    {
                        new KeyValuePair<string, string>("s", q.Combined),
                        new KeyValuePair<string, string>("type", "1"),
                        new KeyValuePair<string, string>("offset", "0"),
                        new KeyValuePair<string, string>("total", "true"),
                        new KeyValuePair<string, string>("limit", "5")
                    });

                    using var resp = await _http.SendAsync(req, ct);
                    if (!resp.IsSuccessStatusCode) continue;

                    var json = await resp.Content.ReadAsStringAsync(ct);
                    using var doc = JsonDocument.Parse(json);
                    if (!doc.RootElement.TryGetProperty("result", out var resEl) ||
                        !resEl.TryGetProperty("songs", out var songsEl) ||
                        songsEl.ValueKind != JsonValueKind.Array)
                    {
                        continue;
                    }

                    var topSongs = songsEl.EnumerateArray()
                        .Select(s =>
                        {
                            long id = s.TryGetProperty("id", out var idEl) && idEl.TryGetInt64(out var idVal) ? idVal : 0;
                            string name = GetJsonString(s, "name");
                            string artist = string.Empty;
                            if (s.TryGetProperty("artists", out var arts) && arts.ValueKind == JsonValueKind.Array)
                            {
                                artist = string.Join(" ", arts.EnumerateArray().Select(a => GetJsonString(a, "name")));
                            }
                            double dur = s.TryGetProperty("duration", out var dEl) && dEl.TryGetDouble(out var ms) ? ms / 1000.0 : 0;
                            double sc = 0;
                            bool matched = id > 0 && EvaluateQueryMatch(q, name, artist, dur, durationSec, true, out sc);
                            return new { Id = id, Matched = matched, Score = sc };
                        })
                        .Where(s => s.Matched)
                        .OrderByDescending(s => s.Score)
                        .Take(2)
                        .ToList();

                    foreach (var song in topSongs)
                    {
                        ct.ThrowIfCancellationRequested();
                        using var lrcReq = new HttpRequestMessage(HttpMethod.Get,
                            $"https://music.163.com/api/song/lyric?os=pc&id={song.Id}&lv=-1&kv=-1&tv=-1");
                        lrcReq.Headers.TryAddWithoutValidation("Referer", "https://music.163.com");

                        using var lrcResp = await _http.SendAsync(lrcReq, ct);
                        if (!lrcResp.IsSuccessStatusCode) continue;

                        var lrcJson = await lrcResp.Content.ReadAsStringAsync(ct);
                        using var lrcDoc = JsonDocument.Parse(lrcJson);
                        if (!lrcDoc.RootElement.TryGetProperty("lrc", out var lrcObj)) continue;

                        string rawLrc = GetJsonString(lrcObj, "lyric");
                        if (string.IsNullOrWhiteSpace(rawLrc)) continue;

                        var lines = ParseLrc(rawLrc);
                        if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines))
                        {
                            return new LyricsResult
                            {
                                Source = "NetEase",
                                SourceUrl = $"https://music.163.com/#/song?id={song.Id}",
                                SourceDetail = "NetEase Cloud Music",
                                IsSynced = true,
                                Lines = lines
                            };
                        }
                    }
                }
                catch (OperationCanceledException) { throw; }
                catch { }
            }

            return null;
        }
        #endregion

        #region Sources 7 & 8: Lyrist & Lyrics.ovh (Plain Fallback)
        private async Task<LyricsResult?> TryFetchLyristAsync(
            string rawTitle,
            string rawArtist,
            List<TrackQuery> queries,
            CancellationToken ct)
        {
            foreach (var q in queries.Where(x => !string.IsNullOrWhiteSpace(x.Artist)).Take(2))
            {
                ct.ThrowIfCancellationRequested();
                try
                {
                    string url = $"https://lyrist.vercel.app/api/{Uri.EscapeDataString(q.Title)}/{Uri.EscapeDataString(q.Artist)}";
                    using var resp = await _http.GetAsync(url, ct);
                    if (!resp.IsSuccessStatusCode) continue;

                    var json = await resp.Content.ReadAsStringAsync(ct);
                    using var doc = JsonDocument.Parse(json);
                    string rTitle = GetJsonString(doc.RootElement, "title");
                    string rArtist = GetJsonString(doc.RootElement, "artist");
                    string rSource = GetJsonString(doc.RootElement, "source");
                    string lyrics = GetJsonString(doc.RootElement, "lyrics");

                    if (string.IsNullOrWhiteSpace(lyrics)) continue;
                    if (!string.IsNullOrWhiteSpace(rTitle) &&
                        !EvaluateQueryMatch(q, rTitle, rArtist, 0, 0, false, out _))
                    {
                        continue;
                    }

                    var lines = ParsePlainText(lyrics);
                    if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines))
                    {
                        string detail = string.IsNullOrWhiteSpace(rSource)
                            ? "Lyrist (lyrist.vercel.app)"
                            : $"Lyrist via {rSource}";
                        return new LyricsResult
                        {
                            Source = "Lyrist",
                            SourceUrl = "https://lyrist.vercel.app",
                            SourceDetail = detail,
                            IsSynced = false,
                            Lines = lines
                        };
                    }
                }
                catch (OperationCanceledException) { throw; }
                catch { }
            }

            return null;
        }

        private async Task<LyricsResult?> TryFetchLyricsOvhAsync(
            string rawTitle,
            string rawArtist,
            List<TrackQuery> queries,
            CancellationToken ct)
        {
            foreach (var q in queries.Where(x => !string.IsNullOrWhiteSpace(x.Artist)).Take(2))
            {
                ct.ThrowIfCancellationRequested();
                try
                {
                    string url = $"https://api.lyrics.ovh/v1/{Uri.EscapeDataString(q.Artist)}/{Uri.EscapeDataString(q.Title)}";
                    using var resp = await _http.GetAsync(url, ct);
                    if (!resp.IsSuccessStatusCode) continue;

                    var json = await resp.Content.ReadAsStringAsync(ct);
                    using var doc = JsonDocument.Parse(json);
                    string lyrics = GetJsonString(doc.RootElement, "lyrics");
                    if (!string.IsNullOrWhiteSpace(lyrics))
                    {
                        var lines = ParsePlainText(lyrics);
                        if (HasMeaningfulLines(lines) && IsScriptCompatible(rawTitle, rawArtist, lines))
                        {
                            return new LyricsResult
                            {
                                Source = "Lyrics.ovh",
                                SourceUrl = "https://lyrics.ovh",
                                SourceDetail = "Lyrics.ovh",
                                IsSynced = false,
                                Lines = lines
                            };
                        }
                    }
                }
                catch (OperationCanceledException) { throw; }
                catch { }
            }

            return null;
        }
        #endregion

        #region LRC Parser & Sanitation Helpers
        public static List<LyricLine> ParseLrc(string rawLrc)
        {
            var entries = new List<LyricLine>();
            if (string.IsNullOrWhiteSpace(rawLrc)) return entries;

            double offsetMs = 0;
            var offsetMatch = LrcOffsetRegex().Match(rawLrc);
            if (offsetMatch.Success && double.TryParse(offsetMatch.Groups[1].Value, out double parsedOffset))
            {
                offsetMs = parsedOffset;
            }

            var rawLines = rawLrc.Replace("\r\n", "\n").Split('\n');
            foreach (var line in rawLines)
            {
                var matches = LrcTimestampRegex().Matches(line);
                if (matches.Count == 0) continue;

                string text = LrcTimestampRegex().Replace(line, string.Empty);
                text = EnhancedWordTagRegex().Replace(text, string.Empty).Trim();

                if (IsMetadataCreditLine(text) || IsInstrumentalPlaceholderLine(text)) continue;

                foreach (Match m in matches)
                {
                    int hours = 0;
                    if (m.Groups[1].Success)
                    {
                        string hStr = m.Groups[1].Value.TrimEnd(':');
                        int.TryParse(hStr, out hours);
                    }

                    if (!int.TryParse(m.Groups[2].Value, out int mins) ||
                        !int.TryParse(m.Groups[3].Value, out int secs))
                    {
                        continue;
                    }

                    int ms = 0;
                    if (m.Groups[4].Success)
                    {
                        string frac = m.Groups[4].Value;
                        if (frac.Length == 1) ms = int.Parse(frac, CultureInfo.InvariantCulture) * 100;
                        else if (frac.Length == 2) ms = int.Parse(frac, CultureInfo.InvariantCulture) * 10;
                        else ms = int.Parse(frac[..3], CultureInfo.InvariantCulture);
                    }

                    double totalMs = ((hours * 3600.0) + (mins * 60.0) + secs) * 1000.0 + ms - offsetMs;
                    if (totalMs < 0) totalMs = 0;
                    entries.Add(new LyricLine(TimeSpan.FromMilliseconds(totalMs), text));
                }
            }

            entries.Sort((a, b) => a.Timestamp.CompareTo(b.Timestamp));
            return entries;
        }

        private static List<LyricLine> ParsePlainText(string plain)
        {
            var lines = new List<LyricLine>();
            foreach (var raw in plain.Replace("\r\n", "\n").Split('\n'))
            {
                string trimmed = raw.Trim();
                if (!string.IsNullOrWhiteSpace(trimmed) &&
                    !IsMetadataCreditLine(trimmed) &&
                    !IsInstrumentalPlaceholderLine(trimmed))
                {
                    lines.Add(new LyricLine(TimeSpan.Zero, trimmed));
                }
            }
            return lines;
        }

        private static bool HasMeaningfulLines(IReadOnlyList<LyricLine> lines)
        {
            int nonEmpty = 0;
            for (int i = 0; i < lines.Count; i++)
            {
                string t = lines[i].Text;
                if (!string.IsNullOrWhiteSpace(t) &&
                    !IsMetadataCreditLine(t) &&
                    !IsInstrumentalPlaceholderLine(t))
                {
                    nonEmpty++;
                    if (nonEmpty >= 3) return true;
                }
            }
            return false;
        }

        private static bool IsMetadataCreditLine(string text)
        {
            if (string.IsNullOrWhiteSpace(text)) return false;
            string t = text.Trim();
            return t.StartsWith("作词", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("词：", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("词:", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("作曲", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("曲：", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("曲:", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("编曲", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("制作", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("混音", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("母带", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("翻译", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("监制", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("统筹", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("出品", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("[ti:", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("[ar:", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("[al:", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("[by:", StringComparison.OrdinalIgnoreCase) ||
                   t.StartsWith("LRC By", StringComparison.OrdinalIgnoreCase);
        }

        private static bool IsInstrumentalPlaceholderLine(string text)
        {
            if (string.IsNullOrWhiteSpace(text)) return false;
            string t = text.Trim();
            return t.Contains("纯音乐", StringComparison.OrdinalIgnoreCase) ||
                   t.Contains("没有填词", StringComparison.OrdinalIgnoreCase) ||
                   t.Equals("Instrumental", StringComparison.OrdinalIgnoreCase) ||
                   t.Equals("[Instrumental]", StringComparison.OrdinalIgnoreCase) ||
                   t.Contains("no lyrics", StringComparison.OrdinalIgnoreCase);
        }

        private static string GetJsonString(JsonElement el, string prop)
        {
            if (el.ValueKind == JsonValueKind.Object &&
                el.TryGetProperty(prop, out var val) &&
                val.ValueKind == JsonValueKind.String)
            {
                return val.GetString() ?? string.Empty;
            }
            return string.Empty;
        }
        #endregion

        public void Dispose()
        {
            _http.Dispose();
        }
    }
}
