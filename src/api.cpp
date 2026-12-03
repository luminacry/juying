#include "api.h"

#include <algorithm>
#include <atomic>
#include <cctype>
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

std::atomic<bool> g_hide_commentary{true};

// 采集站的“全部”与野生源清单里混着大量伦理/福利/色情/博彩引流内容。
// 参考 PandaTv src/main/adult.ts 并扩展繁简体、脏站名与小广告引流词。
bool is_adult(const std::string& text) {
    if (text.empty()) return false;
    static const char* kWords[] = {
        // 成人货架与繁简变体（对齐 PandaTv adult.ts）
        "伦理", "倫理", "三级", "三級", "情色", "色情", "成人", "福利", "写真", "寫真",
        "里番", "裏番", "肉番", "无码", "無碼", "有码", "有碼", "擦边", "擦邊",
        // 脏站 / 色情厂牌 / 诱导词
        "自拍", "偷拍", "麻豆", "果冻传媒", "果凍傳媒", "糖心", "星空传媒", "天美传媒",
        "蜜桃传媒", "主播", "私房", "色欲", "淫", "裸", "黄色", "黃色", "黄仓库",
        "老色", "玉兔", "辣椒", "奶香", "森林资源", "细胞网", "黄播", "色播", "草榴",
        "撸", "約啪", "约啪", "约炮", "探花", "裸聊", "同城约", "嫩模", "少妇", "丝袜",
        "欧美色", "日韩色", "国产自拍", "中文字幕av", "porn", "hentai", "jav", "xxx",
        // 博彩/黄色小广告垃圾引流
        "新葡京", "澳门葡京", "澳门威尼斯", "威尼斯人", "太阳城", "博彩", "荷官", "网赌"
    };
    std::string low = text;
    for (char& c : low) c = char(std::tolower(static_cast<unsigned char>(c)));
    for (const char* w : kWords)
        if (low.find(w) != std::string::npos) return true;
    // 独立单词边界的 "av"（避免误杀 avatar / wave / marvel / brave）
    for (size_t pos = 0; (pos = low.find("av", pos)) != std::string::npos; pos += 2) {
        const bool left_ok = (pos == 0) || !std::isalpha(static_cast<unsigned char>(low[pos - 1]));
        const bool right_ok = (pos + 2 >= low.size()) || !std::isalpha(static_cast<unsigned char>(low[pos + 2]));
        if (left_ok && right_ok) return true;
    }
    return false;
}

bool is_noise_entry(const std::string& name, const std::string& type_name, const std::string& remarks) {
    if (!g_hide_commentary.load()) return false;
    static const char* kNoise[] = {"电影解说", "電影解說", "解说", "预告片", "預告片", "花絮", "抢先版"};
    for (const char* w : kNoise) {
        if (type_name.find(w) != std::string::npos || name.find(w) != std::string::npos ||
            remarks.find(w) != std::string::npos)
            return true;
    }
    return false;
}

int classify(const std::string& name) {
    if (is_adult(name)) return -1;
    if (name.find("解说") != std::string::npos || name.find("解說") != std::string::npos) return -1;
    if (name.find("综艺") != std::string::npos || name.find("綜藝") != std::string::npos) return 3;
    if (name.find("动漫") != std::string::npos || name.find("动画") != std::string::npos) return 4;
    if (name.find("短剧") != std::string::npos) return 2;
    if (name.find("剧") != std::string::npos || name.find("劇") != std::string::npos) return 2;
    if (name.find("电影") != std::string::npos || name.find("電影") != std::string::npos) return 1;
    return -1;
}

}  // namespace

bool is_adult_text(const std::string& text) { return is_adult(text); }
bool is_adult_source(const std::string& name, const std::string& api_url) {
    if (is_adult(name) || is_adult(api_url)) return true;
    static const char* kBadHosts[] = {
        "laose", "yutu", "lajiao", "naixiang", "senlin", "xibao", "huangcang",
        "sebo", "madou", "avzy", "ckzy", "fhzy", "ddzy", "lbzy"
    };
    std::string low = api_url;
    for (char& c : low) c = char(std::tolower(static_cast<unsigned char>(c)));
    for (const char* h : kBadHosts)
        if (low.find(h) != std::string::npos) return true;
    return false;
}

void set_hide_commentary(bool on) { g_hide_commentary.store(on); }
bool hide_commentary() { return g_hide_commentary.load(); }
bool is_noise_vod(const std::string& name, const std::string& type_name, const std::string& remarks) {
    return is_noise_entry(name, type_name, remarks);
}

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
    if (category > 0 && category <= int(s.cats.size()) && !s.cats[size_t(category - 1)].ids.empty())
        params.emplace_back("t", s.cats[size_t(category - 1)].ids);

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
        if (v.id.empty()) continue;
        if (is_adult(v.type_name) || is_adult(v.name) || is_adult(v.remarks)) continue;
        if (is_noise_entry(v.name, v.type_name, v.remarks)) continue;
        out.items.push_back(std::move(v));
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
        if (v.id.empty()) continue;
        if (is_adult(v.type_name) || is_adult(v.name) || is_adult(v.remarks)) continue;
        if (is_noise_entry(v.name, v.type_name, v.remarks)) continue;
        out.items.push_back(std::move(v));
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
    s.cats.clear();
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
    // 按站点返回的顺序收集顶层分类；子分类并入父分类的 t 参数
    std::map<int, std::string> name_of;
    std::map<int, std::vector<int>> children;
    std::vector<int> order;
    for (const JVal& c : cls->arr) {
        const int id = c.i("type_id");
        const int pid = c.i("type_pid");
        const std::string name = trim(c.s("type_name"));
        if (id <= 0 || name.empty()) continue;
        if (pid == 0) {
            if (!name_of.count(id)) order.push_back(id);
            name_of[id] = name;
        } else {
            children[pid].push_back(id);
        }
    }
    for (int id : order) {
        // 过滤掉明显不该出现在聚合播放器里的顶层分类
        const std::string& cn = name_of[id];
        if (is_adult(cn)) continue;
        const bool looks_ok = classify(cn) >= 0 || cn.find("片") != std::string::npos ||
                              cn.find("剧") != std::string::npos ||
                              cn.find("秀") != std::string::npos ||
                              cn.find("漫") != std::string::npos ||
                              cn.find("纪录") != std::string::npos;
        if (!looks_ok) continue;
        SourceCat cat;
        cat.name = name_of[id];
        const auto it = children.find(id);
        if (it != children.end() && !it->second.empty()) {
            for (int cid : it->second) {
                if (!cat.ids.empty()) cat.ids.push_back(',');
                cat.ids += std::to_string(cid);
            }
        } else {
            cat.ids = std::to_string(id);
        }
        s.cats.push_back(std::move(cat));
        if (s.cats.size() >= 12) break;
    }
    return true;
}

}  // namespace jy
