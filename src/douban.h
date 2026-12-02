// 豆瓣榜单：热播推荐 / 院线正在上映 / 豆瓣高分。
// 只用来"发现"，点击后仍走采集源播放 —— 榜单本身不提供片源。
#pragma once

#include <string>
#include <vector>

namespace jy {

struct ChartItem {
    std::string name;
    std::string pic;
    std::string year;
    std::string extra;   // 地区 / 主演等一句话
    std::string badge;   // 剧集 / 电影（卡片角标）
    std::string remark;  // 集数或上映信息
    double rate = 0.0;
};

// 一页榜单。more=false 表示已经到底，可以停止下滑加载。
struct ChartPage {
    std::vector<ChartItem> items;
    bool more = false;
};

constexpr int kChartTabs = 3;
const char* chart_title(int tab);

// 每页条数（各榜单略有不同，用这个函数取，避免调用方写死）。
int chart_page_size(int tab);

// 拉第 page 页（从 0 开始）。失败时 err 非空、items 为空。
ChartPage chart_fetch_page(int tab, int page, std::string& err);

}  // namespace jy
