// 界面：一套源码两种形态。宽屏是侧栏 + 网格，窄屏是底栏 + 单列，
// 断点取 760 逻辑像素（手机竖屏 ~390，平板 ~800）。
#pragma once

#include "aino.hpp"
#include "app.h"

namespace jy {

struct UiState {
    int lib_tab = 0;
    int applied_theme = -1;
    std::string new_name;
    std::string new_api;
    std::string tip;
    float search_due = -1.0f;
    bool detail_expanded = false;
    std::string detail_key;  // 当前详情页对应的片，换了就收起简介
    // 换了片/换了源/换了分类就把滚动位置归零，否则新内容会被旧偏移顶掉，
    // 看起来像"点了没反应"或者"页面是空的"。
    bool reset_scroll = false;
    std::string view_key;
};

// 每帧调用；内部会锁 app.mu 并在结束时按需唤醒重绘。
void draw_app(aino::Ui& ui, App& app, aino::Window& win, UiState& st);

}  // namespace jy
