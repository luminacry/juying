// 播放地址解析 + HLS M3U8 五重证据切片去广告（参考 7788dev/PandaTv filter.ts）。
//
// 1) 把采集站给的「播放页」或 master playlist 拆成可直接播放的媒体流；
// 2) 验通第一个真实分片，分片 403/404 的死链直接淘汰；
// 3) 若开启去广告，对媒体 M3U8 执行五重硬证据清洗（cue / marker / adPaths /
//    fingerprint 时长指纹 / foreign 异目录短块）并严格遵守 90s & 15% 安全熔断；
//    命中广告时把分片与 KEY 补全为绝对 URL 写入本地临时 .m3u8 交给本机播放器。
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "platform.h"

namespace jy {
namespace {

std::atomic<bool> g_ad_filter{true};
std::atomic<float> g_playback_speed{1.0f};

// 安全阈值（对齐 PandaTv play-sources.json / filter.ts）
constexpr double kMainShare = 0.80;
constexpr double kMaxRunSeconds = 90.0;
constexpr double kMaxDropRatio = 0.15;
constexpr double kForeignBlockMaxSeconds = 60.0;
constexpr double kFingerprintTolerance = 0.04;

struct SourceAdRule {
    std::vector<std::string> ad_paths;
    std::vector<std::vector<double>> fingerprints;
};

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool starts_with(const std::string& s, const char* p) {
    const size_t n = std::strlen(p);
    return s.size() >= n && std::memcmp(s.data(), p, n) == 0;
}

std::string trim_line(std::string s) {
    size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    size_t e = s.size();
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

std::string origin_of(const std::string& url) {
    const size_t scheme = url.find("://");
    if (scheme == std::string::npos) return std::string();
    const size_t slash = url.find('/', scheme + 3);
    return slash == std::string::npos ? url : url.substr(0, slash);
}

std::string pathname_of(const std::string& url) {
    const size_t scheme = url.find("://");
    const size_t start = scheme == std::string::npos ? 0 : scheme + 3;
    const size_t slash = url.find('/', start);
    if (slash == std::string::npos) return "/";
    const size_t q = url.find_first_of("?#", slash);
    return q == std::string::npos ? url.substr(slash) : url.substr(slash, q - slash);
}

// host + path directory（用于 foreign 异目录短块判定）
std::string directory_of(const std::string& url) {
    const size_t scheme = url.find("://");
    const size_t start = scheme == std::string::npos ? 0 : scheme + 3;
    const size_t q = url.find_first_of("?#", start);
    const std::string clean = q == std::string::npos ? url.substr(start) : url.substr(start, q - start);
    const size_t slash = clean.rfind('/');
    return lower(slash == std::string::npos ? (clean + "/") : clean.substr(0, slash + 1));
}

// 参考 PandaTv resources/play-sources.json 的源专属广告路径与切片时长指纹
SourceAdRule rule_for_source(const std::string& source_key, const std::string& base_url) {
    SourceAdRule r;
    const std::string k = lower(source_key);
    const std::string u = lower(base_url);
    auto match = [&](const char* token) {
        return k.find(token) != std::string::npos || u.find(token) != std::string::npos;
    };
    if (match("ffzy") || match("feifan")) {
        r.fingerprints = {
            {4.866667, 3.333333, 5.6, 2.866667, 2.966667},
            {6.033333, 3.333333, 5.766667, 2.233333},
        };
    }
    if (match("360zy") || match("360")) {
        r.fingerprints.push_back({5.0, 5.0, 5.0, 2.567});
    }
    if (match("dytt")) {
        r.fingerprints.push_back({5.567, 2.933, 5.7, 3.333, 1.533});
        r.fingerprints.push_back({6.667, 2.133, 3.233, 3.733});
    }
    // 暴风及通用采集站已知插播广告目录前缀
    r.ad_paths.push_back("/video/adjump/");
    return r;
}

// 把相对地址补成绝对地址（播放列表里的子列表、分片、key 都是相对的）
std::string join_url(const std::string& base, const std::string& ref) {
    if (ref.empty()) return std::string();
    if (ref.find("://") != std::string::npos) return ref;
    if (starts_with(ref, "//")) {
        const size_t s = base.find("://");
        return (s == std::string::npos ? std::string("https:") : base.substr(0, s + 1)) + ref;
    }
    const std::string origin = origin_of(base);
    if (!ref.empty() && ref[0] == '/') return origin + ref;

    std::string dir = base;
    const size_t q = dir.find('?');
    if (q != std::string::npos) dir = dir.substr(0, q);
    const size_t scheme = dir.find("://");
    const size_t slash = dir.rfind('/');
    if (slash != std::string::npos && (scheme == std::string::npos || slash > scheme + 2))
        dir = dir.substr(0, slash + 1);
    else
        dir += "/";

    std::string rel = ref;
    while (starts_with(rel, "../")) {
        rel = rel.substr(3);
        const size_t s2 = dir.find("://");
        size_t end = dir.size();
        if (end > 0 && dir[end - 1] == '/') --end;
        const size_t up = dir.rfind('/', end ? end - 1 : 0);
        if (up != std::string::npos && (s2 == std::string::npos || up > s2 + 2))
            dir = dir.substr(0, up + 1);
    }
    return dir + rel;
}

std::string rewrite_key_uri(const std::string& key_line, const std::string& base_url) {
    const size_t pos = key_line.find("URI=\"");
    if (pos == std::string::npos) return key_line;
    const size_t start = pos + 5;
    const size_t end = key_line.find('"', start);
    if (end == std::string::npos) return key_line;
    const std::string abs = join_url(base_url, key_line.substr(start, end - start));
    return key_line.substr(0, start) + abs + key_line.substr(end);
}

bool key_is_encrypted(const std::string& key_line) {
    if (key_line.empty()) return false;
    return key_line.find("METHOD=NONE") == std::string::npos;
}

bool key_has_explicit_iv(const std::string& key_line) {
    const std::string lk = lower(key_line);
    return lk.find("iv=0x") != std::string::npos;
}

bool has_ext(const std::string& url, const char* ext) {
    const std::string l = lower(url);
    const size_t n = std::strlen(ext);
    if (l.size() >= n && l.compare(l.size() - n, n, ext) == 0) return true;
    return l.find(ext) != std::string::npos;
}

bool is_playlist_url(const std::string& url) { return has_ext(url, ".m3u8") || has_ext(url, "m3u8"); }

bool is_video_file(const std::string& url) {
    static const char* kExt[] = {".mp4", ".flv", ".ts", ".mkv", ".webm", ".m4v", ".mov", ".m3u"};
    for (const char* e : kExt)
        if (has_ext(url, e)) return true;
    return false;
}

// 看响应体像什么：1 媒体，2 网页，0 空
int classify(const std::string& body) {
    if (body.empty()) return 0;
    size_t i = 0;
    while (i < body.size() && (body[i] == '\xEF' || body[i] == '\xBB' || body[i] == '\xBF' ||
                               body[i] == '\r' || body[i] == '\n' || body[i] == ' '))
        ++i;
    if (body.compare(i, 7, "#EXTM3U") == 0) return 1;
    if (body.find("#EXTINF") != std::string::npos) return 1;

    std::string head = body.substr(0, 512);
    const std::string lh = lower(head);
    if (!head.empty() && head[0] == '<') return 2;
    if (lh.find("<!doctype") != std::string::npos || lh.find("<html") != std::string::npos ||
        lh.find("<head") != std::string::npos || lh.find("<meta") != std::string::npos ||
        lh.find("<script") != std::string::npos)
        return 2;

    if (body.size() > 12 && body.compare(4, 4, "ftyp") == 0) return 1;
    if (starts_with(body, "FLV")) return 1;
    if (static_cast<unsigned char>(body[0]) == 0x47) return 1;
    if (starts_with(body, "\x1A\x45\xDF\xA3")) return 1;
    return 2;
}

std::vector<std::string> extract_m3u8(const std::string& body, const std::string& page_url) {
    std::vector<std::string> out;
    const std::string lb = lower(body);
    std::string scheme = "https:";
    if (starts_with(page_url, "http://")) scheme = "http:";

    size_t pos = 0;
    while (out.size() < 8) {
        const size_t hit = lb.find(".m3u8", pos);
        if (hit == std::string::npos) break;
        pos = hit + 5;

        size_t b = hit;
        while (b > 0) {
            const char c = body[b - 1];
            if (c == '"' || c == '\'' || c == '<' || c == '>' || c == ' ' || c == '\n' || c == '\r' ||
                c == '\t' || c == '(' || c == ')' || c == '=' || c == '\\')
                break;
            --b;
        }
        size_t e = hit + 5;
        while (e < body.size()) {
            const char c = body[e];
            if (c == '"' || c == '\'' || c == '<' || c == '>' || c == ' ' || c == '\n' || c == '\r' ||
                c == '\t' || c == '(' || c == ')' || c == '\\')
                break;
            ++e;
        }
        std::string u = body.substr(b, e - b);
        std::string clean;
        clean.reserve(u.size());
        for (size_t i = 0; i < u.size(); ++i) {
            if (u[i] == '\\' && i + 1 < u.size() && u[i + 1] == '/') {
                clean.push_back('/');
                ++i;
            } else if (u.compare(i, 6, "\\u002F") == 0 || u.compare(i, 6, "\\u002f") == 0) {
                clean.push_back('/');
                i += 5;
            } else {
                clean.push_back(u[i]);
            }
        }
        u = clean;

        if (starts_with(u, "//")) u = scheme + u;
        else if (!u.empty() && u[0] == '/') u = origin_of(page_url) + u;
        else if (u.find("://") == std::string::npos) u = join_url(page_url, u);

        if (starts_with(u, "http://") || starts_with(u, "https://")) {
            bool dup = false;
            for (const auto& x : out)
                if (x == u) { dup = true; break; }
            if (!dup) out.push_back(u);
        }
    }
    return out;
}

std::vector<std::string> extract_frames(const std::string& body, const std::string& page_url) {
    std::vector<std::string> out;
    const std::string lb = lower(body);
    std::string scheme = starts_with(page_url, "http://") ? "http:" : "https:";
    size_t pos = 0;
    while (out.size() < 3) {
        const size_t hit = lb.find("<iframe", pos);
        if (hit == std::string::npos) break;
        const size_t tag_end = lb.find('>', hit);
        if (tag_end == std::string::npos) break;
        pos = tag_end + 1;
        const size_t s = lb.find("src=", hit);
        if (s == std::string::npos || s > tag_end) continue;
        size_t q = s + 4;
        if (q >= body.size()) continue;
        char quote = 0;
        if (body[q] == '"' || body[q] == '\'') quote = body[q++];
        const size_t e = quote ? body.find(quote, q) : body.find_first_of(" >", q);
        if (e == std::string::npos || e <= q) continue;
        std::string u = body.substr(q, e - q);
        if (u.rfind("javascript", 0) == 0 || u.rfind("about:", 0) == 0) continue;
        if (starts_with(u, "//")) u = scheme + u;
        else if (!u.empty() && u[0] == '/') u = origin_of(page_url) + u;
        else if (u.find("://") == std::string::npos) u = join_url(page_url, u);
        if (starts_with(u, "http://") || starts_with(u, "https://")) out.push_back(u);
    }
    return out;
}

struct Playlist {
    bool master = false;
    bool media = false;
    std::string variant;
    std::string segment;
};

Playlist parse_playlist(const std::string& body) {
    Playlist pl;
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos < body.size()) {
        size_t eol = body.find('\n', pos);
        if (eol == std::string::npos) eol = body.size();
        lines.push_back(trim_line(body.substr(pos, eol - pos)));
        pos = eol + 1;
    }

    size_t best = 0;
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string& line = lines[i];
        if (line.empty()) continue;
        if (line[0] == '#') {
            if (line.compare(0, 21, "#EXT-X-STREAM-INF:") == 0) {
                pl.master = true;
                size_t bw = 0;
                const size_t bw_pos = line.find("BANDWIDTH=");
                if (bw_pos != std::string::npos) bw = size_t(std::atoll(line.c_str() + bw_pos + 10));
                size_t j = i + 1;
                while (j < lines.size() && lines[j].empty()) ++j;
                if (j < lines.size() && lines[j][0] != '#') {
                    if (pl.variant.empty() || bw > best) {
                        pl.variant = lines[j];
                        best = bw;
                    }
                    i = j;
                }
            } else if (line.compare(0, 7, "#EXTINF") == 0) {
                pl.media = true;
            }
            continue;
        }
        if (!pl.master && pl.segment.empty()) {
            pl.segment = line;
            pl.media = true;
        }
    }
    return pl;
}

std::string write_clean_m3u8(const std::string& clean_text, const std::string& source_url) {
#if defined(__ANDROID__)
    // Android 外部 Intent 通常不直接吃 file:// 本地路径，暂走原流
    (void)clean_text;
    (void)source_url;
    return std::string();
#else
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::path(data_dir()) / "cache";
    std::filesystem::create_directories(dir, ec);
    if (ec) return std::string();

    // FNV-1a 64-bit 命名，避免同片重复堆积
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : source_url) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    char name[48];
    std::snprintf(name, sizeof name, "clean_%016llx.m3u8", static_cast<unsigned long long>(h));
    const std::filesystem::path out = dir / name;
    std::ofstream f(out, std::ios::binary | std::ios::trunc);
    if (!f) return std::string();
    f.write(clean_text.data(), std::streamsize(clean_text.size()));
    if (!f) return std::string();
    return out.string();
#endif
}

