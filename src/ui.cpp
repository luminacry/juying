#include "ui.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <unordered_map>
#include <vector>

#include "platform.h"
#include "text.h"

namespace jy {

using aino::Color;
using aino::Cursor;
using aino::Rect;
using aino::Style;

namespace {

constexpr float kNarrow = 760.0f;
constexpr float kPosterRadius = 8.0f;

const uint32_t kPalette[] = {0x5B8DEF, 0x8E7CE8, 0x45A8A0, 0xE0885F,
                             0xC96A8C, 0x5F93C9, 0xB08A2E, 0x6E7C8C};

uint32_t fnv(const std::string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

// 按像素宽度截断并补省略号。
// 每次 text_width 都是一次字形布局，所以这里（a）不做逐字测量，改成对
// 「前缀长度」二分（≈4 次布局），（b）结果按 (文本, 宽度, 字号, 字重) 缓存。
// 列表滚动时这一项从每帧几百次布局降到接近零。
std::string elide(aino::Ui& ui, const std::string& s, float width, float font, int weight = -1) {
    static std::unordered_map<std::string, std::string> cache;
    if (s.empty() || width <= 0.0f) return std::string();

    char keybuf[48];
    std::snprintf(keybuf, sizeof keybuf, "|%.1f|%.1f|%d", width, font, weight);
    std::string key = s;
    key += keybuf;
    const auto hit = cache.find(key);
    if (hit != cache.end()) return hit->second;  // 存进 cache 再拷贝，调用方拿到的是独立副本

    std::string out;
    if (ui.text_width(s, font, weight) <= width) {
        out = s;
    } else {
        // 码点边界表
        std::vector<size_t> off;
        off.push_back(0);
        for (size_t i = 0; i < s.size();) {
            ++i;
            while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
            off.push_back(i);
        }
        const float budget = width - ui.text_width("…", font, weight);
        size_t lo = 0, hi = off.size() - 1;
        while (lo < hi) {
            const size_t mid = (lo + hi + 1) / 2;
            if (ui.text_width(s.substr(0, off[mid]), font, weight) <= budget) lo = mid;
            else hi = mid - 1;
        }
        out = s.substr(0, off[lo]) + "…";
    }
    if (cache.size() > 4096) cache.clear();
    return cache.emplace(std::move(key), out).first->second;
}

// 按【高度】截断多行文本：先量全文，超了就二分码点前缀补省略号
std::string fit_text(aino::Ui& ui, const std::string& s, float width, const Style& st, float max_h) {
    if (s.empty() || max_h <= 0.0f) return std::string();
    if (ui.text_height(s, width, st) <= max_h) return s;
    std::vector<size_t> off;
    off.push_back(0);
    for (size_t i = 0; i < s.size();) {
        ++i;
        while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
        off.push_back(i);
    }
    size_t lo = 0, hi = off.size() - 1;
    while (lo < hi) {
        const size_t mid = (lo + hi + 1) / 2;
        if (ui.text_height(s.substr(0, off[mid]) + "…", width, st) <= max_h) lo = mid;
        else hi = mid - 1;
    }
    return s.substr(0, off[lo]) + "…";
}

// 真正的"点击"：按下与抬起都要落在同一块区域，位移还得小于 8px。
// 用 pressed（按下边沿）判点击是错的 —— 手机上滑动列表时按下先到，
// 表现就是"想滚动，结果打开了电影"；桌面上按下拖拽也会误触。
bool tap(aino::Ui& ui, const Rect& box, const Rect* block = nullptr) {
    const auto& in = ui.input();
    static float px = -1e6f, py = -1e6f;
    if (in.pressed[0]) {
        px = in.mouse.x;
        py = in.mouse.y;
    }
    if (ui.hovered(box)) ui.set_cursor(Cursor::Hand);
    if (!in.released[0]) return false;
    if (!box.contains(px, py)) return false;
    if (block && block->contains(px, py)) return false;
    const float dx = in.mouse.x - px, dy = in.mouse.y - py;
    return dx * dx + dy * dy <= 64.0f;
}

// 手写虚拟滚动窗口：只构建可见行。用底层 scroll() 是为了能在绘制前
// 把偏移归零（模板版 scroll() 在内部画完就析构，改不了偏移）。
struct Rows {
    float first = 0.0f;
    int i0 = 0;
    int i1 = -1;
};
Rows visible_rows(const Rect& view, float offset, int count, float step) {
    Rows r;
    if (count <= 0 || step <= 0.01f) return r;
    r.i0 = int(std::floor(offset / step));
    r.i1 = int(std::ceil((offset + view.h) / step)) - 1;
    if (r.i0 < 0) r.i0 = 0;
    if (r.i1 > count - 1) r.i1 = count - 1;
    r.first = float(r.i0) * step - offset;
    return r;
}

// ---------------------------------------------------------------- 海报

void poster_placeholder(aino::Ui& ui, const Vod& v, const Rect& box, float radius) {
    const uint32_t h = fnv(v.name.empty() ? v.id : v.name);
    const Color base = Color::hex(kPalette[h % (sizeof kPalette / sizeof kPalette[0])]);
    const Color top = base.with_alpha(235);
    const Color bottom = base.darken(0.32f).with_alpha(245);
    ui.fill_rect_grad(box, top, bottom, radius);
    // 首字：给占位一个"设计感"的锚点
    std::string initial;
    if (!v.name.empty()) {
        const unsigned char c = static_cast<unsigned char>(v.name[0]);
        size_t n = 1;
        if ((c & 0xE0) == 0xC0) n = 2;
        else if ((c & 0xF0) == 0xE0) n = 3;
        else if ((c & 0xF8) == 0xF0) n = 4;
        if (n <= v.name.size()) initial = v.name.substr(0, n);
    }
    if (!initial.empty()) {
        const float size = std::max(22.0f, box.w * 0.42f);
        ui.draw_text(initial, box, Color(255, 255, 255, 120),
                     Style().font(size).weight(700).center().middle());
    }
}

void poster(aino::Ui& ui, App& app, const Vod& v, const Rect& box, float radius) {
    const auto& th = ui.theme();
    // 对齐到整数物理像素：栅格算出来的列宽是 179.2 这种小数，落在半像素上
    // draw_image 就只能做双线性重采样（全屏像素 × 4 次采样），一屏 10 张要
    // 22ms；对齐后走 1:1 拷贝，约 6ms。差 1px 的边框看不出来。
    const float s = ui.dpi_scale();
    auto snap = [s](float v) { return std::round(v * s) / s; };
    const Rect box2(snap(box.x), snap(box.y), snap(box.w), snap(box.h));
    const int px_w = int(std::lround(box2.w * s));
    const int px_h = int(std::lround(box2.h * s));
    auto img = app.posters.get(v.pic, px_w, px_h);
    if (!img) poster_placeholder(ui, v, box2, radius);
    else ui.draw_image(*img, box2);
    ui.stroke_rect(box2, th.is_dark() ? Color(255, 255, 255, 18) : Color(0, 0, 0, 14), radius, 1.0f);
}

void corner_tag(aino::Ui& ui, const std::string& text, const Rect& box) {
    if (text.empty()) return;
    const std::string t = elide(ui, text, box.w - 12.0f, 10.5f);
    const float tw = std::min(box.w - 10.0f, ui.text_width(t, 10.5f) + 12.0f);
    const Rect pill(box.x + 6.0f, box.y + 6.0f, tw, 17.0f);
    ui.fill_rect(pill, Color(0, 0, 0, 135), 5.0f);
    ui.draw_text(t, pill, Color(255, 255, 255, 235), Style().font(10.5f).center());
}

// ---------------------------------------------------------------- 卡片

bool tile(aino::Ui& ui, App& app, const Vod& v, const Rect& box) {
    const auto& th = ui.theme();
    const float ph = box.w * 1.5f;
    const Rect p(box.x, box.y, box.w, ph);
    const bool hov = ui.hovered(box);
    poster(ui, app, v, p, kPosterRadius);
    if (hov) {
        ui.set_cursor(Cursor::Hand);
        ui.stroke_rect(p, th.tint.with_alpha(210), kPosterRadius, 2.0f);
    }
    corner_tag(ui, v.remarks, p);

    ui.label(elide(ui, v.name, box.w, 12.5f, 600), Rect(box.x, p.bottom() + 5.0f, box.w, 17.0f),
             Style().font(12.5f).weight(600).color(th.label));
    std::string meta;
    if (!v.year.empty()) meta += v.year;
    if (!v.type_name.empty()) meta += meta.empty() ? v.type_name : (" · " + v.type_name);
    if (v.alt_sources > 1) meta += " · " + std::to_string(v.alt_sources) + " 源";
    if (meta.empty()) meta = app.source_label(v.src);
    ui.label(elide(ui, meta, box.w, 11.0f), Rect(box.x, p.bottom() + 22.0f, box.w, 15.0f),
             Style().font(11.0f).color(th.label3));
    return tap(ui, box);
}

struct Grid {
    int cols = 3;
    float cw = 100.0f;
    float ch = 190.0f;
    float gap = 14.0f;
};

Grid grid_for(float width, bool narrow) {
    Grid g;
    g.gap = narrow ? 11.0f : 18.0f;
    int cols = int((width + g.gap) / (narrow ? 108.0f : 176.0f));
    cols = std::max(narrow ? 2 : 3, std::min(cols, narrow ? 4 : 7));
    g.cols = cols;
    g.cw = (width - g.gap * float(cols - 1)) / float(cols);
    g.ch = g.cw * 1.5f + 40.0f;
    return g;
}

// 返回是否点了某张卡（点了就由调用方决定跳转）
int draw_grid(aino::Ui& ui, App& app, const std::vector<Vod>& items, const Rect& view, bool narrow,
              bool loading, bool reset, int* clicked) {
    const Grid g = grid_for(view.w, narrow);
    const int real = int(items.size());
    const int total = real + (loading ? g.cols : 0);
    const int rows = (total + g.cols - 1) / g.cols;
    *clicked = -1;
    const float step = g.ch + g.gap;
    auto sc = ui.scroll(view, float(rows) * step);
    if (reset) sc.to(0.0f);
    // 滚轮一格是 44px 的硬跳变，看起来就是"卡"。把显示偏移按 0.35 缓动追上去，
    // 中间补几帧，观感变成连续滑动；追平后不再请求帧，回到空闲 0% CPU。
    static float anim = 0.0f;
    const float target = sc.y();
    if (reset) anim = target;
    if (std::fabs(target - anim) > 0.4f) {
        anim += (target - anim) * 0.35f;
        ui.request_next_frame();
    } else {
        anim = target;
    }
    const Rows vis = visible_rows(view, anim, rows, step);
    for (int r = vis.i0; r <= vis.i1; ++r) {
        const float ry = view.y + float(r) * step - anim;
        for (int c = 0; c < g.cols; ++c) {
            const int i = r * g.cols + c;
            const Rect box(view.x + float(c) * (g.cw + g.gap), ry, g.cw, g.ch);
            if (i >= real) {
                ui.skeleton(Rect(box.x, box.y, g.cw, g.cw * 1.5f), Style().corner(kPosterRadius));
                ui.skeleton(Rect(box.x, box.y + g.cw * 1.5f + 6.0f, g.cw * 0.7f, 14.0f), Style().corner(4));
                continue;
            }
            if (tile(ui, app, items[size_t(i)], box)) *clicked = i;
        }
    }
    return real;
}

// ---------------------------------------------------------------- 页面公共件

void page_title(aino::Ui& ui, const Rect& area, const std::string& title, const std::string& sub,
                float* used) {
    const auto& th = ui.theme();
    ui.heading(title, Rect(area.x, area.y, area.w, 30.0f), Style().font(25.0f).semi_bold());
    if (!sub.empty())
        ui.muted_text(sub, Rect(area.x, area.y + 34.0f, area.w, 18.0f), Style().font(12.0f).color(th.label3));
    *used = 60.0f;
}

std::string meta_line(const Vod& v) {
    std::string s;
    auto add = [&](const std::string& x) {
        if (x.empty()) return;
        if (!s.empty()) s += " · ";
        s += x;
    };
    add(v.year);
    add(v.area);
    add(v.type_name);
    add(v.lang);
    if (v.score > 0.0) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.1f 分", v.score);
        add(buf);
    }
    add(v.remarks);
    return s;
}

// ---------------------------------------------------------------- 首页

void page_home(aino::Ui& ui, App& app, const Rect& area, bool narrow, bool reset) {
    const auto& th = ui.theme();
    float used = 0.0f;
    page_title(ui, area, "发现", app.status, &used);
    float y = area.y + used;

    std::vector<std::string> names;
    int idx = app.source_idx;
    for (const auto& s : app.sources) names.push_back(s.enabled ? s.name : (s.name + "（已停用）"));
    if (names.empty()) names.push_back("没有可用的源");
    const float ctl = narrow ? 32.0f : 28.0f;
    std::vector<std::string> cats(kCategories, kCategories + kCategoryCount);

    if (narrow) {
        if (ui.select(names, &idx, Rect(area.x, y, area.w, ctl))) {
            app.source_idx = idx;
            app.category = 0;
            app.load_home(true);
            ui.request_next_frame();
        }
        y += ctl + 8.0f;
        Rect seg(area.x, y, area.w, ctl);
        if (ui.segmented(cats, &app.category, seg, Style().font(12.0f))) {
            app.load_home(true);
            ui.request_next_frame();
        }
        y += ctl + 12.0f;
    } else {
        Rect row(area.x, y, area.w, ctl);
        const Rect sel = row.cut_left(190.0f);
        if (ui.select(names, &idx, sel)) {
            app.source_idx = idx;
            app.category = 0;
            app.load_home(true);
            ui.request_next_frame();
        }
        const Rect seg(row.x + 14.0f, row.y, std::min(360.0f, row.w - 14.0f), row.h);
        if (ui.segmented(cats, &app.category, seg)) {
            app.load_home(true);
            ui.request_next_frame();
        }
        y += ctl + 18.0f;
    }

    const float footer = 46.0f;
    Rect view(area.x, y, area.w, std::max(80.0f, area.bottom() - y - footer));
    int clicked = -1;
    if (app.items.empty() && !app.list_loading) {
        ui.empty_state("这个分类还没有内容", "换个分类或换一个源试试", view, Style());
    } else {
        draw_grid(ui, app, app.items, view, narrow, app.list_loading, reset, &clicked);
    }
    if (clicked >= 0) {
        app.open_detail(app.items[size_t(clicked)]);
        ui.request_next_frame();
    }

    Rect bar(area.x, area.bottom() - 36.0f, area.w, 32.0f);
    ui.muted_text("第 " + std::to_string(app.list_page) + " / " + std::to_string(app.list_pages) + " 页",
                  Rect(bar.x, bar.y, 150.0f, bar.h), Style().font(11.5f).color(th.label3));
    const float bw = narrow ? 120.0f : 138.0f;
    const Rect btn(bar.right() - bw, bar.y, bw, bar.h);
    if (app.list_loading) {
        ui.spinner(Rect(btn.x, btn.y, 20.0f, btn.h), Style());
        ui.muted_text("载入中…", Rect(btn.x + 26.0f, btn.y, bw, btn.h), Style().font(12.0f).color(th.label3));
    } else if (app.list_page < app.list_pages) {
        if (ui.button("加载更多", btn, Style().secondary().font(12.0f))) {
            app.load_more();
            ui.request_next_frame();
        }
    } else {
        ui.muted_text("到底了", Rect(btn.x, btn.y, bw, btn.h), Style().font(12.0f).right());
    }
}

// ---------------------------------------------------------------- 搜索

void page_search(aino::Ui& ui, App& app, const Rect& area, bool narrow, UiState& st) {
    const auto& th = ui.theme();
    float used = 0.0f;
    page_title(ui, area, "搜索", "多个采集源同时找，合并重复条目", &used);
    float y = area.y + used;

    const float fh = narrow ? 34.0f : 30.0f;
    if (ui.search_field(&app.keyword, Rect(area.x, y, area.w, fh), Style().hint("输入片名，回车搜索"))) {
        app.keyword = trim(app.keyword);
        if (app.keyword.empty()) {
            app.results.clear();
            app.search_note.clear();
        } else {
            st.search_due = ui.time() + 0.55f;
            ui.request_frame_in(0.6f);
        }
    }
    if (ui.input().key_pressed[aino::KEY_ENTER] && !app.keyword.empty()) {
        st.search_due = -1.0f;   // 回车已经把搜索提前了，别再让防抖重复触发
        app.search(app.keyword);
        ui.request_next_frame();
    }
    y += fh + 10.0f;

    ui.muted_text(app.search_note.empty() ? "试试「三体」「沙丘」「繁花」" : app.search_note,
                  Rect(area.x, y, area.w - 90.0f, 18.0f), Style().font(11.5f).color(th.label3));
    y += 24.0f;

    if (app.search_busy) {
        ui.progress(float(app.search_done) / float(std::max(1, app.search_total)),
                    Rect(area.x, y - 14.0f, area.w, 3.0f), Style());
    }

    Rect view(area.x, y, area.w, std::max(80.0f, area.bottom() - y));
    if (app.keyword.empty() && app.results.empty()) {
        ui.empty_state("聚合搜索", "同时查询 " + std::to_string(app.sources.size()) + " 个采集站，结果自动去重",
                       view, Style());
        return;
    }
    if (app.results.empty() && !app.search_busy) {
        ui.empty_state("没有找到", "换个关键词，或到设置里多启用几个源", view, Style());
        return;
    }
    int clicked = -1;
    draw_grid(ui, app, app.results, view, narrow, app.search_busy, st.reset_scroll, &clicked);
    if (clicked >= 0) {
        app.open_detail(app.results[size_t(clicked)]);
        ui.request_next_frame();
    }
}

// ---------------------------------------------------------------- 详情

int history_index(const App& app, const Vod& v) {
    for (size_t i = 0; i < app.hist.size(); ++i)
        if (app.hist[i].src == v.src && app.hist[i].id == v.id) return int(i);
    return -1;
}

void page_detail(aino::Ui& ui, App& app, const Rect& area, bool narrow, UiState& st) {
    const auto& th = ui.theme();
    const float pw = narrow ? 104.0f : 190.0f;
    const float ph = pw * 1.5f;

    const std::string body = app.cur.content.empty() ? app.cur.sub : app.cur.content;
    const float info_w = std::max(80.0f, area.w - pw - 20.0f);
    const Style body_style = Style().font(narrow ? 12.0f : 12.5f).wrap_text().color(th.label2);
    const float body_h_full = body.empty() ? 0.0f : ui.text_height(body, info_w, body_style);
    const float body_cap = narrow ? 58.0f : 108.0f;
    const bool can_expand = body_h_full > body_cap + 1.0f;
    const float body_h = can_expand && !st.detail_expanded ? body_cap : body_h_full;
    const std::string body_show = fit_text(ui, body, info_w, body_style, body_h);

    // 内容总高
    const int hi = history_index(app, app.cur);
    const float info_h = (narrow ? 28.0f : 34.0f) + 20.0f + (app.cur.actor.empty() ? 0.0f : 18.0f) +
                         body_h + 36.0f + 18.0f;
    float head_h = std::max(ph, info_h);
    float routes_h = app.cur.routes.empty() ? 0.0f : 40.0f;
    int ep_cols = narrow ? 4 : 8;
    float ep_h = 0.0f;
    if (!app.cur.routes.empty() && app.detail_route < int(app.cur.routes.size())) {
        const int n = int(app.cur.routes[size_t(app.detail_route)].eps.size());
        const int rows = (n + ep_cols - 1) / ep_cols;
        ep_h = float(rows) * 38.0f + 8.0f;
    }
    const float total_h = 44.0f + head_h + 16.0f + routes_h + ep_h + 24.0f;

    {
        auto sc = ui.scroll(Rect(area.x, area.y, area.w, area.h), total_h);
        if (st.reset_scroll) sc.to(0.0f);
        float y = area.y - sc.y();
        // 顶栏：返回
        Rect top(area.x, y, area.w, 36.0f);
        if (ui.button("‹ 返回", Rect(top.x, top.y, 74.0f, 28.0f), Style().ghost().font(12.0f).left())) {
            app.back();
            ui.request_next_frame();
        }
        y += 40.0f;

        if (app.detail_loading) {
            ui.progress(0.4f, Rect(area.x, y - 2.0f, area.w, 3.0f), Style());
        }

        // 头图 + 信息
        const Rect pbox(area.x, y, pw, ph);
        poster(ui, app, app.cur, pbox, 10.0f);
        const Rect info(area.x + pw + 20.0f, y, info_w, head_h);
        float iy = info.y;
        ui.heading(elide(ui, app.cur.name, info.w, narrow ? 18.0f : 24.0f, 700),
                   Rect(info.x, iy, info.w, narrow ? 26.0f : 32.0f),
                   Style().font(narrow ? 18.0f : 24.0f).bold());
        iy += narrow ? 28.0f : 34.0f;
        ui.label(elide(ui, meta_line(app.cur), info.w, 12.0f), Rect(info.x, iy, info.w, 18.0f),
                 Style().font(12.0f).color(th.label3));
        iy += 20.0f;
        if (!app.cur.actor.empty()) {
            ui.label(elide(ui, "主演 " + app.cur.actor, info.w, 11.5f), Rect(info.x, iy, info.w, 16.0f),
                     Style().font(11.5f).color(th.label3));
            iy += 18.0f;
        }
        if (body_h > 0.0f) {
            ui.label(body_show, Rect(info.x, iy, info.w, body_h), body_style);
            iy += body_h + 2.0f;
            if (can_expand) {
                const Rect more(info.x, iy, 96.0f, 20.0f);
                ui.label(st.detail_expanded ? "收起" : "展开全部", more,
                         Style().font(11.0f).weight(500).color(th.tint));
                if (tap(ui, more)) {
                    st.detail_expanded = !st.detail_expanded;
                    ui.request_next_frame();
                }
                iy += 20.0f;
            }
            iy += 4.0f;
        }
        // 操作行
        {
            Rect act(info.x, iy, info.w, 32.0f);
            const bool fav = app.is_fav(app.cur.src, app.cur.id);
            if (ui.button(fav ? "★ 已收藏" : "☆ 收藏", Rect(act.x, act.y, 96.0f, act.h),
                          Style().secondary().font(12.0f))) {
                app.toggle_fav(app.cur);
                ui.request_next_frame();
            }
            const float bx = act.x + 104.0f;
            if (hi >= 0) {
                if (ui.button("继续 " + app.hist[size_t(hi)].ep, Rect(bx, act.y, 132.0f, act.h),
                              Style().primary().font(12.0f))) {
                    app.play_url_direct(app.hist[size_t(hi)].url, app.hist[size_t(hi)].ep);
                    ui.request_next_frame();
                }
            } else if (!app.cur.routes.empty() && !app.cur.routes[0].eps.empty()) {
                if (ui.button("播放 " + app.cur.routes[0].eps[0].name, Rect(bx, act.y, 132.0f, act.h),
                              Style().primary().font(12.0f))) {
                    app.play(0, 0);
                    ui.request_next_frame();
                }
            }
            if (!app.cur.routes.empty() && app.detail_route < int(app.cur.routes.size()) &&
                !app.cur.routes[size_t(app.detail_route)].eps.empty()) {
                const Rect rb(bx + 140.0f, act.y, 108.0f, act.h);
                if (rb.right() <= act.right() &&
                    ui.button("在浏览器打开", rb, Style().ghost().font(11.5f))) {
                    open_external(app.cur.routes[size_t(app.detail_route)].eps[0].url);
                }
            }
            iy += 38.0f;
            if (!app.status.empty()) {
                ui.label(elide(ui, app.status, info.w, 11.0f),
                         Rect(info.x, iy, info.w, 16.0f), Style().font(11.0f).color(th.label3));
                iy += 18.0f;
            }
        }
        y += head_h + 16.0f;

        if (app.cur.routes.empty()) {
            if (!app.detail_loading)
                ui.muted_text("这个条目没有可用的播放地址（该源未提供 vod_play_url）",
                              Rect(area.x, y, area.w, 24.0f), Style().font(12.0f).color(th.label3));
            return;
        }

        // 线路
        {
            std::vector<std::string> labels;
            for (size_t i = 0; i < app.cur.routes.size(); ++i) {
                labels.push_back(app.cur.routes[i].name + "(" + std::to_string(app.cur.routes[i].eps.size()) + ")");
            }
            if (ui.tabs(labels, &app.detail_route, Rect(area.x, y, area.w, 36.0f), Style().font(12.0f))) {
                ui.request_next_frame();
            }
            y += 40.0f;
        }

        // 剧集：直接画在外层滚动里，可见区外跳过（长剧一次几百个按钮不划算）
        if (app.detail_route >= int(app.cur.routes.size())) app.detail_route = 0;
        const Route& route = app.cur.routes[size_t(app.detail_route)];
        const int n = int(route.eps.size());
        const float gap = 8.0f;
        const float cw = (area.w - gap * float(ep_cols - 1)) / float(ep_cols);
        for (int i = 0; i < n; ++i) {
            const int r = i / ep_cols;
            const int c = i % ep_cols;
            const Rect b(area.x + float(c) * (cw + gap), y + float(r) * 38.0f + 4.0f, cw, 30.0f);
            if (b.bottom() < area.y || b.y > area.bottom()) continue;
            const Episode& e = route.eps[size_t(i)];
            const bool active = hi >= 0 && app.hist[size_t(hi)].ep == e.name;
            if (ui.button(elide(ui, e.name, b.w - 10.0f, 11.5f), b,
                          active ? Style().primary().font(11.5f) : Style().secondary().font(11.5f))) {
                app.play(app.detail_route, i);
                ui.request_next_frame();
            }
        }
    }
}

// ---------------------------------------------------------------- 收藏 / 历史

void page_library(aino::Ui& ui, App& app, const Rect& area, bool narrow, UiState& st) {
    const auto& th = ui.theme();
    float used = 0.0f;
    page_title(ui, area, "我的", "收藏与播放记录都存在本地", &used);
    float y = area.y + used;

    std::vector<std::string> tabs{"收藏 " + std::to_string(app.favs.size()),
                                  "历史 " + std::to_string(app.hist.size())};
    if (ui.segmented(tabs, &st.lib_tab, Rect(area.x, y, narrow ? area.w : 260.0f, narrow ? 32.0f : 28.0f),
                     Style().font(12.0f))) {
        ui.request_next_frame();
    }
    y += (narrow ? 32.0f : 28.0f) + 14.0f;

    Rect view(area.x, y, area.w, std::max(80.0f, area.bottom() - y));
    if (st.lib_tab == 0) {
        if (app.favs.empty()) {
            ui.empty_state("还没有收藏", "在详情页点「收藏」会出现在这里", view, Style());
            return;
        }
        const float row_h = narrow ? 84.0f : 92.0f;
        {
        auto sc = ui.scroll(view, float(int(app.favs.size())) * row_h);
        if (st.reset_scroll) sc.to(0.0f);
        const Rows vis = visible_rows(view, sc.y(), int(app.favs.size()), row_h);
        for (int i = vis.i0; i <= vis.i1; ++i) {
            const Rect row(view.x, view.y + float(i) * row_h - sc.y(), view.w, row_h);
            const Fav& f = app.favs[size_t(i)];
            const bool hov = ui.hovered(row);
            if (hov) {
                ui.fill_rect(row.inset(2.0f), th.is_dark() ? Color(255, 255, 255, 12) : Color(0, 0, 0, 8), 10.0f);
                ui.set_cursor(Cursor::Hand);
            }
            const float tw = narrow ? 44.0f : 52.0f;
            Vod v;
            v.name = f.name;
            v.pic = f.pic;
            poster(ui, app, v, Rect(row.x + 6.0f, row.y + 6.0f, tw, tw * 1.5f), 6.0f);
            const float tx = row.x + 6.0f + tw + 12.0f;
            ui.label(elide(ui, f.name, row.w - tw - 40.0f, 13.5f, 600),
                     Rect(tx, row.y + 10.0f, row.w - tw - 40.0f, 20.0f),
                     Style().font(13.5f).weight(600).color(th.label));
            std::string meta = f.year;
            if (!f.remarks.empty()) meta += (meta.empty() ? "" : " · ") + f.remarks;
            meta += (meta.empty() ? "" : " · ") + app.source_label(f.src);
            ui.label(elide(ui, meta, row.w - tw - 40.0f, 11.5f),
                     Rect(tx, row.y + 32.0f, row.w - tw - 40.0f, 16.0f),
                     Style().font(11.5f).color(th.label3));
            if (tap(ui, row)) {
                Vod open;
                open.src = f.src;
                open.id = f.id;
                open.name = f.name;
                open.pic = f.pic;
                open.year = f.year;
                open.remarks = f.remarks;
                app.open_detail(open);
                ui.request_next_frame();
            }
        }
        }
    } else {
        if (app.hist.empty()) {
            ui.empty_state("还没有播放记录", "选一集播放后会自动记下", view, Style());
            return;
        }
        const float row_h = narrow ? 84.0f : 92.0f;
        {
        auto sc = ui.scroll(view, float(int(app.hist.size())) * row_h);
        if (st.reset_scroll) sc.to(0.0f);
        const Rows vis = visible_rows(view, sc.y(), int(app.hist.size()), row_h);
        for (int i = vis.i0; i <= vis.i1; ++i) {
            const Rect row(view.x, view.y + float(i) * row_h - sc.y(), view.w, row_h);
            const Hist& h = app.hist[size_t(i)];
            const bool hov = ui.hovered(row);
            if (hov)
                ui.fill_rect(row.inset(2.0f), th.is_dark() ? Color(255, 255, 255, 12) : Color(0, 0, 0, 8), 10.0f);
            const float tw = narrow ? 44.0f : 52.0f;
            Vod v;
            v.name = h.name;
            v.pic = h.pic;
            poster(ui, app, v, Rect(row.x + 6.0f, row.y + 6.0f, tw, tw * 1.5f), 6.0f);
            const float tx = row.x + 6.0f + tw + 12.0f;
            ui.label(elide(ui, h.name, row.w - tw - 150.0f, 13.5f, 600),
                     Rect(tx, row.y + 10.0f, row.w - tw - 150.0f, 20.0f),
                     Style().font(13.5f).weight(600).color(th.label));
            ui.label(elide(ui, h.route + " · " + h.ep + " · " + app.source_label(h.src), row.w - tw - 150.0f, 11.5f),
                     Rect(tx, row.y + 32.0f, row.w - tw - 150.0f, 16.0f),
                     Style().font(11.5f).color(th.label3));
            const Rect btn(row.right() - 84.0f, row.y + row.h * 0.5f - 15.0f, 76.0f, 30.0f);
            if (ui.button("继续播放", btn, Style().primary().font(11.5f))) {
                app.play_url_direct(h.url, h.ep);
                ui.request_next_frame();
            }
            // 「继续播放」按下的那次点击不能被整行接走，否则会同时开播又跳详情
            if (tap(ui, row, &btn)) {
                Vod open;
                open.src = h.src;
                open.id = h.id;
                open.name = h.name;
                open.pic = h.pic;
                app.open_detail(open);
                ui.request_next_frame();
            }
        }
        }
    }
}

// ---------------------------------------------------------------- 设置

void page_settings(aino::Ui& ui, App& app, const Rect& area, bool narrow, UiState& st) {
    const auto& th = ui.theme();
    float used = 0.0f;
    page_title(ui, area, "设置", "源、播放器与外观", &used);
    const float top = area.y + used;
    const float card_w = narrow ? area.w : std::min(area.w, 620.0f);

    const float row_h = app.sources.size() > 12 ? 40.0f : 46.0f;
    const float sources_h = 46.0f + float(app.sources.size()) * row_h;
    const float total = 100.0f + 92.0f + 44.0f + sources_h + 122.0f + 96.0f + 130.0f + 60.0f;
    auto sc = ui.scroll(Rect(area.x, top, area.w, area.bottom() - top), total);
    if (st.reset_scroll) sc.to(0.0f);
    float y = top - sc.y();

    auto card = [&](float h) {
        const Rect r(area.x, y, card_w, h);
        ui.panel(r, Style().background(th.card_bg).corner(12).stroke(1.0f, th.separator));
        return r;
    };
    auto group = [&](const char* text) {
        ui.label(text, Rect(area.x + 4.0f, y, card_w, 20.0f), Style().font(12.0f).semi_bold().color(th.label2));
        y += 24.0f;
    };
    auto row_at = [&](const Rect& c, int i, float h) {
        return Rect(c.x + 14.0f, c.y + 8.0f + float(i) * h, c.w - 28.0f, h);
    };

    // 外观
    group("外观");
    {
        const Rect c = card(56.0f);
        const Rect r = row_at(c, 0, 40.0f);
        ui.label("主题", Rect(r.x, r.y, 160.0f, r.h), Style().font(13.0f));
        std::vector<std::string> modes{"浅色", "深色"};
        int m = app.theme_mode;
        if (ui.segmented(modes, &m, Rect(r.right() - 170.0f, r.y + 5.0f, 170.0f, 30.0f), Style().font(12.0f))) {
            app.theme_mode = m;
            app.save_config();
            ui.request_next_frame();
        }
        y += 56.0f + 18.0f;
    }

    // 播放器
    group("播放器");
    {
        const Rect c = card(92.0f);
        const Rect r1 = row_at(c, 0, 40.0f);
        ui.label("播放器路径", Rect(r1.x, r1.y, 110.0f, r1.h), Style().font(13.0f));
        if (ui.input(&app.player_path, Rect(r1.x + 112.0f, r1.y + 7.0f, r1.w - 112.0f, 26.0f),
                     Style().font(11.5f).hint("留空自动探测 PotPlayer / VLC / mpv"))) {
            app.save_config();
        }
        ui.muted_text("m3u8 直链交给本机播放器；找不到播放器时会把链接复制到剪贴板。",
                      Rect(c.x + 14.0f, c.y + 54.0f, c.w - 28.0f, 28.0f),
                      Style().font(11.0f).color(th.label3).wrap_text());
        y += 92.0f + 18.0f;
    }

    // 在线源清单
    group("源清单（在线更新）");
    {
        const Rect c = card(104.0f);
        const Rect r1 = row_at(c, 0, 36.0f);
        ui.input(&app.feed_url, Rect(r1.x, r1.y + 4.0f, r1.w - 108.0f, 26.0f),
                 Style().font(11.0f).hint("在线清单地址（JSON）"));
        if (app.feed_busy) {
            ui.spinner(Rect(r1.right() - 100.0f, r1.y + 8.0f, 18.0f, 18.0f), Style());
            ui.muted_text("更新中…", Rect(r1.right() - 76.0f, r1.y + 4.0f, 76.0f, 26.0f),
                          Style().font(11.0f).color(th.label3));
        } else if (ui.button("立即更新", Rect(r1.right() - 100.0f, r1.y + 4.0f, 100.0f, 26.0f),
                             Style().primary().font(11.5f))) {
            app.refresh_sources_online(true);
            ui.request_next_frame();
        }
        char when[64] = "从未更新";
        if (app.feed_time > 0) {
            const std::time_t t = static_cast<std::time_t>(app.feed_time);
            std::tm tmv{};
#ifdef _WIN32
            localtime_s(&tmv, &t);
#else
            localtime_r(&t, &tmv);
#endif
            std::snprintf(when, sizeof when, "%02d-%02d %02d:%02d 更新 · %d 个源", tmv.tm_mon + 1,
                          tmv.tm_mday, tmv.tm_hour, tmv.tm_min, app.feed_count);
        }
        const std::string when_s(when);
        const std::string note = app.feed_note.empty() ? when_s : (when_s + " · " + app.feed_note);
        ui.muted_text(elide(ui, note, c.w - 28.0f, 11.0f),
                      Rect(c.x + 14.0f, c.y + 46.0f, c.w - 28.0f, 18.0f),
                      Style().font(11.0f).color(th.label3));
        ui.muted_text("改地址后点「立即更新」；清单拉不到时继续用本地列表，不影响使用。",
                      Rect(c.x + 14.0f, c.y + 66.0f, c.w - 28.0f, 18.0f),
                      Style().font(11.0f).color(th.label4));
        y += 104.0f + 18.0f;
    }

    // 数据源
    group("数据源（点击右侧开关启用）");
    {
        const Rect c = card(sources_h - 8.0f);
        for (size_t i = 0; i < app.sources.size(); ++i) {
            Source& s = app.sources[i];
            const Rect r = row_at(c, int(i), row_h);
            if (i > 0) ui.separator(Rect(r.x, r.y - 0.0f, r.w, 1.0f), Style());
            const bool active = int(i) == app.source_idx;
            ui.label((active ? "● " : "○ ") + s.name, Rect(r.x, r.y, 140.0f, r.h),
                     Style().font(12.5f).weight(active ? 600 : 400).color(active ? th.tint : th.label));
            const std::string state = !s.enabled ? "已停用" : (s.groups[0].empty() ? "未探测" : "可用");
            ui.muted_text(state, Rect(r.x + 150.0f, r.y, 80.0f, r.h),
                          Style().font(11.0f).color(s.enabled && !s.groups[0].empty() ? th.green : th.label3));
            bool on = s.enabled;
            if (ui.toggle(&on, Rect(r.right() - 46.0f, r.y + (row_h - 24.0f) * 0.5f, 44.0f, 24.0f))) {
                s.enabled = on;
                app.save_config();
                ui.request_next_frame();
            }
        }
        y += sources_h + 10.0f;
    }

    // 添加源
    group("添加采集源");
    {
        const Rect c = card(96.0f);
        const Rect r1 = row_at(c, 0, 36.0f);
        ui.input(&st.new_name, Rect(r1.x, r1.y + 4.0f, 110.0f, 26.0f), Style().font(11.5f).hint("名称"));
        ui.input(&st.new_api, Rect(r1.x + 116.0f, r1.y + 4.0f, r1.w - 236.0f, 26.0f),
                 Style().font(11.5f).hint("https://…/api.php/provide/vod"));
        if (ui.button("添加", Rect(r1.right() - 108.0f, r1.y + 4.0f, 108.0f, 26.0f), Style().primary().font(12.0f))) {
            const std::string api = trim(st.new_api);
            if (api.find("http") == 0 && !trim(st.new_name).empty()) {
                Source s;
                s.key = "u" + std::to_string(app.sources.size() + 1);
                s.name = trim(st.new_name);
                s.api = api;
                s.enabled = true;
                app.sources.push_back(s);
                app.save_config();
                app.check_sources(true);
                st.new_name.clear();
                st.new_api.clear();
                st.tip = "已添加，正在探测";
            } else {
                st.tip = "需要名称和以 http 开头的接口地址";
            }
            ui.request_next_frame();
        }
        ui.muted_text(st.tip.empty() ? "标准苹果CMS v10 接口，地址形如 …/api.php/provide/vod"
                                     : st.tip,
                      Rect(c.x + 14.0f, c.y + 54.0f, c.w - 28.0f, 30.0f),
                      Style().font(11.0f).color(th.label3));
        y += 96.0f + 18.0f;
    }

    // 关于
    group("关于");
    {
        const Rect c = card(84.0f);
        char buf[160];
        std::snprintf(buf, sizeof buf, "聚影 0.1 · aino %s · 海报缓存 %d 张", AINO_VERSION, app.posters.count());
        ui.label(buf, Rect(c.x + 14.0f, c.y + 12.0f, c.w - 28.0f, 20.0f), Style().font(12.5f));
        ui.muted_text("数据目录：" + data_dir(), Rect(c.x + 14.0f, c.y + 36.0f, c.w - 28.0f, 18.0f),
                      Style().font(11.0f).color(th.label3));
        if (ui.button("重新探测全部源", Rect(c.x + 14.0f, c.y + 54.0f, 132.0f, 24.0f),
                      Style().ghost().font(11.0f).left())) {
            app.check_sources(true);
        }
        y += 84.0f;
    }
}

// ---------------------------------------------------------------- 框架

void draw_sidebar(aino::Ui& ui, App& app, const Rect& box) {
    const auto& th = ui.theme();
    ui.fill_rect(box, th.sidebar_bg);
    ui.separator(Rect(box.right() - 1.0f, box.y, 1.0f, box.h), Style());

    float y = box.y + 22.0f;
    ui.heading("聚影", Rect(box.x + 22.0f, y, box.w - 40.0f, 28.0f), Style().font(20.0f).bold());
    ui.label("聚合播放", Rect(box.x + 22.0f, y + 27.0f, box.w - 40.0f, 16.0f),
             Style().font(11.0f).color(th.label3));
    y += 58.0f;

    struct Nav { const char* text; Page page; };
    const Nav navs[] = {{"发现", Page::Home}, {"搜索", Page::Search}, {"我的", Page::Library}, {"设置", Page::Settings}};
    for (const Nav& n : navs) {
        const Rect r(box.x + 10.0f, y, box.w - 20.0f, 34.0f);
        if (ui.nav_item(n.text, app.page == n.page, r, Style().font(13.0f))) {
            app.go(n.page);
            ui.request_next_frame();
        }
        y += 36.0f;
    }

    // 源状态
    y += 16.0f;
    ui.label("数据源", Rect(box.x + 22.0f, y, box.w - 40.0f, 18.0f),
             Style().font(11.0f).semi_bold().color(th.label3));
    y += 22.0f;
    int online = 0;
    for (const auto& s : app.sources)
        if (s.enabled && !s.groups[0].empty()) ++online;
    ui.label(std::to_string(online) + " / " + std::to_string(app.sources.size()) + " 个源已就绪",
             Rect(box.x + 22.0f, y, box.w - 40.0f, 18.0f), Style().font(11.0f).color(th.label3));
    y += 26.0f;
    for (const auto& s : app.sources) {
        if (y + 20.0f > box.bottom() - 10.0f) break;
        const bool ok = s.enabled && !s.groups[0].empty();
        ui.fill_circle(box.x + 27.0f, y + 8.0f, 3.5f,
                       !s.enabled ? th.label4 : (ok ? th.green : th.orange));
        ui.label(elide(ui, s.name, box.w - 70.0f, 11.5f), Rect(box.x + 38.0f, y, box.w - 70.0f, 16.0f),
                 Style().font(11.5f).color(th.label2));
        y += 20.0f;
    }
}

void draw_tabbar(aino::Ui& ui, App& app, const Rect& box) {
    const auto& th = ui.theme();
    ui.fill_rect(box, th.is_dark() ? th.card_bg : Color(255, 255, 255, 245));
    ui.separator(Rect(box.x, box.y, box.w, 1.0f), Style());

    struct Tab { const char* text; Page page; };
    const Tab tabs[] = {{"发现", Page::Home}, {"搜索", Page::Search}, {"我的", Page::Library}, {"设置", Page::Settings}};
    const float w = box.w / 4.0f;
    for (int i = 0; i < 4; ++i) {
        const Rect r(box.x + float(i) * w, box.y, w, box.h);
        const bool active = app.page == tabs[i].page;
        const Color fg = active ? th.tint : th.label3;
        ui.label(tabs[i].text, Rect(r.x, r.y + 6.0f, r.w, 24.0f),
                 Style().font(13.0f).center().weight(active ? 600 : 400).color(fg));
        if (active) ui.fill_rect(Rect(r.x + r.w * 0.5f - 10.0f, r.bottom() - 8.0f, 20.0f, 3.0f), th.tint, 2.0f);
        if (tap(ui, r)) {
            app.go(tabs[i].page);
            ui.request_next_frame();
        }
    }
}

}  // namespace

void draw_app(aino::Ui& ui, App& app, aino::Window& win, UiState& st) {
    const auto t_frame0 = std::chrono::steady_clock::now();
    std::lock_guard<std::recursive_mutex> lk(app.mu);
    app.set_clock(ui.time());

    // 主题只在实际变化时设置一次，避免每帧 request_next_frame 把主循环拖成忙等
    if (st.applied_theme != app.theme_mode) {
        st.applied_theme = app.theme_mode;
        win.set_theme(app.theme_mode == 1 ? aino::Theme::dark() : aino::Theme::light());
    }

    // 搜索防抖
    if (st.search_due > 0.0f && ui.time() >= st.search_due) {
        st.search_due = -1.0f;
        app.search(app.keyword);
    }

    // 换了片 / 换了源 / 换了分类 / 换了标签：把这一屏的滚动位置归零。
    // 以前偏移按"视口矩形"记忆，换内容后还停在旧偏移，屏幕直接是空白 —— 像卡死。
    {
        std::string vk;
        switch (app.page) {
            case Page::Home: {
                const Source* s = app.current_source();
                vk = "h|" + std::string(s ? s->key : "") + "|" + std::to_string(app.category);
                break;
            }
            case Page::Search: vk = "s|" + app.keyword; break;
            case Page::Detail: vk = "d|" + app.cur.src + "|" + app.cur.id; break;
            case Page::Library: vk = "l|" + std::to_string(st.lib_tab); break;
            default: vk = "cfg"; break;
        }
        if (vk != st.view_key) {
            st.view_key = vk;
            st.reset_scroll = true;
        }
    }

    const auto& th = ui.theme();
    const float w = ui.width();
    const float h = ui.height();
    const bool narrow = w < kNarrow;
    ui.clear(th.window_bg);

    // Esc = 返回（详情页）；手机上由系统返回键走 AINO 的 BACK
    if (app.page == Page::Detail && ui.input().key_pressed[aino::KEY_ESC]) {
        app.back();
        ui.request_next_frame();
    }

    Rect screen(0.0f, 0.0f, w, h);
    if (narrow) {
        const float bar = 58.0f;
        Rect content = screen;
        content.cut_bottom(bar);
        Rect body = content;
        // 顶部多留一点：Android 全屏主题下状态栏会压在内容上
        body = body.inset(14.0f, 20.0f);
        const Rect tabbar(0.0f, h - bar, w, bar);
        switch (app.page) {
            case Page::Home: page_home(ui, app, body, true, st.reset_scroll); break;
            case Page::Search: page_search(ui, app, body, true, st); break;
            case Page::Detail: page_detail(ui, app, body, true, st); break;
            case Page::Library: page_library(ui, app, body, true, st); break;
            case Page::Settings: page_settings(ui, app, body, true, st); break;
        }
        draw_tabbar(ui, app, tabbar);
    } else {
        Rect screen2(0.0f, 0.0f, w, h);
        const Rect side = screen2.cut_left(212.0f);
        Rect body = screen2;
        body = body.inset(30.0f, 26.0f);
        switch (app.page) {
            case Page::Home: page_home(ui, app, body, false, st.reset_scroll); break;
            case Page::Search: page_search(ui, app, body, false, st); break;
            case Page::Detail: page_detail(ui, app, body, false, st); break;
            case Page::Library: page_library(ui, app, body, false, st); break;
            case Page::Settings: page_settings(ui, app, body, false, st); break;
        }
        draw_sidebar(ui, app, side);
    }

    st.reset_scroll = false;

    // ---- 帧耗时采样（只在不设 JUYING_TIMING 时零开销地跳过）----
    if (std::getenv("JUYING_TIMING")) {
        static bool beacon = false;
        if (!beacon) {
            beacon = true;
            if (FILE* f = std::fopen((data_dir() + "/timing.log").c_str(), "a")) {
                std::fprintf(f, "beacon timing=1 stress=%d\n", std::getenv("JUYING_STRESS") ? 1 : 0);
                std::fclose(f);
            }
        }
        const double ms = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - t_frame0).count();
        static double sum = 0, mx = 0;
        static int n = 0;
        static int total = 0;
        if (++total > 400) return;
        sum = sum;
        sum += ms;
        if (ms > mx) mx = ms;
        if (++n >= 10 || n == 1) {
            if (FILE* f = std::fopen((data_dir() + "/timing.log").c_str(), "a")) {
                std::fprintf(f, "frames=%d avg=%.2fms max=%.2fms page=%d items=%zu\n", n, sum / n, mx,
                             int(app.page), app.items.size());
                std::fclose(f);
            }
            sum = 0; mx = 0; n = 0;
        }
    }
    if (std::getenv("JUYING_STRESS")) ui.request_next_frame();

    // Toast
    if (!app.toast.empty()) {
        const float tw = std::min(w - 60.0f, ui.text_width(app.toast, 12.5f) + 44.0f);
        const Rect box((w - tw) * 0.5f, h - (narrow ? 96.0f : 54.0f), tw, 34.0f);
        ui.toast(app.toast, box, Style().font(12.5f));
    }
}

}  // namespace jy
