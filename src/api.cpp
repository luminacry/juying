#include "api.h"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "json.h"
#include "platform.h"
#include "text.h"

namespace jy {
namespace {

Vod parse_vod(const JVal& v, const std::string& src) {
    Vod out;
    out.src = src;
    out.id = v.s("vod_id");
    out.name = v.s("vod_name");
    out.pic = v.s("vod_pic");
    if (out.pic.empty()) out.pic = v.s("vod_pic_thumb");
    out.remarks = v.s("vod_remarks");
    out.year = v.s("vod_year");
    out.area = v.s("vod_area");
    out.lang = v.s("vod_lang");
    out.type_name = v.s("type_name");
    out.actor = v.s("vod_actor");
    out.director = v.s("vod_director");
    out.sub = v.s("vod_sub");
    out.time = v.s("vod_time");
    out.score = v.n("vod_score");
    out.total = v.i("vod_total");
    out.content = strip_html(v.s("vod_content"));
    if (out.content.empty()) out.content = strip_html(v.s("vod_blurb"));
    if (out.name.empty()) out.id.clear();
    return out;
}

// "第01集$url#第02集$url" + "线路A$$$线路B" → routes
void parse_routes(const std::string& from, const std::string& url_field, Vod& v) {
    const std::vector<std::string> names = split(from, "$$$");
    const std::vector<std::string> blocks = split(url_field, "$$$");
    for (size_t i = 0; i < blocks.size(); ++i) {
        if (trim(blocks[i]).empty()) continue;
        Route r;
        r.name = i < names.size() ? trim(names[i]) : ("线路" + std::to_string(i + 1));
        if (r.name.empty()) r.name = "线路" + std::to_string(i + 1);
        for (const std::string& row : split(blocks[i], "#")) {
            if (trim(row).empty()) continue;
            const size_t sep = row.find('$');
            if (sep == std::string::npos) {
                if (starts_with(row, "http")) r.eps.push_back({std::string("正片"), trim(row)});
                continue;
            }
            Episode e;
            const std::string name = row.substr(0, sep);
            e.name = trim(name.empty() ? std::string("正片") : name);
            e.url = trim(row.substr(sep + 1));
            // 少数站把多段地址塞进一格，取第一段
            if (const size_t extra = e.url.find('#'); extra != std::string::npos) e.url = e.url.substr(0, extra);
            if (!e.url.empty()) r.eps.push_back(std::move(e));
        }
        if (!r.eps.empty()) v.routes.push_back(std::move(r));
    }
}

int classify(const std::string& name) {
    if (name.find("伦理") != std::string::npos || name.find("福利") != std::string::npos ||
        name.find("写真") != std::string::npos || name.find("里番") != std::string::npos ||
        name.find("成人") != std::string::npos)
        return -1;
    if (name.find("解说") != std::string::npos) return -1;
    if (name.find("综艺") != std::string::npos) return 3;
    if (name.find("动漫") != std::string::npos || name.find("动画") != std::string::npos) return 4;
    if (name.find("短剧") != std::string::npos) return 2;
    if (name.find("剧") != std::string::npos) return 2;
    if (name.find("电影") != std::string::npos) return 1;
    return -1;
}

}  // namespace

int Vod::ep_count() const {
    int n = 0;
    for (const auto& r : routes) n += int(r.eps.size());
    return n;
}

std::string api_base(std::string api) {
    api = trim(api);
    while (!api.empty() && api.back() == '/') api.pop_back();
    return api;
}

std::string build_url(const std::string& api, const std::vector<std::pair<std::string, std::string>>& params) {
    std::string url = api_base(api);
    char sep = url.find('?') == std::string::npos ? '?' : '&';
    for (const auto& p : params) {
        url.push_back(sep);
        url += p.first;
        url.push_back('=');
        url += url_encode(p.second);
        sep = '&';
    }
    return url;
}

VodPage api_list(const Source& s, int category, int page) {
    VodPage out;
    out.page = page;
    std::vector<std::pair<std::string, std::string>> params{{"ac", "detail"}, {"pg", std::to_string(page)}};
    if (category > 0 && category < kCategoryCount && !s.groups[category - 1].empty())
        params.emplace_back("t", s.groups[category - 1]);

    const Resp r = http_get_text(build_url(s.api, params));
    if (!r.ok()) {
        out.err = r.err.empty() ? ("HTTP " + std::to_string(r.status)) : r.err;
        return out;
    }
    JVal root;
    if (!json_parse(r.body, root)) {
        out.err = "返回不是合法 JSON";
        return out;
    }
    const JVal* list = root.find("list");
    if (!list || !list->is_arr()) {
        out.err = "没有 list 字段";
        return out;
    }
    for (const JVal& item : list->arr) {
        Vod v = parse_vod(item, s.key);
        if (!v.id.empty()) out.items.push_back(std::move(v));
    }
    out.total = root.i("total");
    out.pages = root.i("pagecount", 0);
    if (out.pages <= 0 && out.total > 0) out.pages = (out.total + 19) / 20;
    out.ok = true;
    return out;
}

VodPage api_search(const Source& s, const std::string& keyword, int page) {
    VodPage out;
    out.page = page;
    const Resp r = http_get_text(build_url(s.api, {{"ac", "detail"},
                                                   {"wd", keyword},
                                                   {"pg", std::to_string(page)}}));
    if (!r.ok()) {
        out.err = r.err.empty() ? ("HTTP " + std::to_string(r.status)) : r.err;
        return out;
    }
    JVal root;
    if (!json_parse(r.body, root)) {
        out.err = "返回不是合法 JSON";
        return out;
    }
    const JVal* list = root.find("list");
    if (!list || !list->is_arr()) {
        out.err = "没有 list 字段";
        return out;
    }
    for (const JVal& item : list->arr) {
        Vod v = parse_vod(item, s.key);
        if (!v.id.empty()) out.items.push_back(std::move(v));
    }
    out.total = root.i("total");
    out.pages = root.i("pagecount", 1);
    out.ok = true;
    return out;
}

bool api_detail(const Source& s, const std::string& id, Vod& out) {
    const Resp r = http_get_text(build_url(s.api, {{"ac", "detail"}, {"ids", id}}));
    if (!r.ok()) return false;
    JVal root;
    if (!json_parse(r.body, root)) return false;
    const JVal* list = root.find("list");
    if (!list || !list->is_arr() || list->arr.empty()) return false;
    const JVal& item = list->arr.front();
    Vod v = parse_vod(item, s.key);
    if (v.id.empty()) return false;
    parse_routes(item.s("vod_play_from"), item.s("vod_play_url"), v);
    out = std::move(v);
    return true;
}

bool api_classes(Source& s, int* latency_ms) {
    const Resp r = http_get_text(build_url(s.api, {{"ac", "list"}, {"pg", "1"}}), 12000);
    if (latency_ms) *latency_ms = -1;
    s.alive = false;
    for (auto& g : s.groups) g.clear();
    if (!r.ok()) {
        s.latency_ms = -1;
        return false;
    }
    JVal root;
    if (!json_parse(r.body, root)) {
        s.latency_ms = -1;
        return false;
    }
    s.alive = true;
    s.latency_ms = 0;

    const JVal* cls = root.find("class");
    if (!cls || !cls->is_arr()) {
        // 有的站 ac=list 不给 class，但能出列表 —— 只当"可用、无分类"
        return true;
    }
    std::map<int, std::string> parents;
    std::map<int, std::vector<int>> children;
    for (const JVal& c : cls->arr) {
        const int id = c.i("type_id");
        const int pid = c.i("type_pid");
        const std::string name = c.s("type_name");
        if (id <= 0) continue;
        if (pid == 0) parents[id] = name;
        else children[pid].push_back(id);
    }
    for (const auto& kv : parents) {
        const int cat = classify(kv.second);
        if (cat < 0) continue;
        const auto it = children.find(kv.first);
        std::string ids;
        if (it != children.end() && !it->second.empty()) {
            for (int id : it->second) {
                if (!ids.empty()) ids.push_back(',');
                ids += std::to_string(id);
            }
        } else {
            ids = std::to_string(kv.first);
        }
        if (s.groups[cat - 1].empty()) s.groups[cat - 1] = ids;
    }
    return true;
}

}  // namespace jy