Stream resolve_once(const std::string& url, const std::string& referer, int timeout_ms,
                    const std::string& source_key, int depth) {
    Stream s;
    s.url = url;
    s.raw_url = url;
    s.referer = referer;
    if (url.empty() || depth > 3) return s;

    if (is_playlist_url(url)) {
        const Resp r = http_get_text(url, timeout_ms, referer);
        if (r.ok() && r.body.find("#EXTM3U") != std::string::npos) {
            const Playlist pl = parse_playlist(r.body);
            const std::string ref = referer.empty() ? url : referer;
            if (pl.master && !pl.variant.empty()) {
                Stream t = resolve_once(join_url(url, pl.variant), ref, timeout_ms, source_key, depth + 1);
                if (t.ok()) return t;
            }
            std::string body_to_check = r.body;
            M3u8FilterResult filtered;
            if (pl.media && g_ad_filter.load()) {
                filtered = filter_m3u8_playlist(r.body, url, source_key);
                if (filtered.removed_segments > 0) body_to_check = filtered.text;
            }
            const Playlist pl_clean = (filtered.removed_segments > 0) ? parse_playlist(body_to_check) : pl;
            if (pl_clean.media && !pl_clean.segment.empty()) {
                const std::string seg = join_url(url, pl_clean.segment);
                if (!url_reachable(seg, timeout_ms, ref) &&
                    !url_reachable(seg, timeout_ms, std::string())) {
                    s.kind = 0;
                    return s;
                }
            }
            if (filtered.removed_segments > 0) {
                const std::string local_path = write_clean_m3u8(filtered.text, url);
                if (!local_path.empty()) {
                    s.url = local_path;
                    s.ads_removed = filtered.removed_segments;
                    s.ads_seconds = filtered.removed_seconds;
                    s.ad_evidence = filtered.evidence;
                }
            }
            s.kind = 1;
            return s;
        }
        if (r.ok() && classify(r.body) == 2) {
            for (const std::string& cand : extract_m3u8(r.body, url)) {
                Stream t = resolve_once(cand, url, timeout_ms, source_key, depth + 1);
                if (t.ok()) return t;
            }
        }
        s.kind = probe_url(url, timeout_ms, referer) == 1 ? 1 : 0;
        return s;
    }

    if (is_video_file(url)) {
        s.kind = probe_url(url, timeout_ms, referer);
        return s;
    }

    const int k = probe_url(url, timeout_ms, referer);
    if (k == 1) {
        s.kind = 1;
        return s;
    }
    if (k == 0) return s;

    const Resp r = http_get_text(url, timeout_ms, referer);
    if (!r.ok()) return s;
    if (classify(r.body) == 1) {
        s.kind = 1;
        return s;
    }
    for (const std::string& cand : extract_m3u8(r.body, url)) {
        Stream t = resolve_once(cand, url, timeout_ms, source_key, depth + 1);
        if (t.ok()) return t;
    }
    for (const std::string& frame : extract_frames(r.body, url)) {
        Stream t = resolve_once(frame, url, timeout_ms, source_key, depth + 1);
        if (t.ok()) return t;
    }
    s.kind = 2;
    return s;
}

}  // namespace

