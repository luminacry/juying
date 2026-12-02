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
    std::string name;
    std::string pic;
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

struct Source {
    std::string key;
    std::string name;
    std::string api;
    bool enabled = true;
    int latency_ms = -1;
    bool alive = false;
    std::string groups[4];  // 电影 / 剧集 / 综艺 / 动漫，值为逗号分隔的 type_id
};

struct VodPage {
    std::vector<Vod> items;
    int page = 1;
    int pages = 1;
    int total = 0;
    bool ok = false;
    std::string err;
};

// 分类索引：0 全部，1 电影，2 剧集，3 综艺，4 动漫
inline const char* const kCategories[] = {"全部", "电影", "剧集", "综艺", "动漫"};
constexpr int kCategoryCount = 5;

std::string api_base(std::string api);
std::string build_url(const std::string& api, const std::vector<std::pair<std::string, std::string>>& params);

VodPage api_list(const Source& s, int category, int page);
VodPage api_search(const Source& s, const std::string& keyword, int page);
bool api_detail(const Source& s, const std::string& id, Vod& out);
bool api_classes(Source& s, int* latency_ms);

}  // namespace jy
