#include "douban.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "json.h"
#include "platform.h"
#include "text.h"

namespace jy {
namespace {

const char* kReferer = "https://movie.douban.com/";

std::string html_unescape(std::string s) {
    struct Ent {
        const char* from;
        const char* to;
    };
    static const Ent kEnts[] = {{"&amp;", "&"},  {"&quot;", "\""}, {"&#39;", "'"}, {"&apos;", "'"},
                                {"&lt;", "<"},   {"&gt;", ">"},    {"&nbsp;", " "}};
    for (const auto& e : kEnts) {
        size_t p = 0;
        while ((p = s.find(e.from, p)) != std::string::npos) {
            s.replace(p, std::string(e.from).size(), e.to);
            p += std::string(e.to).size();
        }
    }
    return s;
}

std::string attr(const std::string& buf, size_t from, const char* key, size_t limit) {
    const std::string pat = std::string(key) + "=\"";
    const size_t p = buf.find(pat, from);
    if (p == std::string::npos || p > from + limit) return std::string();
    const size_t b = p + pat.size();
    const size_t e = buf.find('"', b);
    if (e == std::string::npos) return std::string();
    return html_unescape(buf.substr(b, e - b));
}

double to_rate(const std::string& s) {
    if (s.empty()) return 0.0;
    const double d = std::atof(s.c_str());
    return (d > 0.05 && d <= 10.0) ? d : 0.0;
}

// /j/search_subjects：{"subjects":[{"title","rate","cover","url","id"}]}
std::vector<ChartItem> fetch_subjects(const char* type, const char* tag, const char* sort,
                                      std::string& err) {
    std::string url = std::string("https://movie.douban.com/j/search_subjects?type=") + type +
                      "&tag=" + tag + "&sort=" + sort + "&page_limit=24&page_start=0";
    // 标签里是中文，URL 必须百分号转义
    std::string enc;
    for (unsigned char c : url) {
        if (c >= 0x80) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "%%%02X", c);
            enc += buf;
        } else {
            enc.push_back(char(c));
        }
    }
    const Resp r = http_get_text(enc, 15000, kReferer);
    if (!r.ok()) {
        err = r.err.empty() ? ("HTTP " + std::to_string(r.status)) : r.err;
        return {};
    }
    JVal root;
    if (!json_parse(r.body, root)) {
        err = "榜单返回的不是 JSON";
        return {};
    }
    const JVal* subs = root.find("subjects");
    if (!subs || !subs->is_arr()) {
        err = "榜单里没有 subjects 数组";
        return {};
    }
    std::vector<ChartItem> out;
    for (const JVal& it : subs->list()) {
        ChartItem c;
        c.name = trim(it.s("title"));
        c.pic = it.s("cover");
        c.rate = to_rate(it.s("rate"));
        if (c.name.empty()) continue;
        // s_ratio 只有 270×399，够列表用；换成 m_ratio 清晰些但体积翻三倍
        out.push_back(std::move(c));
    }
    if (out.empty()) err = "榜单是空的";
    return out;
}

// 正在上映：/cinema/nowplaying/ 的 HTML，<li data-title data-score data-release> + <img src>
std::vector<ChartItem> fetch_nowplaying(std::string& err) {
    const Resp r = http_get_text("https://movie.douban.com/cinema/nowplaying/beijing/", 18000, kReferer);
    if (!r.ok()) {
        err = r.err.empty() ? ("HTTP " + std::to_string(r.status)) : r.err;
        return {};
    }
    const std::string& buf = r.body;
    std::vector<ChartItem> out;
    size_t p = 0;
    while (true) {
        p = buf.find("data-title=\"", p);
        if (p == std::string::npos) break;
        const size_t tb = p + 12;
        const size_t te = buf.find('"', tb);
        if (te == std::string::npos) break;

        ChartItem c;
        c.name = html_unescape(buf.substr(tb, te - tb));
        c.rate = to_rate(attr(buf, te, "data-score", 600));
        c.year = attr(buf, te, "data-release", 600);
        std::string region = attr(buf, te, "data-region", 600);
        std::string actors = attr(buf, te, "data-actors", 900);
        if (!region.empty()) c.extra = region;
        if (!actors.empty() && actors != "未知") c.extra += (c.extra.empty() ? "" : " · ") + actors;

        // 海报：紧接着的 <img src="…">。豆瓣的图必须带 Referer，否则 403。
        const size_t img = buf.find("<img", te);
        if (img != std::string::npos && img < te + 2000) {
            c.pic = attr(buf, img, "src", 1200);
            // 只保留列表尺寸（约 270×399）：大图 230KB，一屏 20 张顶不住
            if (!c.pic.empty() && c.pic.find("s_ratio") == std::string::npos) {
                const size_t vp = c.pic.find("/view/photo/");
                if (vp != std::string::npos)
                    c.pic.insert(vp + std::string("/view/photo/").size(),
                                 c.pic.compare(vp + 12, 1, "p") == 0 ? "s_ratio_poster/" : "");
            }
        }
        if (!c.name.empty()) out.push_back(std::move(c));
        p = te;
    }
    if (out.empty()) err = "没解析到正在上映的条目";
    return out;
}

}  // namespace

const char* chart_title(int tab) {
    switch (tab) {
        case 0: return "Netflix 热播";
        case 1: return "院线热播";
        default: return "豆瓣高分";
    }
}

std::vector<ChartItem> chart_fetch(int tab, std::string& err) {
    err.clear();
    if (tab == 0) {
        // Netflix 的电影和剧分开两个标签，合并展示
        std::vector<ChartItem> out = fetch_subjects("movie", "Netflix", "recommend", err);
        std::string err2;
        std::vector<ChartItem> tv = fetch_subjects("tv", "Netflix", "recommend", err2);
        out.insert(out.end(), tv.begin(), tv.end());
        if (out.empty()) err = err.empty() ? err2 : err;
        return out;
    }
    if (tab == 1) return fetch_nowplaying(err);
    return fetch_subjects("movie", "豆瓣高分", "rank", err);
}

}  // namespace jy