void set_ad_filter_enabled(bool on) { g_ad_filter.store(on); }
bool ad_filter_enabled() { return g_ad_filter.load(); }
void set_playback_speed(float speed) {
    if (speed < 0.5f) speed = 0.5f;
    if (speed > 3.0f) speed = 3.0f;
    g_playback_speed.store(speed);
}
float playback_speed() { return g_playback_speed.load(); }

M3u8FilterResult filter_m3u8_playlist(const std::string& body, const std::string& base_url,
                                      const std::string& source_key) {
    auto preserve = [&](const char* reason) {
        M3u8FilterResult res;
        res.text = body;
        res.reason = reason;
        return res;
    };

    std::string orig = body;
    if (orig.size() >= 3 && orig[0] == '\xEF' && orig[1] == '\xBB' && orig[2] == '\xBF')
        orig.erase(0, 3);

    std::vector<std::string> lines;
    for (size_t pos = 0; pos < orig.size();) {
        size_t eol = orig.find('\n', pos);
        if (eol == std::string::npos) eol = orig.size();
        lines.push_back(trim_line(orig.substr(pos, eol - pos)));
        pos = eol + 1;
    }

    bool has_endlist = false;
    for (const std::string& l : lines) {
        if (l == "#EXT-X-ENDLIST") has_endlist = true;
        if (starts_with(l, "#EXT-X-KEY:") &&
            l.find("METHOD=NONE") == std::string::npos &&
            l.find("METHOD=AES-128") == std::string::npos)
            return preserve("encrypted");
        if (starts_with(l, "#EXT-X-SESSION-KEY:")) return preserve("encrypted");
        if (starts_with(l, "#EXT-X-MEDIA:") || starts_with(l, "#EXT-X-STREAM-INF:")) return preserve("master");
        if (starts_with(l, "#EXT-X-PART") || starts_with(l, "#EXT-X-PRELOAD-HINT") ||
            starts_with(l, "#EXT-X-SKIP") || starts_with(l, "#EXT-X-MAP:"))
            return preserve("complex-timeline");
        if (starts_with(l, "#EXT-X-START") || starts_with(l, "#EXT-X-PROGRAM-DATE-TIME") ||
            starts_with(l, "#EXT-X-DATERANGE") || starts_with(l, "#EXT-X-DISCONTINUITY-SEQUENCE"))
            return preserve("anchored-timeline");
        if (starts_with(l, "#EXT-X-BYTERANGE:")) return preserve("byte-range");
        if (!l.empty() && l[0] != '#' && (has_ext(l, ".vtt") || has_ext(l, ".ttml")))
            return preserve("subtitles");
    }
    if (!has_endlist) return preserve("live-or-master");

    struct Seg {
        std::vector<std::string> prefix;
        std::string abs_url;
        std::string dir;
        double duration = 0.0;
        std::string key;
        bool boundary = false;
        int block = 0;
        std::string evidence;
    };

    const SourceAdRule rule = rule_for_source(source_key, base_url);
    std::vector<std::string> header;
    std::vector<Seg> segs;
    std::vector<std::string> pending;
    bool cue = false;
    bool armed = false;
    bool marker = false;
    bool boundary = false;
    int block = 0;
    std::string cur_key;

    for (const std::string& line : lines) {
        if (line.empty()) continue;
        if (starts_with(line, "# ppvod-ad-injected")) {
            armed = true;
            continue;
        }
        if (line == "#EXT-X-DISCONTINUITY") {
            marker = armed;
            armed = false;
            boundary = true;
            ++block;
            pending.push_back(line);
            continue;
        }
        if (line == "#EXT-X-CUE-OUT" || starts_with(line, "#EXT-X-CUE-OUT:")) {
            cue = true;
            continue;
        }
        if (starts_with(line, "#EXT-X-CUE-OUT-CONT")) continue;
        if (starts_with(line, "#EXT-X-CUE-IN")) {
            cue = false;
            continue;
        }
        if (line == "#EXT-X-ENDLIST") continue;
        if (starts_with(line, "#EXT-X-KEY:")) {
            cur_key = rewrite_key_uri(line, base_url);
            continue;
        }
        if (line[0] == '#') {
            if (starts_with(line, "#EXTM3U") || starts_with(line, "#EXT-X-VERSION") ||
                starts_with(line, "#EXT-X-PLAYLIST-TYPE") || starts_with(line, "#EXT-X-MEDIA-SEQUENCE") ||
                starts_with(line, "#EXT-X-TARGETDURATION") ||
                starts_with(line, "#EXT-X-INDEPENDENT-SEGMENTS")) {
                header.push_back(line);
            } else {
                pending.push_back(line);
            }
            continue;
        }

        double dur = -1.0;
        for (const std::string& p : pending) {
            if (starts_with(p, "#EXTINF:")) {
                dur = std::atof(p.c_str() + 8);
                break;
            }
        }
        if (!(dur > 0.0) || !std::isfinite(dur)) return preserve("invalid-duration");

        const std::string abs = join_url(base_url, line);
        if (!starts_with(abs, "http://") && !starts_with(abs, "https://")) return preserve("invalid-uri");

        Seg sg;
        sg.prefix = std::move(pending);
        pending.clear();
        sg.abs_url = abs;
        sg.dir = directory_of(abs);
        sg.duration = dur;
        sg.key = cur_key;
        sg.boundary = boundary;
        boundary = false;
        sg.block = block;

        if (cue) {
            sg.evidence = "cue";
        } else if (marker) {
            sg.evidence = "marker";
        } else {
            const std::string path = pathname_of(abs);
            for (const std::string& ap : rule.ad_paths) {
                if (path.rfind(ap, 0) == 0) {
                    sg.evidence = "path";
                    break;
                }
            }
        }
        segs.push_back(std::move(sg));
    }

    if (cue) return preserve("unclosed-ad-break");
    if (segs.size() < 3) return preserve("short-playlist");

    double total = 0.0;
    for (const auto& sg : segs) total += sg.duration;

    // Evidence 4: Discontinuity-bounded duration fingerprints
    for (const auto& fp : rule.fingerprints) {
        if (fp.empty() || segs.size() < fp.size()) continue;
        for (size_t st = 0; st + fp.size() <= segs.size(); ++st) {
            const size_t en = st + fp.size();
            if (!segs[st].boundary || (en < segs.size() && !segs[en].boundary)) continue;
            bool ok = true;
            for (size_t k = 0; k < fp.size(); ++k) {
                if (std::fabs(segs[st + k].duration - fp[k]) > kFingerprintTolerance) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                for (size_t k = st; k < en; ++k)
                    if (segs[k].evidence.empty()) segs[k].evidence = "fingerprint";
            }
        }
    }

    // Evidence 5: Foreign directory short discontinuity block
    {
        struct BlockInfo {
            double seconds = 0.0;
            std::set<std::string> dirs;
        };
        std::map<int, BlockInfo> blocks;
        std::unordered_map<std::string, double> dir_secs;
        for (const auto& sg : segs) {
            blocks[sg.block].seconds += sg.duration;
            blocks[sg.block].dirs.insert(sg.dir);
            dir_secs[sg.dir] += sg.duration;
        }
        std::string main_dir;
        double main_secs = 0.0;
        for (const auto& kv : dir_secs) {
            if (kv.second > main_secs) {
                main_secs = kv.second;
                main_dir = kv.first;
            }
        }
        if (blocks.size() > 1 && main_secs >= total * kMainShare) {
            for (auto& sg : segs) {
                const auto& binfo = blocks[sg.block];
                if (binfo.seconds <= kForeignBlockMaxSeconds && binfo.dirs.count(main_dir) == 0) {
                    if (sg.evidence.empty()) sg.evidence = "foreign";
                }
            }
        }
    }

    int dropped_count = 0;
    double removed_secs = 0.0;
    std::set<std::string> ev_set;
    for (const auto& sg : segs) {
        if (sg.evidence.empty()) continue;
        ++dropped_count;
        removed_secs += sg.duration;
        ev_set.insert(sg.evidence);
        if (key_is_encrypted(sg.key) && !key_has_explicit_iv(sg.key))
            return preserve("encrypted-implicit-iv");
    }
    if (dropped_count == 0) return preserve("clean-or-unverified");
    if (dropped_count == int(segs.size()) || removed_secs > total * kMaxDropRatio)
        return preserve("safety-limit");

    double run = 0.0;
    for (const auto& sg : segs) {
        run = sg.evidence.empty() ? 0.0 : (run + sg.duration);
        if (run > kMaxRunSeconds) return preserve("ad-block-too-long");
    }

    std::string out;
    out.reserve(orig.size() + 256);
    for (const std::string& h : header) {
        out += h;
        out.push_back('\n');
    }
    bool removed_pending = false;
    bool kept = false;
    std::string emitted_key;
    for (const auto& sg : segs) {
        if (!sg.evidence.empty()) {
            removed_pending = true;
            continue;
        }
        bool has_disc = false;
        for (const std::string& p : sg.prefix)
            if (p == "#EXT-X-DISCONTINUITY") has_disc = true;
        if (removed_pending && kept && !has_disc) out += "#EXT-X-DISCONTINUITY\n";
        if (sg.key != emitted_key) {
            out += sg.key.empty() ? "#EXT-X-KEY:METHOD=NONE\n" : (sg.key + "\n");
            emitted_key = sg.key;
        }
        for (const std::string& p : sg.prefix) {
            out += p;
            out.push_back('\n');
        }
        out += sg.abs_url;
        out.push_back('\n');
        kept = true;
        removed_pending = false;
    }
    for (const std::string& p : pending) {
        out += p;
        out.push_back('\n');
    }
    out += "#EXT-X-ENDLIST\n";

    M3u8FilterResult res;
    res.text = std::move(out);
    res.removed_segments = dropped_count;
    res.removed_seconds = removed_secs;
    res.reason = "filtered";
    for (const std::string& e : ev_set) {
        if (!res.evidence.empty()) res.evidence += ",";
        res.evidence += e;
    }
    return res;
}

Stream resolve_stream(const std::string& url, const std::string& referer, int timeout_ms,
                      const std::string& source_key) {
    return resolve_once(url, referer, timeout_ms, source_key, 0);
}

}  // namespace jy
