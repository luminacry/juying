#include "feed.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "json.h"
#include "text.h"

namespace jy {
namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool starts_http(const std::string& s) {
    return s.rfind("http://", 0) == 0 || s.rfind("https://", 0) == 0;
}

std::string html_attribute(const std::string& tag, const std::string& key) {
    const std::string l = lower(tag);
    size_t pos = 0;
    while ((pos = l.find(key, pos)) != std::string::npos) {
        const size_t end = pos + key.size();
        const bool boundary = pos == 0 || std::isspace(static_cast<unsigned char>(l[pos - 1]));
        pos = end;
        if (!boundary) continue;
        while (pos < tag.size() && std::isspace(static_cast<unsigned char>(tag[pos]))) ++pos;
        if (pos == tag.size() || tag[pos++] != '=') continue;
        while (pos < tag.size() && std::isspace(static_cast<unsigned char>(tag[pos]))) ++pos;
        if (pos == tag.size()) break;
        const char quote = tag[pos];
        if (quote != '\'' && quote != '"') continue;
        const size_t close = tag.find(quote, ++pos);
        if (close == std::string::npos) break;
        return trim(strip_html(tag.substr(pos, close - pos)));
    }
    return {};
}

// TVBox 清单常含注释和尾逗号；只清理 JSON 语法外的内容，不执行脚本。
std::string feed_json(const std::string& body) {
    std::string out;
    out.reserve(body.size());
    bool quoted = false;
    for (size_t i = 0; i < body.size(); ++i) {
        const char c = body[i];
        if (quoted && c == '\\' && i + 1 < body.size()) {
            out.push_back(c);
            out.push_back(body[++i]);
            continue;
        }
        if (c == '"') quoted = !quoted;
        if (!quoted && c == '/' && i + 1 < body.size()) {
            if (body[i + 1] == '/') {
                while (i + 1 < body.size() && body[i + 1] != '\n') ++i;
                out.push_back(' ');
                continue;
            }
            if (body[i + 1] == '*') {
                const size_t end = body.find("*/", i + 2);
                if (end == std::string::npos) return {};
                i = end + 1;
                out.push_back(' ');
                continue;
            }
        }
        out.push_back(c);
    }
    quoted = false;
    for (size_t i = 0; i < out.size(); ++i) {
        if (quoted && out[i] == '\\') {
            ++i;
            continue;
        }
        if (out[i] == '"') quoted = !quoted;
        if (quoted || out[i] != ',') continue;
        size_t j = i + 1;
        while (j < out.size() && std::isspace(static_cast<unsigned char>(out[j]))) ++j;
        if (j < out.size() && (out[j] == ']' || out[j] == '}')) out[i] = ' ';
    }
    return out;
}

// 字段名是不是「这里放着一个接口地址」
bool api_key(const std::string& k) {
    const std::string l = lower(k);
    return l == "api" || l == "url" || l == "apiurl" || l == "api_url" || l == "接口" ||
           l == "接口地址" || l == "apiurl_vod";
}

// 字段名是不是「这里是源的名字」
bool name_key(const std::string& k) {
    const std::string l = lower(k);
    return l == "name" || l == "name2" || l == "title" || l == "label" || l == "site" ||
           l == "名称" || l == "源名";
}

int percent_of(const std::string& s) {
    if (s.empty()) return -1;
    int v = 0;
    bool any = false;
    for (char c : s) {
        if (c >= '0' && c <= '9') {
            v = v * 10 + (c - '0');
            any = true;
        }
        if (any && (c == '%' || c == ' ')) break;
    }
    return any ? v : -1;
}

struct Walker {
    std::vector<FeedSite>* out = nullptr;
    int budget = 600;

    void walk(const JVal& v, int depth) {
        if (depth > 6 || budget <= 0) return;
        if (v.is_arr()) {
            for (const JVal& it : v.arr) walk(it, depth + 1);
            return;
        }
        if (!v.is_obj()) return;

        // 当前对象自己是不是一条源
        std::string api;
        for (const auto& kv : v.obj) {
            if (!api_key(kv.first) || kv.second.t != JVal::T::Str) continue;
            const std::string s = trim(kv.second.str);
            if (starts_http(s) && looks_like_cms_api(s)) {
                api = s;
                break;
            }
        }
        if (!api.empty()) {
            FeedSite site;
            site.api = api;
            for (const auto& kv : v.obj) {
                if (site.name.empty() && name_key(kv.first) && kv.second.t == JVal::T::Str)
                    site.name = trim(kv.second.str);
            }
            site.uptime = percent_of(v.s("uptime"));
            if (site.uptime < 0) site.uptime = v.i("uptime_percent", -1);
            site.rating = v.n("rating", 0.0);
            const int rt = v.i("responseTime", v.i("response_ms", v.i("latency", -1)));
            site.response_ms = rt;
            const std::string st = lower(v.s("status"));
            site.marked_down = (st == "down" || st == "offline" || st == "fail" || st == "false");
            if (site.name.empty()) site.name = host_of(api);
            if (--budget > 0) out->push_back(std::move(site));
            // 命中的对象不必再往下钻：它的子对象通常只是详情
            return;
        }
        for (const auto& kv : v.obj) walk(kv.second, depth + 1);
    }
};

}  // namespace

