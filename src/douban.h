// 豆瓣榜单（热播推荐 / 院线正在上映 / 豆瓣高分 / 热门动漫）+ Bangumi 每日新番放送表（参考 Kazumi）。
// 只用来"发现"，点击后仍走纯净采集源并发竞速播放 —— 榜单本身不提供片源。
#pragma once

#include <string>
#include <vector>

namespace jy {

struct ChartItem {
    std::string douban_id;  // 豆瓣条目 ID（用于获取 16:9 高清剧照）
    std::string name;
    std::string alias;      // 备用原名（如日文番名，用于跨源搜索兜底）
    std::string pic;
    std::string backdrop;   // 16:9 横版高清剧照
    std::string year;
    std::string extra;      // 地区 / 类型等一句话
    std::string badge;      // 剧集 / 电影 / 番剧 / 综艺 / 纪录片
    std::string remark;     // 集数或上映信息
    double rate = 0.0;
};

// 一页榜单。more=false 表示已经到底，可以停止下滑加载。
struct ChartPage {
    std::vector<ChartItem> items;
    bool more = false;
};

constexpr int kChartTabs = 4;
const char* chart_title(int tab);

// 每页条数（各榜单略有不同，用这个函数取，避免调用方写死）。
int chart_page_size(int tab);

// 拉第 page 页（从 0 开始）。失败时 err 非空、items 为空。
ChartPage chart_fetch_page(int tab, int page, std::string& err);

// 豆瓣 Rexxar 精选货架（首页/频道驱动：tv_hot / movie_latest / tv_animation / tv_variety_show / tv_documentary）
ChartPage douban_fetch_collection(const std::string& collection, int start, int count, std::string& err);

// 解析 Rexxar 货架响应，兼容 cover 字符串和新版 cover.url 图片结构。
ChartPage parse_douban_collection(const std::string& body, const std::string& collection,
                                  int start, int count, std::string& err);

// 按豆瓣 ID 挑一张最接近 16:9 的高清横版剧照（width >= 600 && width > height），失败返回空串。
std::string douban_fetch_still(const std::string& douban_id);

// Bangumi 每日放送表：days[0..6] 依次对应 周一..周日
struct BangumiDay {
    int weekday = 1;  // 1..7 (Mon..Sun)
    std::string label;
    std::vector<ChartItem> items;
};

bool bangumi_fetch_calendar(std::vector<BangumiDay>& out, std::string& err);

}  // namespace jy
