// 界面：一套源码两种形态。宽屏是侧栏 + 网格，窄屏是底栏 + 单列，
// 断点取 760 逻辑像素（手机竖屏 ~390，平板 ~800）。
#pragma once

#include <string>
#include <unordered_map>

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

    // ---- 滚动 ----
    // 每个「视图」记一份偏移：从详情返回列表时要回到原来看的位置，
    // 而换源/换分类/换片这种「同一页换了内容」才归零。
    std::string view_key;
    std::unordered_map<std::string, float> scroll_mem;
    float restore_to = -1.0f;  // >=0：本帧把滚动区设到这个位置后清掉
    float last_offset = 0.0f;
    std::string anim_key;
    float anim = 0.0f;
    // 兼容旧调用：某些页面仍用这个标记要求归零
    bool reset_scroll = false;
};

// 每帧调用；内部会锁 app.mu 并在结束时按需唤醒重绘。
void draw_app(aino::Ui& ui, App& app, aino::Window& win, UiState& st);

}  // namespace jy
