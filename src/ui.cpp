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

#include "douban.h"
#include "feed.h"
#include "platform.h"
#include "text.h"
#include "version.h"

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

// 自己按字符宽度折行。ui.text_height 与实际绘制在宽度上不一定完全一致
// （控件内边距、字距处理），简介这种长文本一差就是几行，直接压到按钮上。
// 这里用同一个 text_width 既排版又算高度，绘制逐行进行，两边必然一致。
// 结果按 (文本, 宽度, 字号, 字重) 缓存：正文一帧只排一次。
const std::vector<std::string>& wrap_lines(aino::Ui& ui, const std::string& text, float width,
                                          float font, int weight = -1) {
    static std::unordered_map<std::string, std::vector<std::string>> cache;
    char keybuf[48];
    std::snprintf(keybuf, sizeof keybuf, "|%.1f|%.1f|%d", width, font, weight);
    std::string key = text;
    key += keybuf;
    const auto hit = cache.find(key);
    if (hit != cache.end()) return hit->second;

    std::vector<std::string> lines;
    std::string line;
    float acc = 0.0f;
    for (size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        size_t n = 1;
        if ((c & 0xE0) == 0xC0) n = 2;
        else if ((c & 0xF0) == 0xE0) n = 3;
        else if ((c & 0xF8) == 0xF0) n = 4;
        if (i + n > text.size()) n = 1;
        const std::string piece = text.substr(i, n);
        i += n;
        if (piece == "\n") {
            lines.push_back(line);
            line.clear();
            acc = 0.0f;
            continue;
        }
        const float w = ui.text_width(piece, font, weight);
        if (acc + w > width && !line.empty()) {
            lines.push_back(line);
            line.clear();
            acc = 0.0f;
            // 行首的空白丢掉，避免下一行首字被顶开
            if (piece == " ") continue;
        }
        line += piece;
        acc += w;
    }
    if (!line.empty()) lines.push_back(line);
    if (lines.empty()) lines.emplace_back();
    if (cache.size() > 512) cache.clear();
    return cache.emplace(std::move(key), std::move(lines)).first->second;
}

