// 播放地址解析：把采集站给的「播放页」拆成播放器能直接打开的流地址。
//
// 现实情况（2026-12 实测 8 个采集站）：
//   · 一部分线路给的是 .m3u8 直链，能直接放；
//   · 一部分给的是 /share/xxx 或 /play/xxx 的网页，里面用 JS 再拼出 m3u8；
//   · 还有一部分直链本身已经 404/403（源过期），换线路才有救。
// 以前把网页地址直接丢给 VLC，结果就是「点了播放什么都没发生」。
#include <cctype>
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

// 看响应体像什么：1 媒体，2 网页，0 空
int classify(const std::string& body) {
    if (body.empty()) return 0;
    // m3u8：允许前面有 BOM / 空行
    size_t i = 0;
    while (i < body.size() && (body[i] == '\xEF' || body[i] == '\xBB' || body[i] == '\xBF' ||
                               body[i] == '\r' || body[i] == '\n' || body[i] == ' '))
        ++i;
    if (body.compare(i, 7, "#EXTM3U") == 0) return 1;
    if (body.find("#EXTINF") != std::string::npos) return 1;

    std::string head = body.substr(0, 512);
    const std::string lh = lower(head);
    // 网页：<head / <!doctype / <html / <meta / <script 都算
    if (!head.empty() && head[0] == '<') return 2;
    if (lh.find("<!doctype") != std::string::npos || lh.find("<html") != std::string::npos ||
        lh.find("<head") != std::string::npos || lh.find("<meta") != std::string::npos ||
        lh.find("<script") != std::string::npos)
        return 2;

    // 常见容器魔数
    if (body.size() > 12 && body.compare(4, 4, "ftyp") == 0) return 1;  // mp4/mov
    if (starts_with(body, "FLV")) return 1;
    if (static_cast<unsigned char>(body[0]) == 0x47) return 1;  // MPEG-TS
    if (starts_with(body, "\x1A\x45\xDF\xA3")) return 1;          // mkv/webm
    return 2;  // 其它文本一律按网页处理，别把 HTML 页塞给播放器
}

std::string origin_of(const std::string& url) {
    const size_t scheme = url.find("://");
    if (scheme == std::string::npos) return std::string();
    const size_t slash = url.find('/', scheme + 3);
    return slash == std::string::npos ? url : url.substr(0, slash);
}

// 从网页里抠出所有 .m3u8 候选。采集站的播放页大多把地址写在 JS 里，
// 外面包着引号/转义斜杠，所以按「往两边扩张到分隔符」来切，比正则稳。
std::vector<std::string> extract_m3u8(const std::string& body, const std::string& page_url) {
    std::vector<std::string> out;
    const std::string lb = lower(body);
    const std::string origin = origin_of(page_url);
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
        // 反转义 json 里的 \/ 与 \u002F
        std::string clean;
        clean.reserve(u.size());
        for (size_t i = 0; i < u.size(); ++i) {
            if (u[i] == '\\' && i + 1 < u.size() && u[i + 1] == '/') {
                clean.push_back('/');
                ++i;
            } else if (u.compare(i, 6, "\\u002F") == 0) {
                clean.push_back('/');
                i += 5;
            } else {
                clean.push_back(u[i]);
            }
        }
        u = clean;

        if (starts_with(u, "//")) u = scheme + u;
        else if (!u.empty() && u[0] == '/') u = origin + u;

        if (starts_with(u, "http://") || starts_with(u, "https://")) {
            bool dup = false;
            for (const auto& x : out)
                if (x == u) { dup = true; break; }
            if (!dup) out.push_back(u);
        }
    }
    return out;
}

bool looks_like_file(const std::string& url) {
    const std::string l = lower(url);
    static const char* kExt[] = {".m3u8", ".mp4", ".flv", ".ts", ".mkv", ".webm", ".m4v", ".mov"};
    for (const char* e : kExt) {
        const size_t n = std::strlen(e);
        if (l.size() >= n && l.compare(l.size() - n, n, e) == 0) return true;
    }
    // 带查询串的也算
    for (const char* e : kExt) {
        if (l.find(e) != std::string::npos) return true;
    }
    return false;
}

Stream resolve_once(const std::string& url, const std::string& referer, int timeout_ms, int depth) {
    Stream s;
    s.url = url;
    s.referer = referer;
    if (url.empty() || depth > 2) return s;

    // 看着像文件：直接探活，不下载整段内容
    if (looks_like_file(url)) {
        const int k = probe_url(url, timeout_ms);
        s.kind = k;
        return s;
    }

    // 网页：抓下来抠 m3u8
    const Resp r = http_get_text(url, timeout_ms);
    if (!r.ok()) {
        s.kind = probe_url(url, timeout_ms) == 1 ? 1 : 0;
        return s;
    }
    const int k = classify(r.body);
    if (k == 1) {
        s.kind = 1;
        return s;
    }
    for (const std::string& cand : extract_m3u8(r.body, url)) {
        Stream t = resolve_once(cand, url, timeout_ms, depth + 1);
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