std::vector<FeedLink> parse_feed_catalog(const std::string& body) {
    const std::string l = lower(body);
    std::vector<FeedLink> out;
    std::unordered_set<std::string> seen;
    size_t pos = 0;
    while (out.size() < 128 && (pos = l.find("<tr", pos)) != std::string::npos) {
        const size_t begin = l.find('>', pos);
        if (begin == std::string::npos) break;
        const std::string url = html_attribute(body.substr(pos, begin - pos + 1), "data-url");
        const size_t end = l.find("</tr>", begin);
        pos = begin + 1;
        if (!starts_http(url) || host_of(url).empty() || !seen.insert(url).second) continue;
        if (url.find_first_of("\r\n\t ") != std::string::npos) continue;
        std::string name;
        if (end != std::string::npos) {
            size_t cell = begin;
            while ((cell = l.find("<td", cell)) != std::string::npos && cell < end) {
                const size_t close = l.find('>', cell);
                if (close == std::string::npos || close >= end) break;
                const std::string cls = html_attribute(body.substr(cell, close - cell + 1), "class");
                if (cls.find("td-name") != std::string::npos) {
                    const size_t stop = l.find("</td>", close);
                    if (stop < end) name = strip_html(body.substr(close + 1, stop - close - 1));
                    break;
                }
                cell = close + 1;
            }
        }
        out.push_back({name.empty() ? host_of(url) : name, url});
    }
    return out;
}

bool looks_like_cms_api(const std::string& url) {
    if (!starts_http(url)) return false;
    const std::string l = lower(url);
    const size_t q = l.find_first_of("?#");
    const std::string path = q == std::string::npos ? l : l.substr(0, q);

    // 明确排除：爬虫规则脚本、播放地址、清单自身
    static const char* kBadSuffix[] = {".js", ".py", ".jar", ".json", ".m3u8", ".txt", ".php.js"};
    for (const char* suf : kBadSuffix) {
        const size_t n = std::string(suf).size();
        if (path.size() > n && path.compare(path.size() - n, n, suf) == 0) return false;
    }
    if (path.find("csp_") != std::string::npos || path.find("/lib/") != std::string::npos) return false;
    if (path.find(".m3u") != std::string::npos) return false;

    // 苹果CMS v10 的接口路径：/api.php/provide/vod、/api.php/provide/vod/at/json 等
    if (path.find("provide/vod") != std::string::npos) return true;
    if (path.find("/api.php") != std::string::npos) return true;
    if (path.find("/api/vod") != std::string::npos) return true;
    if (path.size() > 4 && path.compare(path.size() - 4, 4, "/api") == 0) return true;
    return false;
}

std::string host_of(const std::string& url) {
    size_t b = url.find("://");
    b = (b == std::string::npos) ? 0 : b + 3;
    size_t e = url.find_first_of(":/?#", b);
    std::string h = url.substr(b, e == std::string::npos ? std::string::npos : e - b);
    return lower(h);
}

std::vector<FeedSite> parse_feed(const std::string& body, std::string& err) {
    err.clear();
    JVal root;
    if (!json_parse(body, root) && !json_parse(feed_json(body), root)) {
        err = "不是合法 JSON";
        return {};
    }
    std::vector<FeedSite> out;
    Walker w;
    w.out = &out;
    w.walk(root, 0);
    if (out.empty()) err = "清单里没有采集接口";
    return out;
}

std::vector<FeedSite> merge_sites(std::vector<FeedSite> sites, size_t limit, int* dup_dropped) {
    // 先去重：同一主机只留「信息最全」的那条
    std::unordered_map<std::string, size_t> by_host;
    std::vector<FeedSite> uniq;
    int dropped = 0;
    for (auto& s : sites) {
        const std::string h = host_of(s.api);
        if (h.empty()) continue;
        auto it = by_host.find(h);
        if (it == by_host.end()) {
            by_host[h] = uniq.size();
            uniq.push_back(std::move(s));
            continue;
        }
        ++dropped;
        FeedSite& keep = uniq[it->second];
        if (keep.name.empty() || keep.name == h) keep.name = s.name;
        keep.uptime = std::max(keep.uptime, s.uptime);
        keep.rating = std::max(keep.rating, s.rating);
        if (s.response_ms > 0 && (keep.response_ms <= 0 || s.response_ms < keep.response_ms))
            keep.response_ms = s.response_ms;
        keep.marked_down = keep.marked_down && s.marked_down;
    }
    if (dup_dropped) *dup_dropped = dropped;

    std::stable_sort(uniq.begin(), uniq.end(), [](const FeedSite& a, const FeedSite& b) {
        if (a.marked_down != b.marked_down) return !a.marked_down;
        if (a.uptime >= 0 && b.uptime >= 0 && a.uptime != b.uptime) return a.uptime > b.uptime;
        if (a.rating != b.rating) return a.rating > b.rating;
        if (a.response_ms > 0 && b.response_ms > 0 && a.response_ms != b.response_ms)
            return a.response_ms < b.response_ms;
        return false;
    });
    if (uniq.size() > limit) uniq.resize(limit);
    return uniq;
}

}  // namespace jy
