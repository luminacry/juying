// 豆瓣榜单：热播推荐 / 院线正在上映 / 豆瓣高分。
//
// 三个数据源形态完全不同：
//   · search_subjects  分页 JSON（page_start），适合"一直往下刷"
//   · rexxar 榜单接口  分页 JSON（start/count + total），新剧热播就靠它
//   · 正在上映         整页 HTML，没有分页
// 所以对上层统一成「第 N 页 + 还有没有下一页」。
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
const char* kMobileReferer = "https://m.douban.com/";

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

std::string pct_encode(const std::string& url) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(url.size() + 8);
    for (unsigned char c : url) {
        if (c >= 0x80) {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 0x0F]);
        } else {
            out.push_back(char(c));
        }
    }
    return out;
}

// 从 "2026 / 中国大陆 / 剧情" 里抠年份
std::string year_of(const std::string& sub) {
    for (size_t i = 0; i + 3 < sub.size(); ++i) {
        if (sub[i] >= '1' && sub[i] <= '2' && sub[i + 1] >= '0' && sub[i + 1] <= '9' &&
            sub[i + 2] >= '0' && sub[i + 2] <= '9' && sub[i + 3] >= '0' && sub[i + 3] <= '9') {
            return sub.substr(i, 4);
        }
    }
    return std::string();
}

// /j/search_subjects：{"subjects":[{"title","rate","cover","url","id"}]}
ChartPage search_subjects(const char* type, const std::string& tag, const char* sort, int start,
                          int limit, std::string& err) {
    ChartPage out;
    std::string url = std::string("https://movie.douban.com/j/search_subjects?type=") + type +
                      "&tag=" + tag + "&sort=" + sort + "&page_limit=" + std::to_string(limit) +
                      "&page_start=" + std::to_string(start);
    const Resp r = http_get_text(pct_encode(url), 15000, kReferer);
    if (!r.ok()) {
        err = r.err.empty() ? ("HTTP " + std::to_string(r.status)) : r.err;
        return out;
    }
    JVal root;
    if (!json_parse(r.body, root)) {
        err = "榜单返回的不是 JSON";
        return out;
    }
    const JVal* subs = root.find("subjects");
    if (!subs || !subs->is_arr()) {
        err = "榜单里没有 subjects 数组";
        return out;
    }
    for (const JVal& it : subs->list()) {
        ChartItem c;
        c.name = trim(it.s("title"));
        c.pic = it.s("cover");
        c.rate = to_rate(it.s("rate"));
        if (c.name.empty()) continue;
        out.items.push_back(std::move(c));
    }
    // 返回条数等于 limit 才认为还有下一页
    out.more = int(out.items.size()) >= limit;
    return out;
}

// rexxar 榜单：/rexxar/api/v2/subject_collection/{id}/items?start=&count=
ChartPage rexxar(const std::string& collection, int start, int count, std::string& err) {
    ChartPage out;
    const std::string url = "https://m.douban.com/rexxar/api/v2/subject_collection/" + collection +
                            "/items?start=" + std::to_string(start) + "&count=" + std::to_string(count) +
                            "&loc_id=108288";
    const Resp r = http_get_text(url, 15000, kMobileReferer);
    if (!r.ok()) {
        err = r.err.empty() ? ("HTTP " + std::to_string(r.status)) : r.err;
        return out;
    }
    JVal root;
    if (!json_parse(r.body, root)) {
        err = "榜单返回的不是 JSON";
        return out;
    }
    const JVal* items = root.find("subject_collection_items");
    if (!items || !items->is_arr()) {
        err = "榜单里没有条目";
        return out;
    }
    for (const JVal& it : items->list()) {
        ChartItem c;
        c.name = trim(it.s("title"));
        if (c.name.empty()) continue;
        const JVal* pic = it.find("pic");
        if (pic) {
            c.pic = pic->s("normal");
            if (c.pic.empty()) c.pic = pic->s("large");
        }
        const JVal* rating = it.find("rating");
        if (rating) c.rate = rating->n("value");
        c.year = trim(it.s("year"));
        const std::string sub = it.s("card_subtitle");
        if (c.year.empty()) c.year = year_of(sub);
        c.remark = trim(it.s("episodes_info"));
        c.badge = it.s("type") == "tv" ? "剧集" : "电影";
        // card_subtitle = "2026 / 中国大陆 / 剧情 古装 / 张黎 / 成毅 林更新"
        std::vector<std::string> parts;
        for (const std::string& p : split(sub, "/")) {
            const std::string t = trim(p);
            if (!t.empty()) parts.push_back(t);
        }
        // 卡片第二行只放「地区 · 类型」，导演/主演留给详情页 —— 一行装不下
        std::string extra;
        for (size_t i = 1; i < parts.size() && i < 3; ++i)
            extra += (extra.empty() ? "" : " · ") + parts[i];
        c.extra = extra;
        out.items.push_back(std::move(c));
    }
    const int total = root.i("total", 0);
    out.more = total > 0 ? (start + int(out.items.size()) < total)
                         : (int(out.items.size()) >= count);
    return out;
}

// 正在上映：/cinema/nowplaying/ 的 HTML，<li data-title data-score data-release> + <img src>
ChartPage nowplaying(std::string& err) {
    ChartPage out;
    const Resp r = http_get_text("https://movie.douban.com/cinema/nowplaying/beijing/", 18000, kReferer);
    if (!r.ok()) {
        err = r.err.empty() ? ("HTTP " + std::to_string(r.status)) : r.err;
        return out;
    }
    const std::string& buf = r.body;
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
        c.badge = "院线";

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
        if (!c.name.empty()) out.items.push_back(std::move(c));
        p = te;
    }
    out.more = false;   // 整页 HTML，没有下一页
    if (out.items.empty()) err = "没解析到正在上映的条目";
    return out;
}

}  // namespace

const char* chart_title(int tab) {
    switch (tab) {
        case 0: return "热播推荐";
        case 1: return "院线热播";
        default: return "豆瓣高分";
    }
}

int chart_page_size(int tab) {
    if (tab == 1) return 0;   // 单页
    return tab == 2 ? 20 : 12;
}

ChartPage chart_fetch_page(int tab, int page, std::string& err) {
    err.clear();
    if (page < 0) page = 0;

    if (tab == 0) {
        // 新剧热播优先：先接「实时热门剧集」，再接 Netflix 电影。
        // 剧集总量 200+，够一直往下刷；电影用来补后面几页。
        const int per = chart_page_size(0);
        ChartPage pg;
        std::string e1, e2;
        ChartPage tv = rexxar("tv_hot", page * per, per, e1);
        ChartPage mv = search_subjects("movie", "Netflix", "recommend", page * per, per, e2);
        for (auto& c : tv.items) {
            if (!c.remark.empty() && c.badge == "剧集") c.badge = "剧集 · " + c.remark;
            pg.items.push_back(std::move(c));
        }
        for (auto& c : mv.items) {
            if (c.badge.empty()) c.badge = "电影";
            pg.items.push_back(std::move(c));
        }
        pg.more = tv.more || mv.more;
        if (pg.items.empty()) err = e1.empty() ? e2 : e1;
        return pg;
    }

    if (tab == 1) return nowplaying(err);

    // 豆瓣高分：这个 tag 只有电影有数据（剧集侧返回空），直接整页电影，按评分排
    const int per = chart_page_size(2);
    ChartPage pg = search_subjects("movie", "豆瓣高分", "rank", page * per, per, err);
    for (auto& c : pg.items) c.badge = "电影";
    return pg;
}

}  // namespace jy
