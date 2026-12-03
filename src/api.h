// 苹果CMS v10 采集接口（maccms8/v10 通用 JSON）的请求构造与解析。
#pragma once

#include <string>
#include <vector>

namespace jy {

struct Episode {
    std::string name;
    std::string url;
};

struct Route {
    std::string name;
    std::vector<Episode> eps;
};

struct Vod {
    std::string src;
    std::string id;
    std::string douban_id;  // 豆瓣条目 ID（用于拉取 16:9 横版高清剧照）
    std::string name;
    std::string pic;
    std::string backdrop;   // 16:9 剧照 URL（Hero 与详情页背景优先使用）
    std::string remarks;
    std::string year;
    std::string area;
    std::string lang;
    std::string type_name;
    std::string actor;
    std::string director;
    std::string content;
    std::string sub;
    std::string time;
    double score = 0.0;
    int total = 0;
    int alt_sources = 1;  // 跨源聚合后被合并了几个源
    std::vector<Route> routes;

    bool has_pic() const { return !pic.empty(); }
    int ep_count() const;
};

// 站点自报的分类（苹果CMS 的 class 树里 type_pid=0 的那一层）
struct SourceCat {
    std::string name;  // 站点自己的名字：电影 / 连续剧 / 综艺 / 动漫 / 纪录片 …
    std::string ids;   // 逗号分隔的 type_id（含子分类），直接当 t 参数
};

struct Source {
    std::string key;
    std::string name;
    std::string api;
    bool enabled = true;
    int latency_ms = -1;
    bool alive = false;
    // 实测战绩：接口通不代表片子放得出来（采集站经常接口活着、CDN 全死）。
    // 只统计「真的把播放器拉起来」的次数，用来把死源排到后面。
    int play_ok = 0;
    int play_fail = 0;
    // 每个站的分类名和数量都不一样，写死"电影/剧集/综艺/动漫"必然有一半点不动
    // （点了不支持的分类等于不带 t 参数，返回的还是全部）。所以按站点自报的来。
    std::vector<SourceCat> cats;
};

struct VodPage {
    std::vector<Vod> items;
    int page = 1;
    int pages = 1;
    int total = 0;
    bool ok = false;
    std::string err;
};

// 分类索引：0 表示全部，其余对应 current_source->cats[i-1]

std::string api_base(std::string api);
std::string build_url(const std::string& api, const std::vector<std::pair<std::string, std::string>>& params);

// 明显不该出现在聚合播放器里的内容（伦理/福利/写真/脏站/博彩引流）。
// 片名、分类名、源站名、域名都过一遍这个判定。
bool is_adult_text(const std::string& text);
bool is_adult_source(const std::string& name, const std::string& api_url);

// 可选隐藏「电影解说 / 预告片」噪音条目
void set_hide_commentary(bool on);
bool hide_commentary();
bool is_noise_vod(const std::string& name, const std::string& type_name, const std::string& remarks);

VodPage api_list(const Source& s, int category, int page);
VodPage api_search(const Source& s, const std::string& keyword, int page);
bool api_detail(const Source& s, const std::string& id, Vod& out);
bool api_classes(Source& s, int* latency_ms);

}  // namespace jy
