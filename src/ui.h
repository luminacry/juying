// 聚影 JuYing · 原创放映室 UI（v2 · 一镜到底连贯动效）
// 冷玄黑 + 雪花白 + 放映金细标 + 衬线片名 + 居中悬浮磨砂胶囊导航 + Win32 无边框窗口。
#pragma once

#include <string>
#include <unordered_map>

#include "aino.hpp"
#include "app.h"

namespace jy {

// 共享元素「一镜到底」转场状态（卡片/巨幕 ⇄ 详情海报平滑飞行变形）
struct HeroMorph {
    bool active = false;
    bool reverse = false;
    aino::Rect from_rect;
    std::string pic;
    std::string title;
    float start_t = -10.0f;
    aino::Rect last_detail_poster;
};

struct UiState {
    int lib_tab = 0;                  // 0=收藏 1=历史
    int anime_mode = 0;               // 0=新番表 1=热门番剧
    int search_filter = 0;            // 0=全部 1=剧集 2=电影 3=动漫 4=综艺
    int ep_range = 0;                 // 详情页选集分段下标（每段 20 集）
    int applied_theme = -1;
    std::string new_name;
    std::string new_api;
    float search_due = -1.0f;
    bool detail_expanded = false;
    bool detail_reverse_eps = false;
    std::string detail_key;

    // ---- 巨幕轮播与全链路一镜到底动效 ----
    int hero_idx = 0;
    int prev_hero_idx = 0;
    float hero_switch_t = -10.0f;
    float hero_auto_t = 0.0f;

    Page last_page = Page::Home;
    int last_channel = 0;
    int page_dir = 0;                 // -1 向左滑入, +1 向右滑入, 0 纵深浮现
    float page_enter_t = -10.0f;
    HeroMorph morph;

    // 主题切换柔和过渡幕布
    float theme_fade_t = -10.0f;
    aino::Color theme_fade_from = aino::Color::hex(0x0B0C0E);

    // Toast 入场时刻
    std::string last_toast;
    float toast_enter_t = -10.0f;

    // ---- 帧率无关顺滑滚动记忆 ----
    std::string view_key;
    std::unordered_map<std::string, float> scroll_mem;
    float restore_to = -1.0f;
    float last_offset = 0.0f;
    std::string anim_key;
    float anim = 0.0f;
    bool reset_scroll = false;
};

void draw_app(aino::Ui& ui, App& app, aino::Window& win, UiState& st);

}  // namespace jy
