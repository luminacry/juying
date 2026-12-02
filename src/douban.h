// 豆瓣榜单：Netflix 热播 / 院线正在上映 / 豆瓣高分。
// 只用来"发现"，点击后仍走采集源播放 —— 榜单本身不提供片源。
#pragma once

#include <string>
#include <vector>

namespace jy {

struct ChartItem {
    std::string name;
    std::string pic;
    std::string year;
    std::string extra;  // 地区 / 主演等一句话
    double rate = 0.0;
};

constexpr int kChartTabs = 3;
const char* chart_title(int tab);

// 拉取某个榜单。失败时 err 非空、返回空。
std::vector<ChartItem> chart_fetch(int tab, std::string& err);

}  // namespace jy
