// 播放地址解析：把采集站给的「播放页」拆成播放器能直接打开的流地址。
//
// 现实情况（2026-12 实测）：
//   · 一部分线路给的是 .m3u8 直链，能直接放；
//   · 一部分给的是 /share/xxx 或 /play/xxx 的网页，里面用 JS 再拼出 m3u8；
//   · 有的站把播放器塞在 iframe 里，或者给的是 master playlist；
//   · 还有一部分直链本身已经 404/403（源过期），换线路才有救。
//
// 关键的一条经验：**播放列表能下载 ≠ 能播**。分片 403/404 时播放器一片黑，
// 用户只会说"播放不了"。所以这里除了看 #EXTM3U，还会取第一个分片验一次；
// 验不过就换下一条线路，别把死链交给播放器。
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "platform.h"

namespace jy {
namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool starts_with(const std::string& s, const char* p) {
    const size_t n = std::strlen(p);
    return s.size() >= n && std::memcmp(s.data(), p, n) == 0;
}

std::string origin_of(const std::string& url) {
    const size_t scheme = url.find("://");
    if (scheme == std::string::npos) return std::string();
    const size_t slash = url.find('/', scheme + 3);
    return slash == std::string::npos ? url : url.substr(0, slash);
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
    // 处理 ../（播放列表路径 http://h/a/b/index.m3u8 + ../x.ts）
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

// 从网页里抠出所有 .m3u8 候选。采集站的播放页大多把地址写在 JS 里，
// 外面包着引号/转义斜杠，所以按「往两边扩张到分隔符」来切，比正则稳。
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

// 有些站把播放器放 iframe 里（<iframe src="//player.xx/?url=...">）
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

// 播放列表里我们关心的几件事
struct Playlist {
    bool master = false;
    bool media = false;
    std::string variant;  // master：码率最高的子播放列表
    std::string segment;  // media：第一个分片
};

Playlist parse_playlist(const std::string& body) {
    Playlist pl;
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos < body.size()) {
        size_t eol = body.find('\n', pos);
        if (eol == std::string::npos) eol = body.size();
        std::string line = body.substr(pos, eol - pos);
        pos = eol + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
            line.pop_back();
        lines.push_back(std::move(line));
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

Stream resolve_once(const std::string& url, const std::string& referer, int timeout_ms, int depth) {
    Stream s;
    s.url = url;
    s.referer = referer;
    if (url.empty() || depth > 3) return s;

    // ---- m3u8：下载播放列表，必要时挑子列表，再验一个分片 ----
    if (is_playlist_url(url)) {
        const Resp r = http_get_text(url, timeout_ms, referer);
        if (r.ok() && r.body.find("#EXTM3U") != std::string::npos) {
            const Playlist pl = parse_playlist(r.body);
            const std::string ref = referer.empty() ? url : referer;
            if (pl.master && !pl.variant.empty()) {
                Stream t = resolve_once(join_url(url, pl.variant), ref, timeout_ms, depth + 1);
                if (t.ok()) return t;
                // 子列表不通就退回主列表，播放器自己也会挑
            }
            if (pl.media && !pl.segment.empty()) {
                const std::string seg = join_url(url, pl.segment);
                if (!url_reachable(seg, timeout_ms, ref) &&
                    !url_reachable(seg, timeout_ms, std::string())) {
                    s.kind = 0;   // 列表能下但分片是死的，别交给播放器
                    return s;
                }
            }
            s.kind = 1;
            return s;
        }
        // 地址里带 m3u8 但返回的不是播放列表：
        // 可能是 mp4（探一次），也可能是「?url=xxx.m3u8」这种播放页（继续往下抠）。
        if (r.ok() && classify(r.body) == 2) {
            for (const std::string& cand : extract_m3u8(r.body, url)) {
                Stream t = resolve_once(cand, url, timeout_ms, depth + 1);
                if (t.ok()) return t;
            }
        }
        s.kind = probe_url(url, timeout_ms, referer) == 1 ? 1 : 0;
        return s;
    }

    // ---- 看着就是视频文件：直接探活，不下载整段内容 ----
    if (is_video_file(url)) {
        s.kind = probe_url(url, timeout_ms, referer);
        return s;
    }

    // ---- 其它：先便宜地探一下，避免把一个视频当网页整个下载 ----
    const int k = probe_url(url, timeout_ms, referer);
    if (k == 1) {
        s.kind = 1;
        return s;
    }
    if (k == 0) return s;

    // ---- 网页（share/play 解析页）：抓下来抠地址 ----
    const Resp r = http_get_text(url, timeout_ms, referer);
    if (!r.ok()) return s;
    if (classify(r.body) == 1) {
        s.kind = 1;   // 直接把 m3u8 内容吐在这个地址上
        return s;
    }
    // 抠到地址之后，referer 就是这张网页本身 —— 多数防盗链认它
    for (const std::string& cand : extract_m3u8(r.body, url)) {
        Stream t = resolve_once(cand, url, timeout_ms, depth + 1);
        if (t.ok()) return t;
    }
    for (const std::string& frame : extract_frames(r.body, url)) {
        Stream t = resolve_once(frame, url, timeout_ms, depth + 1);
        if (t.ok()) return t;
    }
    s.kind = 2;
    return s;
}

}  // namespace

Stream resolve_stream(const std::string& url, const std::string& referer, int timeout_ms) {
    return resolve_once(url, referer, timeout_ms, 0);
}

}  // namespace jy