// 取前 max_lines 行；超出的部分把最后一行截断补省略号
std::vector<std::string> take_lines(aino::Ui& ui, const std::vector<std::string>& lines,
                                    size_t max_lines, float width, float font, int weight = -1) {
    std::vector<std::string> out;
    if (max_lines == 0) return out;
    if (lines.size() <= max_lines) return lines;
    for (size_t i = 0; i < max_lines; ++i) out.push_back(lines[i]);
    out.back() = elide(ui, out.back() + "…", width, font, weight);
    return out;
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
        // 内缩 1px：描边是以矩形边界为中心画的，贴到视口左边会被裁掉半条
        ui.stroke_rect(Rect(p.x + 1.0f, p.y + 1.0f, p.w - 2.0f, p.h - 2.0f), th.tint.with_alpha(210),
                       kPosterRadius - 1.0f, 2.0f);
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

// 返回实际条目数，*clicked 是点中的下标。
// can_more + on_more：滚到接近底部就回调去拿下一页（首页/榜单共用一套逻辑）。
int draw_grid(aino::Ui& ui, App& app, const std::vector<Vod>& items, const Rect& view, bool narrow,
              bool loading, UiState& st, int* clicked, bool can_more,
              const std::function<void()>& on_more) {
    const Grid g = grid_for(view.w, narrow);
    const int real = int(items.size());
    const int total = real + (loading ? g.cols : 0);
    const int rows = (total + g.cols - 1) / g.cols;
    *clicked = -1;
    const float step = g.ch + g.gap;
    auto sc = ui.scroll(view, float(rows) * step);
    if (st.restore_to >= 0.0f) {
        sc.to(st.restore_to);
        st.restore_to = -1.0f;
        st.anim = sc.y();       // 回到原位时直接吸附，别从上一屏滑过来
        st.anim_key = st.view_key;
    }
    const float target = sc.y();
    if (st.anim_key != st.view_key) {
        st.anim_key = st.view_key;
        st.anim = target;
    }
    // 滚轮一格是 44px 的硬跳变，看起来就是"卡"。把显示偏移按 0.35 缓动追上去，
    // 中间补几帧，观感变成连续滑动；追平后不再请求帧，回到空闲 0% CPU。
    if (std::fabs(target - st.anim) > 0.4f) {
        st.anim += (target - st.anim) * 0.35f;
        ui.request_next_frame();
    } else {
        st.anim = target;
    }
    if (st.anim > target) st.anim = target;
    const float anim = st.anim;
    st.last_offset = anim;

    static const bool kUiDebug = std::getenv("JUYING_UI_DEBUG") != nullptr;
    if (kUiDebug) {
        static float last_log = -1e9f;
        if (std::fabs(anim - last_log) > 0.5f) {
            last_log = anim;
            if (FILE* f = std::fopen((data_dir() + "/ui.log").c_str(), "a")) {
                std::fprintf(f, "anim=%.1f target=%.1f max=%.1f wheel=%.2f view=(%.0f,%.0f %.0fx%.0f) mouse=(%.0f,%.0f)\n",
                             anim, target, sc.max_offset, ui.input().wheel, view.x, view.y, view.w, view.h,
                             ui.input().mouse.x, ui.input().mouse.y);
                std::fclose(f);
            }
        }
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

    // 快到底就预取下一页：留在底部时下一帧自动接上，用户看不到"加载"这一步。
    if (can_more && !loading && on_more && app.now >= app.next_more_at) {
        const float content = float(rows) * step;
        if (anim > 4.0f && anim + view.h >= content - step * 0.9f) on_more();
    }
    return real;
}

// ---------------------------------------------------------------- 页面公共件

void page_title(aino::Ui& ui, const Rect& area, const std::string& title, const std::string& sub,
                float* used) {
    const auto& th = ui.theme();
    ui.heading(title, Rect(area.x, area.y, area.w, 30.0f), Style().font(25.0f).semi_bold());
    if (!sub.empty())
        ui.muted_text(elide(ui, sub, area.w - 4.0f, 12.0f),
                      Rect(area.x, area.y + 34.0f, area.w - 4.0f, 18.0f),
                      Style().font(12.0f).color(th.label3));
    ui.separator(Rect(area.x, area.y + 58.0f, area.w, 1.0f), Style());
    *used = 68.0f;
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

void page_home(aino::Ui& ui, App& app, const Rect& area, bool narrow, UiState& st) {
    const auto& th = ui.theme();
    float used = 0.0f;
    page_title(ui, area, "发现", app.status, &used);
    float y = area.y + used;

    std::vector<std::string> names;
    int idx = app.source_idx;
    for (const auto& s : app.sources) names.push_back(s.enabled ? s.name : (s.name + "（已停用）"));
    if (names.empty()) names.push_back("没有可用的源");
    const float ctl = narrow ? 32.0f : 28.0f;

    // 分类用当前源自己上报的那一份：每个站叫法和数量都不一样，
    // 以前写死「电影/剧集/综艺/动漫」，点了站点没有的分类等于没带参数，
    // 返回的还是全部内容 —— 看起来就是"分类没用"。
    std::vector<std::string> cats{"全部"};
    if (const Source* cur_src = app.current_source())
        for (const auto& c : cur_src->cats) cats.push_back(c.name);
    if (app.category < 0 || app.category >= int(cats.size())) app.category = 0;
    // 分类太多时用下拉，别把一排按钮挤成省略号
    const bool cat_dropdown = cats.size() > size_t(narrow ? 4 : 6);

    if (narrow) {
        if (ui.select(names, &idx, Rect(area.x, y, area.w, ctl))) {
            app.source_idx = idx;
            app.category = 0;
            app.load_home(true);
            ui.request_next_frame();
        }
        y += ctl + 8.0f;
        if (cat_dropdown) {
            int ci = app.category;
            if (ui.select(cats, &ci, Rect(area.x, y, area.w, ctl))) {
                app.category = ci;
                app.load_home(true);
                ui.request_next_frame();
            }
        } else if (ui.segmented(cats, &app.category, Rect(area.x, y, area.w, ctl), Style().font(12.0f))) {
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
        const float cw = cat_dropdown ? 190.0f : std::min(430.0f, row.w - 14.0f);
        const Rect seg(row.x + 14.0f, row.y, cw, row.h);
        if (cat_dropdown) {
            int ci = app.category;
            if (ui.select(cats, &ci, seg)) {
                app.category = ci;
                app.load_home(true);
                ui.request_next_frame();
            }
        } else if (ui.segmented(cats, &app.category, seg)) {
            app.load_home(true);
            ui.request_next_frame();
        }
        y += ctl + 18.0f;
    }

    const float footer = 42.0f;
    Rect view(area.x, y, area.w, std::max(80.0f, area.bottom() - y - footer));
    int clicked = -1;
    if (app.items.empty() && !app.list_loading) {
        const Source* cur_src = app.current_source();
        const char* title = "这个分类还没有内容";
        const char* hint = "换个分类，或试试左侧别的源";
        if (!cur_src || !cur_src->alive) {
            title = "这个源暂时连不上";
            hint = "正在自动换源；也可以点左侧其它源";
        } else if (cur_src->cats.empty()) {
            title = "这个源没有上报分类";
            hint = "看看「全部」里有没有内容";
        }
        ui.empty_state(title, hint, view, Style());
        // 空页面留一个重试入口：网络抖一下就整页空白、只能干看着，很难受
        const Rect retry(view.x + view.w * 0.5f - 52.0f, view.y + 96.0f, 104.0f, 30.0f);
        if (ui.button("重新加载", retry, Style().secondary().font(12.0f))) {
            app.load_home(true);
            ui.request_next_frame();
        }
    } else {
        draw_grid(ui, app, app.items, view, narrow, app.list_loading, st, &clicked,
                  app.list_page < app.list_pages, [&] { app.load_more(); });
    }
    if (clicked >= 0) {
        app.open_detail(app.items[size_t(clicked)]);
        ui.request_next_frame();
    }

    // 底条：以前是「第 x/y 页 + 加载更多按钮」，现在滚到底自动接下一页，
    // 这里只报进度，不再需要点。
    Rect bar(area.x, area.bottom() - 32.0f, area.w, 28.0f);
    const float right_w = narrow ? 150.0f : 190.0f;
    const Rect right(bar.right() - right_w, bar.y, right_w, bar.h);
    std::string left;
    if (!app.items.empty())
        left = std::to_string(app.items.size()) + " 部 · 第 " + std::to_string(app.list_page) + "/" +
               std::to_string(app.list_pages) + " 页";
    if (!left.empty())
        ui.muted_text(left, Rect(bar.x, bar.y, bar.w - right_w - 10.0f, bar.h),
                      Style().font(11.5f).color(th.label4));
    if (app.list_loading) {
        ui.spinner(Rect(right.x, right.y + 4.0f, 20.0f, 20.0f), Style());
        ui.muted_text("正在加载下一页…", Rect(right.x + 26.0f, right.y, right_w - 26.0f, bar.h),
                      Style().font(11.5f).color(th.label3));
    } else if (!app.items.empty() && app.list_page < app.list_pages) {
        ui.muted_text("下滑自动加载", Rect(right.x, right.y, right_w, bar.h),
                      Style().font(11.5f).right().color(th.label4));
    } else if (!app.items.empty()) {
        ui.muted_text("已经到底了", Rect(right.x, right.y, right_w, bar.h),
                      Style().font(11.5f).right().color(th.label4));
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
    y += fh + 8.0f;
    // 进度条以前画在提示文字的 y 上（还往上挪了 14px），
    // 两条直接叠在一起，搜索时那行字永远是花的。顺序改成先条后字。
    if (app.search_busy) {
        ui.progress(float(app.search_done) / float(std::max(1, app.search_total)),
                    Rect(area.x, y, area.w, 3.0f), Style());
        y += 9.0f;
    }

    if (app.search_note.empty() && app.keyword.empty()) {
        // 示例词做成可点的：以前只是提示文字，想试还得自己敲
        ui.muted_text("试试：", Rect(area.x, y, 40.0f, 20.0f), Style().font(11.5f).color(th.label3));
        float cx = area.x + 38.0f;
        for (const char* w : {"三体", "沙丘", "繁花", "Netflix"}) {
            const float cw = ui.text_width(w, 11.5f) + 20.0f;
            const Rect chip(cx, y - 2.0f, cw, 22.0f);
            const Color bg = ui.hovered(chip) ? th.tint.with_alpha(th.is_dark() ? 46 : 26)
                                              : (th.is_dark() ? Color(255, 255, 255, 12) : Color(0, 0, 0, 6));
            ui.fill_rect(chip, bg, 11.0f);
            ui.label(w, chip, Style().font(11.5f).center().color(th.tint));
            if (tap(ui, chip)) {
                app.keyword = w;
                app.search(w);
                ui.request_next_frame();
            }
            cx += cw + 8.0f;
        }
    } else {
        ui.muted_text(app.search_note, Rect(area.x, y, area.w - 90.0f, 18.0f),
                      Style().font(11.5f).color(th.label3));
    }
    y += 24.0f;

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
    draw_grid(ui, app, app.results, view, narrow, app.search_busy, st, &clicked, false, {});
    if (clicked >= 0) {
        app.open_detail(app.results[size_t(clicked)]);
        ui.request_next_frame();
    }
}

// ---------------------------------------------------------------- 榜单

void page_charts(aino::Ui& ui, App& app, const Rect& area, bool narrow, UiState& st) {
    const auto& th = ui.theme();
    float used = 0.0f;
    page_title(ui, area, "榜单", "新剧热播 · 院线正在上映 · 豆瓣高分；点一部自动跨源找片源", &used);
    float y = area.y + used;

    std::vector<std::string> tabs{chart_title(0), chart_title(1), chart_title(2)};
    const Rect seg(area.x, y, narrow ? area.w : 460.0f, narrow ? 32.0f : 28.0f);
    if (ui.segmented(tabs, &app.chart_tab, seg, Style().font(12.0f))) {
        app.load_chart(app.chart_tab, false);
        ui.request_next_frame();
    }
    y += seg.h + 10.0f;

    if (app.chart_tab < 0 || app.chart_tab >= kChartTabs) app.chart_tab = 0;
    const int tab = app.chart_tab;
    const std::vector<Vod>& items = app.charts[tab];

    if (items.empty() && app.chart_time[tab] == 0 && !app.chart_busy[tab]) app.load_chart(tab, false);

    if (app.finding) {
        ui.spinner(Rect(area.x, y + 1.0f, 16.0f, 16.0f), Style());
        ui.muted_text("正在各源找《" + app.finding_name + "》…",
                      Rect(area.x + 22.0f, y, area.w - 22.0f, 18.0f),
                      Style().font(11.5f).color(th.label3));
    } else if (!app.chart_note[tab].empty()) {
        ui.muted_text(app.chart_note[tab], Rect(area.x, y, area.w, 18.0f),
                      Style().font(11.5f).color(th.label3));
    }
    y += 22.0f;

    Rect view(area.x, y, area.w, std::max(80.0f, area.bottom() - y));
    if (items.empty()) {
        if (app.chart_busy[tab]) {
            const Grid g = grid_for(view.w, narrow);
            for (int r = 0; r < 2; ++r)
                for (int c = 0; c < g.cols; ++c) {
                    const Rect b(view.x + float(c) * (g.cw + g.gap),
                                 view.y + float(r) * (g.ch + g.gap), g.cw, g.ch);
                    ui.skeleton(Rect(b.x, b.y, g.cw, g.cw * 1.5f), Style().corner(kPosterRadius));
                    ui.skeleton(Rect(b.x, b.y + g.cw * 1.5f + 6.0f, g.cw * 0.7f, 14.0f),
                                Style().corner(4));
                }
        } else {
            ui.empty_state("榜单没取到", app.chart_note[tab].empty() ? "检查网络后重试" : app.chart_note[tab],
                           view, Style());
            if (ui.button("重新获取", Rect(area.x, y + 96.0f, 110.0f, 30.0f),
                          Style().secondary().font(12.0f))) {
                app.load_chart(tab, true);
                ui.request_next_frame();
            }
        }
        return;
    }

    int clicked = -1;
    draw_grid(ui, app, items, view, narrow, app.chart_busy[tab], st, &clicked,
              app.chart_more[tab], [&] { app.load_chart_more(tab); });
    if (clicked >= 0) {
        const Vod& v = items[size_t(clicked)];
        app.find_and_open(v.name, v.year);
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
    // 简介展开是"这一部"的状态：换片必须收起，否则下一部一进来就是展开的
    if (st.detail_key != app.cur.src + "|" + app.cur.id) {
        st.detail_key = app.cur.src + "|" + app.cur.id;
        st.detail_expanded = false;
    }
    const float pw = narrow ? 104.0f : 190.0f;
    const float ph = pw * 1.5f;

    const std::string body = app.cur.content.empty() ? app.cur.sub : app.cur.content;
    const float info_w = std::max(80.0f, area.w - pw - 20.0f);
    const float body_font = narrow ? 12.0f : 12.5f;
    const Style body_style = Style().font(body_font).color(th.label2);
    const float line_h = ui.line_height(body_font);
    const float body_cap = narrow ? 58.0f : 108.0f;
    const size_t cap_lines = std::max<size_t>(1, size_t(body_cap / std::max(1.0f, line_h)));
    const std::vector<std::string>& all_lines =
        body.empty() ? std::vector<std::string>() : wrap_lines(ui, body, info_w, body_font);
    const bool can_expand = all_lines.size() > cap_lines;
    const std::vector<std::string> body_lines =
        take_lines(ui, all_lines, (can_expand && !st.detail_expanded) ? cap_lines : all_lines.size(),
                   info_w, body_font);
    const float body_h = float(body_lines.size()) * line_h;

    // 内容总高：把①标题②元信息③主演④简介⑤操作行⑥状态行的高度累加成同一个数，
    // 绘制时也按同一串高度前进。以前这里各写各的常量，简介一长就压到按钮上。
    const int hi = history_index(app, app.cur);
    const float title_h = narrow ? 26.0f : 32.0f;
    const float meta_h = 18.0f;
    const float actor_h = app.cur.actor.empty() ? 0.0f : 22.0f;
    const float more_h = can_expand ? 20.0f : 0.0f;
    const float body_block = body_h > 0.0f ? body_h + 4.0f + more_h : 0.0f;
    const bool has_play = hi >= 0 || (!app.cur.routes.empty() && !app.cur.routes[0].eps.empty());
    const float act_h = 38.0f;
    const bool browser_inline = (104.0f + 140.0f + 108.0f) <= info_w;
    const float status_h = app.play_note.empty() ? 0.0f : 18.0f;
    const float info_h = title_h + 2.0f + meta_h + 2.0f + actor_h + body_block + act_h +
                         (browser_inline ? 0.0f : 24.0f) + status_h;
    float head_h = std::max(ph, info_h);
    float routes_h = app.cur.routes.empty() ? 0.0f : 40.0f;
    int ep_cols = narrow ? 4 : 8;
    float ep_h = 0.0f;
    if (!app.cur.routes.empty() && app.detail_route < int(app.cur.routes.size())) {
        const int n = int(app.cur.routes[size_t(app.detail_route)].eps.size());
        const int rows = (n + ep_cols - 1) / ep_cols;
        ep_h = float(rows) * 38.0f + 8.0f;
    }
    const float total_h = 48.0f + head_h + 16.0f + routes_h + ep_h + 24.0f;

    {
        auto sc = ui.scroll(Rect(area.x, area.y, area.w, area.h), total_h);
        if (st.restore_to >= 0.0f) {
            sc.to(st.restore_to);
            st.restore_to = -1.0f;
        }
        st.last_offset = sc.y();
        float y = area.y - sc.y();
        // 顶栏：返回。以前直接用 ghost 按钮、文字左对齐，字贴着矩形左边，
        // 外边距为 0，看着像被切掉；这里自己画，留 10px 内边距 + 圆角悬停。
        {
            const Rect pill(area.x, y + 2.0f, 88.0f, 30.0f);
            const bool hov = ui.hovered(pill);
            if (hov) {
                ui.fill_rect(pill, th.is_dark() ? Color(255, 255, 255, 16) : Color(0, 0, 0, 7), 9.0f);
                ui.set_cursor(Cursor::Hand);
            }
            ui.label("‹", Rect(pill.x + 11.0f, pill.y, 12.0f, pill.h),
                     Style().font(17.0f).color(hov ? th.label : th.label2));
            ui.label("返回", Rect(pill.x + 26.0f, pill.y, pill.w - 26.0f, pill.h),
                     Style().font(12.0f).color(hov ? th.label : th.label2));
            if (tap(ui, pill)) {
                app.back();
                ui.request_next_frame();
            }
        }
        y += 44.0f;

        if (app.detail_loading) {
            ui.progress(0.4f, Rect(area.x, y - 2.0f, area.w, 3.0f), Style());
        }

        // 头图 + 信息
        const Rect pbox(area.x, y, pw, ph);
        poster(ui, app, app.cur, pbox, 10.0f);
        const Rect info(area.x + pw + 20.0f, y, info_w, head_h);
        float iy = info.y;
        ui.heading(elide(ui, app.cur.name, info.w, narrow ? 18.0f : 24.0f, 700),
                   Rect(info.x, iy, info.w, title_h),
                   Style().font(narrow ? 18.0f : 24.0f).bold());
        iy += title_h + 2.0f;
        ui.label(elide(ui, meta_line(app.cur), info.w, 12.0f), Rect(info.x, iy, info.w, meta_h),
                 Style().font(12.0f).color(th.label3));
        iy += meta_h + 2.0f;
        if (actor_h > 0.0f) {
            ui.label(elide(ui, "主演 " + app.cur.actor, info.w, 11.5f), Rect(info.x, iy, info.w, actor_h),
                     Style().font(11.5f).color(th.label3));
            iy += actor_h;
        }
        if (body_h > 0.0f) {
            for (size_t i = 0; i < body_lines.size(); ++i)
                ui.label(body_lines[i], Rect(info.x, iy + float(i) * line_h, info.w, line_h),
                         body_style);
            iy += body_h;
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
            Rect act(info.x, iy, info.w, 30.0f);
            const bool fav = app.is_fav(app.cur.src, app.cur.id);
            if (ui.button(fav ? "★ 已收藏" : "☆ 收藏", Rect(act.x, act.y, 96.0f, act.h),
                          Style().secondary().font(12.0f))) {
                app.toggle_fav(app.cur);
                ui.request_next_frame();
            }
            const float bx = act.x + 104.0f;
            // 「继续播放」也走完整解析链路（有缓存时基本是瞬开），
            // 以前直接把历史里的直链丢给播放器，链接过期就只剩一句"失效"。
            int resume_ep = 0;
            if (!app.cur.routes.empty() && app.detail_route < int(app.cur.routes.size())) {
                const Route& rr = app.cur.routes[size_t(app.detail_route)];
                if (hi >= 0) {
                    for (int j = 0; j < int(rr.eps.size()); ++j)
                        if (rr.eps[size_t(j)].name == app.hist[size_t(hi)].ep) {
                            resume_ep = j;
                            break;
                        }
                }
            }
            if (has_play) {
                const std::string label =
                    hi >= 0 ? ("继续 " + app.hist[size_t(hi)].ep)
                            : ("播放 " + app.cur.routes[0].eps[0].name);
                if (ui.button(elide(ui, label, 124.0f, 12.0f), Rect(bx, act.y, 132.0f, act.h),
                              Style().primary().font(12.0f))) {
                    app.play(hi >= 0 ? app.detail_route : 0, resume_ep);
                    ui.request_next_frame();
                }
            }
            if (!app.cur.routes.empty() && app.detail_route < int(app.cur.routes.size()) &&
                !app.cur.routes[size_t(app.detail_route)].eps.empty()) {
                // 窄屏放不下就放到操作行下面的「链接式」按钮，别把它挤没
                bool opened = false;
                if (browser_inline) {
                    opened = ui.button("在浏览器打开", Rect(bx + 140.0f, act.y, 108.0f, act.h),
                                       Style().ghost().font(11.5f));
                } else {
                    const Rect rb(act.x, act.y + act.h + 1.0f, 120.0f, 22.0f);
                    ui.label("在浏览器打开 ›", rb, Style().font(11.0f).color(th.tint));
                    opened = tap(ui, rb);
                }
                if (opened) {
                    // 打开的是"当前这一集"的页面，而不是永远第一集
                    const Route& rr = app.cur.routes[size_t(app.detail_route)];
                    std::string target = rr.eps[0].url;
                    if (hi >= 0) {
                        for (const auto& e : rr.eps)
                            if (e.name == app.hist[size_t(hi)].ep) {
                                target = e.url;
                                break;
                            }
                    }
                    if (!open_external(target)) app.toast_now("打不开这个地址");
                    ui.request_next_frame();
                }
            }
            iy += act_h + (browser_inline ? 0.0f : 24.0f);
        }
        if (status_h > 0.0f) {
            ui.label(elide(ui, app.play_note, info.w - 4.0f, 11.0f), Rect(info.x, iy, info.w - 4.0f, status_h),
                     Style().font(11.0f).color(th.label3));
        }
        y += head_h + 16.0f;

        if (app.cur.routes.empty()) {
            if (!app.detail_loading) {
                ui.muted_text("这个条目没有可用的播放地址（该源未提供 vod_play_url）",
                              Rect(area.x, y, area.w, 24.0f), Style().font(12.0f).color(th.label3));
                // 详情偶尔会拉失败/拿到空线路：给个重试，别让人退出去重进
                const Rect retry(area.x, y + 30.0f, 104.0f, 28.0f);
                if (ui.button("重新拉取", retry, Style().secondary().font(12.0f))) {
                    app.open_detail(app.cur);
                    ui.request_next_frame();
                }
            }
            return;
        }

        // 线路（右侧留一个「跳到最新」，几百集的长剧不用一路滑到底）
        {
            std::vector<std::string> labels;
            int max_eps = 0;
            for (size_t i = 0; i < app.cur.routes.size(); ++i) {
                labels.push_back(app.cur.routes[i].name + "(" + std::to_string(app.cur.routes[i].eps.size()) + ")");
                max_eps = std::max(max_eps, int(app.cur.routes[i].eps.size()));
            }
            const bool has_jump = max_eps > ep_cols * 2;
            const float tabs_w = area.w - (has_jump ? 100.0f : 0.0f);
            if (ui.tabs(labels, &app.detail_route, Rect(area.x, y, tabs_w, 36.0f), Style().font(12.0f))) {
                ui.request_next_frame();
            }
            if (has_jump) {
                const Rect jump(area.x + tabs_w + 8.0f, y + 5.0f, 88.0f, 28.0f);
                if (ui.button("跳到最新", jump, Style().ghost().font(11.0f))) {
                    sc.to(y + 40.0f - area.y);
                    ui.request_next_frame();
                }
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
        int remove_at = -1;
        {
        auto sc = ui.scroll(view, float(int(app.favs.size())) * row_h);
        if (st.restore_to >= 0.0f) {
            sc.to(st.restore_to);
            st.restore_to = -1.0f;
        }
        st.last_offset = sc.y();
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
            ui.label(elide(ui, meta, row.w - tw - 116.0f, 11.5f),
                     Rect(tx, row.y + 32.0f, row.w - tw - 116.0f, 16.0f),
                     Style().font(11.5f).color(th.label3));
            const Rect del(row.right() - 66.0f, row.y + row.h * 0.5f - 13.0f, 56.0f, 26.0f);
            if (ui.button("移除", del, Style().ghost().font(11.0f))) {
                remove_at = i;
                ui.request_next_frame();
            }
            if (tap(ui, row, &del)) {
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
        if (remove_at >= 0) app.remove_fav(remove_at);
    } else {
        if (app.hist.empty()) {
            ui.empty_state("还没有播放记录", "选一集播放后会自动记下", view, Style());
            return;
        }
        const float row_h = narrow ? 84.0f : 92.0f;
        int remove_at = -1;
        {
        auto sc = ui.scroll(view, float(int(app.hist.size())) * row_h);
        if (st.restore_to >= 0.0f) {
            sc.to(st.restore_to);
            st.restore_to = -1.0f;
        }
        st.last_offset = sc.y();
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
            ui.label(elide(ui, h.name, row.w - tw - 220.0f, 13.5f, 600),
                     Rect(tx, row.y + 10.0f, row.w - tw - 220.0f, 20.0f),
                     Style().font(13.5f).weight(600).color(th.label));
            ui.label(elide(ui, h.route + " · " + h.ep + " · " + app.source_label(h.src), row.w - tw - 220.0f, 11.5f),
                     Rect(tx, row.y + 32.0f, row.w - tw - 220.0f, 16.0f),
                     Style().font(11.5f).color(th.label3));
            const Rect btn(row.right() - 148.0f, row.y + row.h * 0.5f - 15.0f, 76.0f, 30.0f);
            if (ui.button("继续播放", btn, Style().primary().font(11.5f))) {
                app.play_url_direct(h.url, h.ep);
                ui.request_next_frame();
            }
            const Rect del(row.right() - 66.0f, row.y + row.h * 0.5f - 13.0f, 56.0f, 26.0f);
            if (ui.button("删除", del, Style().ghost().font(11.0f))) {
                remove_at = i;
                ui.request_next_frame();
            }
            // 「继续播放」按下的那次点击不能被整行接走，否则会同时开播又跳详情
            if (tap(ui, row, &btn) && !del.contains(ui.input().mouse.x, ui.input().mouse.y)) {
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
        if (remove_at >= 0) app.remove_hist(remove_at);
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
    const float feed_h = 68.0f + 20.0f * float(app.feeds.size());
    const float player_h = narrow ? 106.0f : 92.0f;
    // 各段高度加起来（以前这个常量比实际少算 80 多像素，最后一屏内容被切掉）
    const float total = 600.0f + feed_h + sources_h + (narrow ? 14.0f : 0.0f);
    auto sc = ui.scroll(Rect(area.x, top, area.w, area.bottom() - top), total);
    if (st.restore_to >= 0.0f) {
        sc.to(st.restore_to);
        st.restore_to = -1.0f;
    }
    st.last_offset = sc.y();
    float y = top - sc.y();

    auto card = [&](float h) {
        // 卡片描边是沿矩形边界画的，贴着裁切区左边会被啃掉半条 → 右边也让 1px
        const Rect r(area.x + 1.0f, y, card_w - 2.0f, h);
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
        const Rect c = card(player_h);
        const Rect r1 = row_at(c, 0, 40.0f);
        ui.label("播放器路径", Rect(r1.x, r1.y, 110.0f, r1.h), Style().font(13.0f));
        if (ui.input(&app.player_path, Rect(r1.x + 112.0f, r1.y + 7.0f, r1.w - 112.0f, 26.0f),
                     Style().font(11.5f).hint("留空自动探测 PotPlayer / VLC / mpv"))) {
            app.save_config();
        }
        ui.muted_text("m3u8 直链交给本机播放器；找不到播放器时会把链接复制到剪贴板。",
                      Rect(c.x + 14.0f, c.y + 54.0f, c.w - 28.0f, 28.0f),
                      Style().font(11.0f).color(th.label3).wrap_text());
        y += player_h + 18.0f;
    }

    // 在线源清单
    group("源清单（多份清单合并）");
    {
        const float fh = 20.0f * float(app.feeds.size());
        const Rect c = card(68.0f + fh);
        const Rect r1 = row_at(c, 0, 36.0f);
        if (!app.feeds.empty())
            ui.input(&app.feeds[0].url, Rect(r1.x, r1.y + 4.0f, r1.w - 108.0f, 26.0f),
                     Style().font(11.0f).hint("主清单地址（JSON）"));
        if (app.feed_busy) {
            ui.spinner(Rect(r1.right() - 100.0f, r1.y + 8.0f, 18.0f, 18.0f), Style());
            ui.muted_text("更新中…", Rect(r1.right() - 76.0f, r1.y + 4.0f, 76.0f, 26.0f),
                          Style().font(11.0f).color(th.label3));
        } else if (ui.button("立即更新", Rect(r1.right() - 100.0f, r1.y + 4.0f, 100.0f, 26.0f),
                             Style().primary().font(11.5f))) {
            app.refresh_sources_online(true);
            ui.request_next_frame();
        }
        float fy = c.y + 44.0f;
        for (size_t i = 0; i < app.feeds.size(); ++i) {
            const App::Feed& f = app.feeds[i];
            const bool running = app.feed_busy;
            const bool known = !f.note.empty();   // 本次进程还没拉过：别显示成"不可用"
            const bool good = f.ok && !running;
            const Color dot = (!known || running) ? th.label4
                                                  : (good ? Color(46, 168, 92, 255) : Color(214, 96, 84, 255));
            ui.fill_circle(c.x + 20.0f, fy + 9.0f, 3.0f, dot);
            std::string line = host_of(f.url);
            if (i == 0) line += "（主）";
            if (running) line += " · 拉取中…";
            else if (!known) line += " · 本次未更新";
            else if (good) line += " · " + f.note;
            else line += " · 不可用：" + (f.note.empty() ? std::string("无返回") : f.note);
            ui.muted_text(elide(ui, line, c.w - 46.0f, 11.0f), Rect(c.x + 32.0f, fy, c.w - 46.0f, 18.0f),
                          Style().font(11.0f).color(!known || running || good ? th.label3
                                                                             : Color(214, 96, 84, 255)));
            fy += 20.0f;
        }
        char when[80] = "从未更新";
        if (app.feed_time > 0) {
            const std::time_t t = static_cast<std::time_t>(app.feed_time);
            std::tm tmv{};
#ifdef _WIN32
            localtime_s(&tmv, &t);
#else
            localtime_r(&t, &tmv);
#endif
            std::snprintf(when, sizeof when, "%02d-%02d %02d:%02d 更新 · 合并 %d 源（去重 %d）",
                          tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, app.feed_count,
                          app.feed_dup);
        }
        const std::string when_s(when);
        const std::string note = app.feed_note.empty() ? when_s : (when_s + " · " + app.feed_note);
        ui.muted_text(elide(ui, note, c.w - 28.0f, 11.0f),
                      Rect(c.x + 14.0f, fy + 2.0f, c.w - 28.0f, 18.0f),
                      Style().font(11.0f).color(th.label4));
        y += 68.0f + fh + 18.0f;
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
            const std::string state =
                !s.enabled ? "已停用" : (s.cats.empty() ? "未探测" : std::to_string(s.cats.size()) + " 个分类");
            ui.muted_text(state, Rect(r.x + 150.0f, r.y, 96.0f, r.h),
                          Style().font(11.0f).color(s.enabled && !s.cats.empty() ? th.green : th.label3));
            bool on = s.enabled;
            if (ui.toggle(&on, Rect(r.right() - 46.0f, r.y + (row_h - 24.0f) * 0.5f, 44.0f, 24.0f))) {
                s.enabled = on;
                app.save_config();
                // 把当前正在看的源关掉：立刻切到下一个可用源，否则首页停在"已停用"
                if (!on && int(i) == app.source_idx) {
                    for (size_t k = 0; k < app.sources.size(); ++k) {
                        if (app.sources[k].enabled) {
                            app.source_idx = int(k);
                            app.category = 0;
                            app.load_home(true);
                            break;
                        }
                    }
                }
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
                s.key = "u" + std::to_string(static_cast<long long>(std::time(nullptr)));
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
        const Rect c = card(118.0f);
        char buf[200];
        std::snprintf(buf, sizeof buf, "聚影 v%s · aino %s · 海报缓存 %d 张", JY_VERSION, AINO_VERSION,
                      app.posters.count());
        ui.label(buf, Rect(c.x + 14.0f, c.y + 10.0f, c.w - 28.0f, 20.0f), Style().font(12.5f));
        ui.muted_text(elide(ui, "数据目录：" + data_dir(), c.w - 28.0f, 11.0f),
                      Rect(c.x + 14.0f, c.y + 32.0f, c.w - 28.0f, 18.0f),
                      Style().font(11.0f).color(th.label3));
        // 检测更新：拉 GitHub 最新 release，有新版本就直接打开发布页
        const Rect b1(c.x + 14.0f, c.y + 56.0f, 96.0f, 28.0f);
        const Rect b2(c.x + 118.0f, c.y + 56.0f, 84.0f, 28.0f);
        const Rect b3(c.right() - 152.0f, c.y + 56.0f, 138.0f, 28.0f);
        if (app.update_busy) {
            ui.spinner(Rect(b1.x + 2.0f, b1.y + 6.0f, 16.0f, 16.0f), Style());
            ui.muted_text("检查中…", Rect(b1.x + 24.0f, b1.y, 100.0f, 28.0f),
                          Style().font(11.5f).color(th.label3));
        } else if (ui.button("检查更新", b1, Style().secondary().font(11.5f))) {
            app.check_update();
            ui.request_next_frame();
        }
        if (ui.button("发布页", b2, Style().ghost().font(11.5f))) {
            open_external(JY_RELEASES_URL);
            ui.request_next_frame();
        }
        if (b3.x > b2.right() + 8.0f &&
            ui.button("重新探测全部源", b3, Style().ghost().font(11.0f))) {
            app.check_sources(true);
            ui.request_next_frame();
        }
        if (!app.update_note.empty())
            ui.muted_text(elide(ui, app.update_note, c.w - 28.0f, 10.5f),
                          Rect(c.x + 14.0f, c.y + 90.0f, c.w - 28.0f, 16.0f),
                          Style().font(10.5f).color(th.tint));
        y += 118.0f;
    }
}

// ---------------------------------------------------------------- 框架

void draw_sidebar(aino::Ui& ui, App& app, const Rect& box, UiState& st) {
    const auto& th = ui.theme();
    ui.fill_rect(box, th.sidebar_bg);
    ui.separator(Rect(box.right() - 1.0f, box.y, 1.0f, box.h), Style());

    float y = box.y + 22.0f;
    ui.heading("聚影", Rect(box.x + 22.0f, y, box.w - 40.0f, 28.0f), Style().font(20.0f).bold());
    ui.label("聚合播放", Rect(box.x + 22.0f, y + 27.0f, box.w - 40.0f, 16.0f),
             Style().font(11.0f).color(th.label3));
    y += 58.0f;

    struct Nav { const char* text; Page page; };
    const Nav navs[] = {{"发现", Page::Home},  {"榜单", Page::Charts}, {"搜索", Page::Search},
                        {"我的", Page::Library}, {"设置", Page::Settings}};
    for (const Nav& n : navs) {
        const Rect r(box.x + 10.0f, y, box.w - 20.0f, 34.0f);
        if (ui.nav_item(n.text, app.page == n.page, r, Style().font(13.0f))) {
            if (app.page == n.page) st.reset_scroll = true;   // 再点一次 = 回到顶部
            else app.go(n.page);
            ui.request_next_frame();
        }
        y += 36.0f;
    }

    // 源状态
    y += 14.0f;
    ui.label("数据源", Rect(box.x + 22.0f, y, box.w - 40.0f, 18.0f),
             Style().font(11.0f).semi_bold().color(th.label3));
    y += 20.0f;
    int online = 0;
    for (const auto& s : app.sources)
        if (s.enabled && !s.cats.empty()) ++online;
    ui.label(std::to_string(online) + " / " + std::to_string(app.sources.size()) + " 个源已就绪",
             Rect(box.x + 22.0f, y, box.w - 40.0f, 18.0f), Style().font(11.0f).color(th.label3));
    y += 24.0f;

    // 源多的时候（在线清单合并后常有三四十个）这一栏必须能滚，
    // 以前画到窗口底部就 break，后面的源根本点不到。
    const float row_h = 21.0f;
    Rect list(box.x, y, box.w, std::max(40.0f, box.bottom() - y - 10.0f));
    auto sc = ui.scroll(list, float(app.sources.size()) * row_h);
    float ry = list.y - sc.y();
    for (size_t i = 0; i < app.sources.size(); ++i, ry += row_h) {
        if (ry + row_h < list.y || ry > list.bottom()) continue;
        const Source& s = app.sources[i];
        const bool ok = s.enabled && !s.cats.empty();
        const Rect row(box.x + 14.0f, ry - 2.0f, box.w - 28.0f, 20.0f);
        const bool active = int(i) == app.source_idx;
        if (ui.hovered(row) && s.enabled) {
            ui.fill_rect(row, th.is_dark() ? Color(255, 255, 255, 10) : Color(0, 0, 0, 6), 6.0f);
        }
        if (active) ui.fill_rect(row, th.tint.with_alpha(th.is_dark() ? 34 : 22), 6.0f);
        const Color dot = !s.enabled ? th.label4 : (ok ? th.green : th.orange);
        ui.fill_circle(box.x + 27.0f, ry + 6.0f, 3.5f, dot);
        ui.label(elide(ui, s.name, box.w - 70.0f, 11.5f), Rect(box.x + 38.0f, ry - 2.0f, box.w - 70.0f, 18.0f),
                 Style().font(11.5f).color(active ? th.tint : th.label2).weight(active ? 600 : 400));
        // 侧栏直接切源：以前这里只是展示，想换源得回首页拉下拉
        if (s.enabled && tap(ui, row)) {
            if (app.source_idx != int(i)) {
                app.source_idx = int(i);
                app.category = 0;
                app.load_home(true);
            } else if (app.page != Page::Home) {
                app.go(Page::Home);
            } else {
                st.reset_scroll = true;
            }
            ui.request_next_frame();
        }
    }
}

void draw_tabbar(aino::Ui& ui, App& app, const Rect& box, UiState& st) {
    const auto& th = ui.theme();
    ui.fill_rect(box, th.is_dark() ? th.card_bg : Color(255, 255, 255, 245));
    ui.separator(Rect(box.x, box.y, box.w, 1.0f), Style());

    struct Tab { const char* text; Page page; };
    const Tab tabs[] = {{"发现", Page::Home},   {"榜单", Page::Charts}, {"搜索", Page::Search},
                        {"我的", Page::Library}, {"设置", Page::Settings}};
    const int kTabs = int(sizeof(tabs) / sizeof(tabs[0]));
    const float w = box.w / float(kTabs);
    for (int i = 0; i < kTabs; ++i) {
        const Rect r(box.x + float(i) * w, box.y, w, box.h);
        const bool active = app.page == tabs[i].page;
        const Color fg = active ? th.tint : th.label3;
        if (active)
            ui.fill_rect(Rect(r.x + 12.0f, r.y + 7.0f, r.w - 24.0f, r.h - 14.0f),
                         th.tint.with_alpha(th.is_dark() ? 26 : 16), 12.0f);
        ui.label(tabs[i].text, Rect(r.x, r.y + 8.0f, r.w, 26.0f),
                 Style().font(13.0f).center().weight(active ? 600 : 400).color(fg));
        if (active) ui.fill_rect(Rect(r.x + r.w * 0.5f - 9.0f, r.y + 44.0f, 18.0f, 3.0f), th.tint, 2.0f);
        if (tap(ui, r)) {
            if (active) st.reset_scroll = true;   // 再点一次 = 回到顶部
            else app.go(tabs[i].page);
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

    // 滚动位置的记忆规则：
    //   · 同一页但换了内容（换源/换分类/换关键词/换片/换标签）→ 回到顶部；
    //   · 换了页（列表 ↔ 详情、切到别的栏目）→ 回到**上次离开这一页时的位置**。
    // 以前一律归零，从详情返回就跳回第一屏，翻了三屏找到的片全白找了。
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
            case Page::Charts: vk = "c|" + std::to_string(app.chart_tab); break;
            default: vk = "cfg"; break;
        }
        if (vk != st.view_key) {
            const bool same_page = !st.view_key.empty() && st.view_key[0] == vk[0];
            if (same_page) {
                st.restore_to = 0.0f;
            } else {
                const auto it = st.scroll_mem.find(vk);
                st.restore_to = (it == st.scroll_mem.end()) ? 0.0f : it->second;
            }
            st.view_key = vk;
            st.anim_key.clear();
        }
        if (st.reset_scroll) {   // 点当前标签 = 回到顶部
            st.restore_to = 0.0f;
            st.reset_scroll = false;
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
        const float bar = 64.0f;
        Rect content = screen;
        content.cut_bottom(bar);
        Rect body = content;
        // 顶部多留一点：Android 全屏主题下状态栏会压在内容上
        body = body.inset(18.0f, 18.0f);
        const Rect tabbar(0.0f, h - bar, w, bar);
        switch (app.page) {
            case Page::Home: page_home(ui, app, body, true, st); break;
            case Page::Search: page_search(ui, app, body, true, st); break;
            case Page::Detail: page_detail(ui, app, body, true, st); break;
            case Page::Library: page_library(ui, app, body, true, st); break;
            case Page::Settings: page_settings(ui, app, body, true, st); break;
            case Page::Charts: page_charts(ui, app, body, true, st); break;
        }
        draw_tabbar(ui, app, tabbar, st);
    } else {
        Rect screen2(0.0f, 0.0f, w, h);
        const Rect side = screen2.cut_left(212.0f);
        Rect body = screen2;
        body = body.inset(34.0f, 26.0f);
        switch (app.page) {
            case Page::Home: page_home(ui, app, body, false, st); break;
            case Page::Search: page_search(ui, app, body, false, st); break;
            case Page::Detail: page_detail(ui, app, body, false, st); break;
            case Page::Library: page_library(ui, app, body, false, st); break;
            case Page::Settings: page_settings(ui, app, body, false, st); break;
            case Page::Charts: page_charts(ui, app, body, false, st); break;
        }
        draw_sidebar(ui, app, side, st);
    }

    // 记下这一屏停在哪，下次回到这一页时恢复
    if (!st.view_key.empty()) {
        if (st.scroll_mem.size() > 64) st.scroll_mem.clear();   // 搜索关键词换来换去，别无限涨
        st.scroll_mem[st.view_key] = st.last_offset;
    }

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
