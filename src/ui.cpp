// 聚影 JuYing · 原创放映室 UI（v2 · 全链路一镜到底动效）
// 冷玄黑 #0B0C0E + 雪花白 #F2F4F7 + 放映金 #E2B659 + 衬线片名 + 居中悬浮磨砂胶囊导航 + Win32 无边框窗口。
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
#include "platform.h"
#include "text.h"
#include "version.h"

namespace jy {

using aino::Color;
using aino::Cursor;
using aino::Rect;
using aino::Style;
using aino::SystemIcon;
using aino::Transform;
using aino::Vec2;

namespace {

constexpr float kNarrow = 760.0f;
constexpr float kTopBarH = 64.0f;
constexpr float kCardRadius = 10.0f;
constexpr int kEpChunk = 20;

// ---------------------------------------------------------------- 聚影原创色盘（放映室暗/浅）

aino::Theme make_projection_dark() {
    aino::Theme t = aino::Theme::dark();
    t.font_family = pick_ui_font(false);
    t.font_family_mono = pick_ui_font(true);  // 借 mono 通道承载中文衬线体（Noto Serif SC / STSong）
    t.window_bg = Color::hex(0x0B0C0E);
    t.sidebar_bg = Color::hex(0x0B0C0E);
    t.title_bg = Color::hex(0x0B0C0E);
    t.card_bg = Color::hex(0x121418);
    t.control_bg = Color::hex(0x191C22);
    t.popover_bg = Color::hex(0x191C22);
    t.tooltip_bg = Color::hex(0x22262E);
    t.label = Color::hex(0xF2F4F7);
    t.label2 = Color(242, 244, 247, 184);
    t.label3 = Color(242, 244, 247, 128);
    t.label4 = Color(242, 244, 247, 86);
    t.separator = Color(242, 244, 247, 21);
    t.input_border = Color(242, 244, 247, 34);
    t.fill = Color(242, 244, 247, 18);
    t.fill_hover = Color(242, 244, 247, 34);
    t.fill_press = Color(242, 244, 247, 50);
    t.red = Color::hex(0xE5534B);
    t.orange = Color::hex(0xE2B659);
    t.yellow = Color::hex(0xE2B659);
    t.green = Color::hex(0x63C78A);
    t.set_tint(Color::hex(0xE2B659));
    return t;
}

aino::Theme make_projection_light() {
    aino::Theme t = aino::Theme::light();
    t.font_family = pick_ui_font(false);
    t.font_family_mono = pick_ui_font(true);
    t.window_bg = Color::hex(0xF5F6F8);
    t.sidebar_bg = Color::hex(0xFFFFFF);
    t.title_bg = Color::hex(0xF5F6F8);
    t.card_bg = Color::hex(0xFFFFFF);
    t.control_bg = Color::hex(0xECEEF2);
    t.popover_bg = Color::hex(0xFFFFFF);
    t.tooltip_bg = Color::hex(0xFFFFFF);
    t.label = Color::hex(0x121418);
    t.label2 = Color(18, 20, 24, 184);
    t.label3 = Color(18, 20, 24, 136);
    t.label4 = Color(18, 20, 24, 92);
    t.separator = Color(15, 18, 24, 24);
    t.input_border = Color(15, 18, 24, 42);
    t.fill = Color(15, 18, 24, 15);
    t.fill_hover = Color(15, 18, 24, 28);
    t.fill_press = Color(15, 18, 24, 44);
    t.red = Color::hex(0xC53030);
    t.orange = Color::hex(0xB8841E);
    t.yellow = Color::hex(0xB8841E);
    t.green = Color::hex(0x1F8A4D);
    t.set_tint(Color::hex(0xB8841E));
    return t;
}

Color c_gold(const aino::Theme& th) { return th.is_dark() ? Color::hex(0xE2B659) : Color::hex(0xB8841E); }
Color c_gold_soft(const aino::Theme& th) { return c_gold(th).with_alpha(th.is_dark() ? 38 : 30); }
Color c_surface(const aino::Theme& th) { return th.is_dark() ? Color::hex(0x121418) : Color::hex(0xFFFFFF); }
Color c_raised(const aino::Theme& th) { return th.is_dark() ? Color::hex(0x191C22) : Color::hex(0xECEEF2); }
Color c_primary_bg(const aino::Theme& th) { return th.is_dark() ? Color::hex(0xF2F4F7) : Color::hex(0x121418); }
Color c_primary_fg(const aino::Theme& th) { return th.is_dark() ? Color::hex(0x0B0C0E) : Color::hex(0xF5F6F8); }
Color c_close_hover() { return Color::hex(0xD93830); }

uint64_t fnv64(const std::string& s, uint64_t seed = 14695981039346656037ULL) {
    uint64_t h = seed;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

float clamp01(float v) { return std::max(0.0f, std::min(1.0f, v)); }

float lerpf(float a, float b, float t) { return a + (b - a) * t; }

Rect lerp_rect(const Rect& a, const Rect& b, float t) {
    return Rect(lerpf(a.x, b.x, t), lerpf(a.y, b.y, t), lerpf(a.w, b.w, t), lerpf(a.h, b.h, t));
}

Color mix_color(const Color& a, const Color& b, float t) {
    t = clamp01(t);
    auto lerp = [t](uint8_t x, uint8_t y) {
        return uint8_t(std::lround(float(x) + (float(y) - float(x)) * t));
    };
    return Color(lerp(a.r, b.r), lerp(a.g, b.g), lerp(a.b, b.b), lerp(a.a, b.a));
}

// ---------------------------------------------------------------- 一镜到底动画编排原语

// 触发共享元素飞行转场（任何海报卡 / 巨幕 → 详情页）
void start_morph(UiState& st, const Rect& from, const std::string& pic, const std::string& title, float now) {
    st.morph.active = true;
    st.morph.reverse = false;
    st.morph.from_rect = from;
    st.morph.pic = pic;
    st.morph.title = title;
    st.morph.start_t = now;
}

// 触发详情返回微缩收尾转场
void start_reverse_morph(UiState& st, const App& app, float now) {
    if (st.morph.last_detail_poster.w <= 10.0f) return;
    st.morph.active = true;
    st.morph.reverse = true;
    st.morph.from_rect = st.morph.last_detail_poster;
    st.morph.pic = app.cur.pic;
    st.morph.title = app.cur.name;
    st.morph.start_t = now;
}

// 计算阶梯入场进度（staggered choreography，返回 0..1）
float stagger_progress(float elapsed, float delay, float dur) {
    if (elapsed <= delay) return 0.0f;
    if (elapsed >= delay + dur) return 1.0f;
    return aino::easing::out_quint((elapsed - delay) / dur);
}

// 帧率无关指数阻尼顺滑滚动（60Hz / 120Hz / 144Hz 手感完全一致）
float update_smooth_scroll(aino::Ui& ui, const Rect& area, float total_h, UiState& st) {
    auto sc = ui.scroll(area, total_h);
    if (st.restore_to >= 0.0f) {
        sc.to(st.restore_to);
        st.restore_to = -1.0f;
        st.anim = sc.y();
        st.anim_key = st.view_key;
    }
    const float target = sc.y();
    if (st.anim_key != st.view_key) {
        st.anim_key = st.view_key;
        st.anim = target;
    }
    const float diff = target - st.anim;
    if (std::fabs(diff) > 0.35f) {
        const float dt = std::max(0.002f, std::min(0.05f, ui.frame_dt()));
        const float k = 1.0f - std::exp(-20.0f * dt);
        st.anim += diff * k;
        ui.request_animation_frame();
    } else {
        st.anim = target;
    }
    st.last_offset = st.anim;
    return st.anim;
}

// 共享滑动胶囊指示器（所有分段 / 频道 / 星期条一镜到底丝滑跟手滑移）
Rect draw_sliding_pill(aino::Ui& ui, uint64_t id_base, const Rect& target,
                       const Color& fill, float radius, const Color& border = Color::none()) {
    const float x = ui.tween(id_base ^ 0x11ULL, target.x, 0.30f, aino::easing::out_quint);
    const float y = ui.tween(id_base ^ 0x22ULL, target.y, 0.30f, aino::easing::out_quint);
    const float w = ui.tween(id_base ^ 0x33ULL, target.w, 0.30f, aino::easing::out_quint);
    const float h = ui.tween(id_base ^ 0x44ULL, target.h, 0.30f, aino::easing::out_quint);
    const Rect r(x, y, w, h);
    if (fill.a > 0) ui.fill_rect(r, fill, radius);
    if (!border.is_none() && border.a > 0) ui.stroke_rect(r, border, radius, 1.0f);
    return r;
}

// 按压缩放辅助（带微回弹，赋予实体重量感）
struct PressScope {
    aino::Ui& ui;
    bool pushed = false;
    PressScope(aino::Ui& u, const Rect& box, uint64_t id, bool pressed, float min_scale = 0.96f) : ui(u) {
        const float pt = ui.tween(id, pressed ? 1.0f : 0.0f, 0.11f, aino::easing::out_cubic);
        if (pt > 0.005f) {
            Transform tf;
            tf.scale = 1.0f - (1.0f - min_scale) * pt;
            tf.origin = Vec2(box.cx(), box.cy());
            ui.push_transform(tf);
            pushed = true;
        }
    }
    ~PressScope() {
        if (pushed) ui.pop_transform();
    }
};

// 平滑横向渐变（按物理像素边界精确对齐、零重叠，彻底消除半透明竖纹）
void fill_rect_hgrad(aino::Ui& ui, const Rect& r, const Color& left, const Color& right) {
    if (r.w <= 0.5f || r.h <= 0.5f) return;
    const float dpi = std::max(1.0f, ui.dpi_scale());
    const int x_start = int(std::lround(r.x * dpi));
    const int x_end = int(std::lround(r.right() * dpi));
    const int total_px = x_end - x_start;
    if (total_px <= 0) return;
    const int steps = std::max(1, std::min(total_px, int(std::ceil(float(total_px) / 4.0f))));
    // 保留原有逐段配色，把数百次竖条光栅化改为一次行连续的缓存贴图。
    // 位移不参与缓存键；滚动和转场继续由 draw_image 的双线性变换处理。
    static aino::Image gradient;
    static Color cached_left, cached_right;
    if (gradient.width != total_px ||
        cached_left != left || cached_right != right) {
        gradient.width = total_px;
        gradient.height = 1;
        gradient.pixels.resize(size_t(total_px) * 4u);
        for (int i = 0; i < steps; ++i) {
            const int p0 = (total_px * i) / steps;
            const int p1 = (total_px * (i + 1)) / steps;
            const float u = (float(i) + 0.5f) / float(steps);
            const float ease = 0.5f - 0.5f * std::cos(u * 3.14159265f);
            const Color c = mix_color(left, right, ease);
            for (int x = p0; x < p1; ++x) {
                auto* p = gradient.pixels.data() + size_t(x) * 4u;
                p[0] = c.r;
                p[1] = c.g;
                p[2] = c.b;
                p[3] = c.a;
            }
        }
        cached_left = left;
        cached_right = right;
    }
    ui.draw_image(gradient, Rect(float(x_start) / dpi, r.y, float(total_px) / dpi, r.h));
}

// ---------------------------------------------------------------- 文本与衬线排版（严格 400/500/600）

std::string elide(aino::Ui& ui, const std::string& s, float width, float font, int weight = 400) {
    static std::unordered_map<std::string, std::string> cache;
    if (s.empty() || width <= 0.0f) return std::string();
    char keybuf[48];
    std::snprintf(keybuf, sizeof keybuf, "|%.1f|%.1f|%d", width, font, weight);
    const std::string key = s + keybuf;
    if (const auto hit = cache.find(key); hit != cache.end()) return hit->second;

    std::string out;
    if (ui.text_width(s, font, weight) <= width) {
        out = s;
    } else {
        std::vector<size_t> off{0};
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
    return cache.emplace(key, out).first->second;
}

std::string elide_serif(aino::Ui& ui, const std::string& s, float width, float font, int weight = 600) {
    if (s.empty() || width <= 0.0f) return std::string();
    if (ui.mono_width(s, font, weight) <= width) return s;
    std::vector<size_t> off{0};
    for (size_t i = 0; i < s.size();) {
        ++i;
        while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
        off.push_back(i);
    }
    const float budget = width - ui.mono_width("…", font, weight);
    size_t lo = 0, hi = off.size() - 1;
    while (lo < hi) {
        const size_t mid = (lo + hi + 1) / 2;
        if (ui.mono_width(s.substr(0, off[mid]), font, weight) <= budget) lo = mid;
        else hi = mid - 1;
    }
    return s.substr(0, off[lo]) + "…";
}

void draw_serif(aino::Ui& ui, const std::string& text, const Rect& box, const Color& c,
                float font_size, int weight = 600, bool center = false, bool shadow = false) {
    if (text.empty() || box.w <= 1.0f || c.a == 0) return;
    const std::string show = elide_serif(ui, text, box.w, font_size, weight);
    const float tw = ui.mono_width(show, font_size, weight);
    const float lh = ui.line_height(font_size);
    const float x = center ? (box.x + std::max(0.0f, (box.w - tw) * 0.5f)) : box.x;
    const float y = box.y + std::max(0.0f, (box.h - lh) * 0.5f);
    if (shadow) {
        ui.draw_mono_text(show, x, y + 2.0f, Color(0, 0, 0, uint8_t(float(c.a) * 0.55f)), font_size, weight);
    }
    ui.draw_mono_text(show, x, y, c, font_size, weight);
}

const std::vector<std::string>& wrap_lines(aino::Ui& ui, const std::string& text, float width,
                                           float font, int weight = 400) {
    static std::unordered_map<std::string, std::vector<std::string>> cache;
    char keybuf[48];
    std::snprintf(keybuf, sizeof keybuf, "|%.1f|%.1f|%d", width, font, weight);
    const std::string key = text + keybuf;
    if (const auto hit = cache.find(key); hit != cache.end()) return hit->second;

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
            if (piece == " ") continue;
        }
        line += piece;
        acc += w;
    }
    if (!line.empty()) lines.push_back(line);
    if (lines.empty()) lines.emplace_back();
    if (cache.size() > 512) cache.clear();
    return cache.emplace(key, std::move(lines)).first->second;
}

std::vector<std::string> take_lines(aino::Ui& ui, const std::vector<std::string>& lines,
                                    size_t max_lines, float width, float font, int weight = 400) {
    std::vector<std::string> out;
    if (max_lines == 0) return out;
    if (lines.size() <= max_lines) return lines;
    for (size_t i = 0; i < max_lines; ++i) out.push_back(lines[i]);
    out.back() = elide(ui, out.back() + "…", width, font, weight);
    return out;
}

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

// ---------------------------------------------------------------- 基础绘图组件（全面修复 hover 反色 + 连贯压感）

void draw_aperture_logo(aino::Ui& ui, const Rect& box, const aino::Theme& th, bool on_photo) {
    const bool dark_bg = th.is_dark() || on_photo;
    ui.fill_rect(box, dark_bg ? Color(242, 244, 247, 24) : Color(18, 20, 24, 16), 7.0f);
    ui.stroke_rect(box, dark_bg ? Color(242, 244, 247, 42) : Color(18, 20, 24, 34), 7.0f, 1.0f);
    const float r = 4.6f;
    ui.stroke_rect(Rect(box.cx() - r, box.cy() - r, r * 2.0f, r * 2.0f), c_gold(th), r, 1.9f);
}

void draw_shelf_title(aino::Ui& ui, const std::string& title, float x, float y, const aino::Theme& th,
                      float alpha = 1.0f) {
    ui.fill_rect(Rect(x, y + 4.0f, 2.5f, 14.0f), c_gold(th).scaled_alpha(alpha), 1.5f);
    ui.draw_text(title, Rect(x + 11.0f, y, 240.0f, 22.0f), th.label.scaled_alpha(alpha),
                 Style().font(16.5f).weight(500).middle());
}

void draw_poster_placeholder(aino::Ui& ui, const std::string& title, const Rect& box, float radius) {
    const auto& th = ui.theme();
    const Color top = th.is_dark() ? Color::hex(0x1E2128) : Color::hex(0xE6E8EE);
    const Color bot = th.is_dark() ? Color::hex(0x121418) : Color::hex(0xD8DCE4);
    ui.fill_rect_grad(box, top, bot, radius);
    ui.fill_rect(Rect(box.x + 12.0f, box.y + 12.0f, 16.0f, 2.0f), c_gold(th).with_alpha(180), 1.0f);
    const float pad = 10.0f;
    const auto& lines = wrap_lines(ui, title.empty() ? "聚影" : title,
                                   std::max(24.0f, box.w - pad * 2.0f), 12.5f, 500);
    const auto show = take_lines(ui, lines, 3, std::max(24.0f, box.w - pad * 2.0f), 12.5f, 500);
    const float lh = ui.line_height(12.5f) + 2.0f;
    float ty = box.y + (box.h - float(show.size()) * lh) * 0.5f;
    for (const auto& l : show) {
        ui.draw_text(l, Rect(box.x + pad, ty, box.w - pad * 2.0f, lh),
                     th.is_dark() ? Color(242, 244, 247, 175) : Color(18, 20, 24, 175),
                     Style().font(12.5f).weight(500).center().middle());
        ty += lh;
    }
}

void draw_image_box(aino::Ui& ui, App& app, const std::string& url, const std::string& fallback_title,
                    const Rect& box, float radius, bool draw_border = true, bool snap_px = true) {
    const auto& th = ui.theme();
    const float s = ui.dpi_scale();
    auto snap = [s](float x) { return std::round(x * s) / s; };
    const Rect b = snap_px ? Rect(snap(box.x), snap(box.y), snap(box.w), snap(box.h)) : box;
    const int px_w = std::max(1, int(std::lround(b.w * s)));
    const int px_h = std::max(1, int(std::lround(b.h * s)));
    auto img = app.posters.get(url, px_w, px_h);
    if (!img) draw_poster_placeholder(ui, fallback_title, b, radius);
    else ui.draw_image(*img, b);
    if (draw_border) {
        ui.stroke_rect(b, th.separator, radius, 1.0f);
    }
}

// 用固定缓存键绘制图片（共享元素飞行变形专用：避免变形过程中每帧换尺寸反复重新下载解码！）
void draw_image_cached_size(aino::Ui& ui, App& app, const std::string& url, const std::string& title,
                            const Rect& box, int cache_px_w, int cache_px_h, float radius) {
    auto img = app.posters.get(url, std::max(1, cache_px_w), std::max(1, cache_px_h));
    if (!img) draw_poster_placeholder(ui, title, box, radius);
    else ui.draw_image(*img, box);
}

bool btn_primary(aino::Ui& ui, const std::string& label, const Rect& box, SystemIcon icon,
                 uint64_t anim_id, float font = 14.0f, bool on_photo = false, float alpha = 1.0f) {
    const auto& th = ui.theme();
    const bool use_light = th.is_dark() || on_photo;
    const bool hov = ui.hovered(box);
    const bool down = hov && ui.input().down[0];
    const float t = ui.tween(anim_id, hov ? 1.0f : 0.0f, 0.16f, aino::easing::out_cubic);
    PressScope ps(ui, box, anim_id ^ 0x55ULL, down, 0.96f);

    const Color base = use_light ? Color::hex(0xF2F4F7) : Color::hex(0x121418);
    const Color hover = use_light ? Color::hex(0xFFFFFF) : Color::hex(0x282C36);
    const Color fg = use_light ? Color::hex(0x0B0C0E) : Color::hex(0xF5F6F8);
    const float r = box.h * 0.5f;
    if (t > 0.02f && alpha > 0.5f) {
        ui.drop_shadow(box, r, 10.0f * t, Color(0, 0, 0, uint8_t(70.0f * t * alpha)), 3.0f * t);
    }
    ui.fill_rect(box, mix_color(base, hover, t).scaled_alpha(alpha), r);

    const float tw = ui.text_width(label, font, 600);
    const float iw = (icon != SystemIcon::Count) ? (font + 2.0f) : 0.0f;
    const float gap = (icon != SystemIcon::Count) ? 7.0f : 0.0f;
    float cx = box.cx() - (iw + gap + tw) * 0.5f;
    if (icon != SystemIcon::Count) {
        ui.system_icon(icon, Rect(cx, box.cy() - iw * 0.5f, iw, iw), fg.scaled_alpha(alpha));
        cx += iw + gap;
    }
    ui.draw_text(label, Rect(cx, box.y, tw + 2.0f, box.h), fg.scaled_alpha(alpha),
                 Style().font(font).weight(600).middle());
    return tap(ui, box);
}

bool btn_glass(aino::Ui& ui, const std::string& label, const Rect& box, SystemIcon icon,
               uint64_t anim_id, float font = 14.0f, bool on_photo = false, float alpha = 1.0f) {
    const auto& th = ui.theme();
    const bool dark_surface = th.is_dark() || on_photo;
    const bool hov = ui.hovered(box);
    const bool down = hov && ui.input().down[0];
    const float t = ui.tween(anim_id, hov ? 1.0f : 0.0f, 0.16f, aino::easing::out_cubic);
    PressScope ps(ui, box, anim_id ^ 0x55ULL, down, 0.96f);

    const Color base = dark_surface ? Color(242, 244, 247, 26) : Color(18, 20, 24, 16);
    const Color hover = dark_surface ? Color(242, 244, 247, 46) : Color(18, 20, 24, 30);
    const Color border = dark_surface ? Color(242, 244, 247, uint8_t(36 + 26 * t))
                                      : Color(18, 20, 24, uint8_t(26 + 22 * t));
    const Color fg = dark_surface ? Color::hex(0xF2F4F7) : Color::hex(0x121418);
    const float r = box.h * 0.5f;
    if (on_photo && alpha > 0.6f) ui.backdrop_blur(box, r, 10.0f);
    ui.fill_rect(box, mix_color(base, hover, t).scaled_alpha(alpha), r);
    ui.stroke_rect(box, border.scaled_alpha(alpha), r, 1.0f);

    const float tw = ui.text_width(label, font, 500);
    const float iw = (icon != SystemIcon::Count) ? (font + 1.0f) : 0.0f;
    const float gap = (icon != SystemIcon::Count) ? 6.0f : 0.0f;
    float cx = box.cx() - (iw + gap + tw) * 0.5f;
    if (icon != SystemIcon::Count) {
        ui.system_icon(icon, Rect(cx, box.cy() - iw * 0.5f, iw, iw), fg.scaled_alpha(alpha));
        cx += iw + gap;
    }
    ui.draw_text(label, Rect(cx, box.y, tw + 2.0f, box.h), fg.scaled_alpha(alpha),
                 Style().font(font).weight(500).middle());
    return tap(ui, box);
}

// ---------------------------------------------------------------- 海报网格与卡片（抬升 + 金边 + 回弹播放球 + 按压感）

struct Grid {
    int cols = 7;
    float cw = 160.0f;
    float ph = 240.0f;
    float ch = 286.0f;
    float gap = 15.0f;
};

Grid grid_for(float width, bool narrow) {
    Grid g;
    if (narrow) {
        g.cols = width >= 540.0f ? 4 : 3;
        g.gap = 12.0f;
    } else {
        if (width >= 1120.0f) g.cols = 7;
        else if (width >= 940.0f) g.cols = 6;
        else if (width >= 760.0f) g.cols = 5;
        else g.cols = 4;
        g.gap = 15.0f;
    }
    g.cw = std::floor((width - g.gap * float(g.cols - 1)) / float(g.cols));
    g.ph = std::floor(g.cw * 1.5f);
    g.ch = g.ph + 46.0f;
    return g;
}

// 返回 0=无, 1=点击进详情, 2=点击快捷播放球；out_poster 返回屏幕坐标供「一镜到底」飞行变形
int draw_poster_card(aino::Ui& ui, App& app, const Vod& v, const Rect& cell, const Grid& g,
                     uint64_t anim_seed, Rect* out_poster = nullptr) {
    const auto& th = ui.theme();
    const Rect p_base(cell.x, cell.y, g.cw, g.ph);
    const bool hov = ui.hovered(cell);
    const bool down = hov && ui.input().down[0];
    const float ht = ui.tween(anim_seed, hov ? 1.0f : 0.0f, 0.24f, aino::easing::out_quint);
    const float lift = -5.0f * ht;
    const Rect p(p_base.x, p_base.y + lift, p_base.w, p_base.h);
    if (out_poster) *out_poster = p;

    {
        PressScope ps(ui, p, anim_seed ^ 0x77ULL, down, 0.975f);

        if (ht > 0.015f) {
            ui.drop_shadow(p, kCardRadius, 18.0f * ht,
                           Color(0, 0, 0, uint8_t((th.is_dark() ? 155.0f : 56.0f) * ht)), 6.0f * ht);
        }

        draw_image_box(ui, app, v.pic, v.name, p, kCardRadius, false);

        // 底部暗角托起评分 / 播放球
        ui.fill_rect_grad(Rect(p.x, p.bottom() - p.h * 0.42f, p.w, p.h * 0.42f),
                          Color(11, 12, 14, 0), Color(11, 12, 14, 214), kCardRadius);

        // 悬停时边框淡入放映金细光
        const Color border = mix_color(th.separator, c_gold(th).with_alpha(132), ht);
        ui.stroke_rect(p, border, kCardRadius, 1.0f + 0.3f * ht);

        // 右下角放映金评分（悬停时平滑下滑退位）
        if (v.score > 0.05 && ht < 0.94f) {
            char sbuf[16];
            std::snprintf(sbuf, sizeof sbuf, "%.1f", v.score);
            const uint8_t a = uint8_t(255.0f * clamp01(1.0f - ht * 1.15f));
            ui.draw_text(sbuf, Rect(p.right() - 42.0f, p.bottom() - 25.0f + 5.0f * ht, 34.0f, 18.0f),
                         c_gold(th).with_alpha(a), Style().font(12.5f).weight(600).right().middle());
        }

        // 悬停弹跳浮出雪花白快捷播放球（带轻微 out_back 弹性缩放）
        const float orb_t = ui.tween(anim_seed ^ 0x99ULL, hov ? 1.0f : 0.0f, 0.28f, aino::easing::out_back);
        Rect orb(p.right() - 40.0f, p.bottom() - 40.0f, 32.0f, 32.0f);
        if (orb_t > 0.04f) {
            const float sc = 0.65f + 0.35f * orb_t;
            const float dy = (1.0f - clamp01(orb_t)) * 7.0f;
            orb.y += dy;
            const uint8_t a = uint8_t(255.0f * clamp01(ht * 1.2f));
            ui.fill_circle(orb.cx(), orb.cy(), 16.0f * sc, Color::hex(0xF2F4F7).with_alpha(a));
            const float isz = 12.0f * sc;
            ui.system_icon(SystemIcon::Play, Rect(orb.cx() - isz * 0.45f, orb.cy() - isz * 0.5f, isz, isz),
                           Color::hex(0x0B0C0E).with_alpha(a));
        }
    }

    // 片名（Medium 500，悬停时轻微提亮）+ 副标题（Regular 400）
    ui.draw_text(elide(ui, v.name, g.cw, 13.5f, 500),
                 Rect(cell.x, p_base.bottom() + 8.0f, g.cw, 18.0f),
                 mix_color(th.label, th.is_dark() ? Color::white() : Color::hex(0x000000), ht * 0.5f),
                 Style().font(13.5f).weight(500).middle());
    const std::string sub = !v.type_name.empty() ? v.type_name
                            : (!v.year.empty() ? v.year : v.remarks);
    if (!sub.empty()) {
        ui.draw_text(elide(ui, sub, g.cw, 11.5f, 400),
                     Rect(cell.x, p_base.bottom() + 27.0f, g.cw, 15.0f),
                     th.label3, Style().font(11.5f).weight(400).middle());
    }

    const Rect orb_hit(p.right() - 42.0f, p.bottom() - 42.0f, 36.0f, 36.0f);
    if (ht > 0.45f && tap(ui, orb_hit)) return 2;
    if (tap(ui, cell, ht > 0.45f ? &orb_hit : nullptr)) return 1;
    return 0;
}

void draw_skeleton_grid(aino::Ui& ui, const Rect& area, const Grid& g, int count) {
    const auto& th = ui.theme();
    const float pulse = 0.5f + 0.5f * std::sin(ui.time() * 2.8f);
    const Color sk = th.is_dark()
                         ? Color(242, 244, 247, uint8_t(12.0f + 10.0f * pulse))
                         : Color(18, 20, 24, uint8_t(12.0f + 10.0f * pulse));
    for (int i = 0; i < count; ++i) {
        const int r = i / g.cols, c = i % g.cols;
        const float x = area.x + float(c) * (g.cw + g.gap);
        const float y = area.y + float(r) * (g.ch + g.gap);
        ui.fill_rect(Rect(x, y, g.cw, g.ph), sk, kCardRadius);
        ui.fill_rect(Rect(x, y + g.ph + 10.0f, g.cw * 0.72f, 12.0f), sk, 4.0f);
        ui.fill_rect(Rect(x, y + g.ph + 27.0f, g.cw * 0.46f, 10.0f), sk, 4.0f);
    }
    ui.request_animation_frame();
}

// ---------------------------------------------------------------- 无边框顶栏（已彻底修复 hover 反色 + 滑动液态胶囊导航）

void draw_shelf_empty(aino::Ui& ui, App& app, int shelf, const Rect& area, const Grid& grid, int count) {
    if (app.shelf_busy[shelf]) {
        draw_skeleton_grid(ui, area, grid, count);
        return;
    }
    const std::string note = app.shelf_note[shelf].empty() ? "暂时没有影片" : app.shelf_note[shelf];
    ui.draw_text(elide(ui, note, std::max(1.0f, area.w - 88.0f), 12.5f, 400),
                 Rect(area.x, area.y + 20.0f, std::max(1.0f, area.w - 88.0f), 28.0f),
                 ui.theme().label3, Style().font(12.5f).weight(400).middle());
    if (btn_primary(ui, "重试", Rect(area.right() - 76.0f, area.y + 20.0f, 76.0f, 30.0f),
                    SystemIcon::Count, fnv64("shelf.retry." + std::to_string(shelf)), 12.5f)) {
        app.load_shelf(shelf, true);
        ui.request_animation_frame();
    }
}

void draw_top_bar(aino::Ui& ui, App& app, const Rect& bar, UiState& st) {
    const auto& th = ui.theme();
    const bool over_hero = (app.page == Page::Home && app.channel == 0) || app.page == Page::Detail;
    const float solid_target = over_hero ? clamp01(st.last_offset / 90.0f) : 1.0f;
    const float solid_t = ui.tween(fnv64("topbar.solid"), solid_target, 0.24f, aino::easing::out_cubic);
    const bool on_photo = over_hero && solid_t < 0.52f;

    if (solid_t > 0.02f) {
        ui.backdrop_blur(bar, 0.0f, 16.0f * solid_t);
        const Color bg = th.is_dark()
                             ? Color(14, 16, 20, uint8_t(208.0f * solid_t))
                             : Color(245, 246, 248, uint8_t(226.0f * solid_t));
        ui.fill_rect(bar, bg, 0.0f);
        ui.draw_line(bar.x, bar.bottom() - 0.5f, bar.right(), bar.bottom() - 0.5f,
                     th.separator.scaled_alpha(solid_t), 1.0f);
    } else if (over_hero) {
        ui.fill_rect_grad(bar, Color(11, 12, 14, 138), Color(11, 12, 14, 0), 0.0f);
    }

    std::vector<DragExcludeRect> excludes;
    auto reg_exclude = [&](const Rect& r) {
        excludes.push_back(DragExcludeRect{r.x, r.y, r.w, r.h});
    };

    // 统一的微弱悬浮底色（绝不再用 with_alpha(255) 爆成实心白圈！）
    auto hover_halo = [&](float t) -> Color {
        if (th.is_dark() || on_photo) return Color(242, 244, 247, uint8_t(36.0f * t));
        return Color(18, 20, 24, uint8_t(26.0f * t));
    };

    // ---- 左侧：聚影光圈品牌 / 返回钮 ----
    const bool show_back = (app.page != Page::Home);
    if (show_back) {
        const Rect bk(bar.x + 28.0f, bar.cy() - 17.0f, 34.0f, 34.0f);
        reg_exclude(bk);
        const bool hov = ui.hovered(bk);
        const bool down = hov && ui.input().down[0];
        const float ht = ui.tween(fnv64("top.back"), hov ? 1.0f : 0.0f, 0.16f);
        PressScope ps(ui, bk, fnv64("top.back.p"), down, 0.90f);

        const Color bg = on_photo ? Color(242, 244, 247, uint8_t(20.0f + 22.0f * ht))
                                  : mix_color(th.fill, th.fill_hover, ht);
        ui.fill_circle(bk.cx(), bk.cy(), 17.0f, bg);
        ui.stroke_rect(bk, on_photo ? Color(242, 244, 247, 32) : th.separator, 17.0f, 1.0f);
        ui.system_icon(SystemIcon::Prev, Rect(bk.cx() - 7.5f, bk.cy() - 7.5f, 15.0f, 15.0f),
                       on_photo ? Color::hex(0xF2F4F7) : th.label);
        if (tap(ui, bk)) {
            if (app.page == Page::Detail) start_reverse_morph(st, app, ui.time());
            app.back();
            ui.request_animation_frame();
        }
    } else {
        const Rect brand(bar.x + 34.0f, bar.cy() - 15.0f, 92.0f, 30.0f);
        reg_exclude(brand);
        const bool hov = ui.hovered(brand);
        PressScope ps(ui, brand, fnv64("top.brand.p"), hov && ui.input().down[0], 0.95f);
        draw_aperture_logo(ui, Rect(brand.x, brand.cy() - 13.0f, 26.0f, 26.0f), th, on_photo);
        const Color brand_c = on_photo ? Color::hex(0xF2F4F7) : th.label;
        draw_serif(ui, "聚影", Rect(brand.x + 35.0f, brand.y, 56.0f, brand.h), brand_c, 16.5f, 600);
        if (tap(ui, brand)) {
            app.channel = 0;
            st.reset_scroll = true;
            ui.request_animation_frame();
        }
    }

    // ---- 居中：悬浮磨砂胶囊导航（共享滑动指示胶囊 + 滑动放映金光条）----
    static const char* kChNames[6] = {"首页", "剧集", "电影", "动漫", "综艺", "纪录片"};
    float dock_w = 6.0f;
    float btn_ws[6] = {};
    for (int i = 0; i < 6; ++i) {
        btn_ws[i] = std::max(54.0f, ui.text_width(kChNames[i], 13.5f, 500) + 28.0f);
        dock_w += btn_ws[i] + 2.0f;
    }
    dock_w += 4.0f;
    const Rect dock(std::round(bar.cx() - dock_w * 0.5f), bar.cy() - 19.0f, dock_w, 38.0f);
    reg_exclude(dock);

    const bool dark_dock = th.is_dark() || on_photo;
    ui.backdrop_blur(dock, 19.0f, 16.0f);
    ui.fill_rect(dock, dark_dock ? Color(18, 20, 26, 168) : Color(255, 255, 255, 214), 19.0f);
    ui.stroke_rect(dock, dark_dock ? Color(242, 244, 247, 28) : Color(18, 20, 24, 26), 19.0f, 1.0f);

    Rect nav_rects[6];
    float bx = dock.x + 4.0f;
    for (int i = 0; i < 6; ++i) {
        nav_rects[i] = Rect(bx, dock.y + 4.0f, btn_ws[i], 30.0f);
        bx += btn_ws[i] + 2.0f;
    }

    // 单一滑动指示器（仅在 Home 频道下显现并平滑滑动）
    const float nav_vis = ui.tween(fnv64("nav.ind.vis"), (app.page == Page::Home) ? 1.0f : 0.0f,
                                   0.22f, aino::easing::out_cubic);
    const int active_ch = std::max(0, std::min(5, app.channel));
    if (nav_vis > 0.02f) {
        const Color pill_c = dark_dock ? Color(242, 244, 247, uint8_t(36.0f * nav_vis))
                                       : Color(18, 20, 24, uint8_t(24.0f * nav_vis));
        const Rect slid = draw_sliding_pill(ui, fnv64("nav.slider"), nav_rects[active_ch], pill_c, 15.0f);
        // 同步滑移的 16px 放映金光条
        const float lw = 16.0f * nav_vis;
        ui.fill_rect(Rect(slid.cx() - lw * 0.5f, slid.bottom() - 2.5f, lw, 2.0f),
                     c_gold(th).with_alpha(uint8_t(235.0f * nav_vis)), 1.0f);
    }

    for (int i = 0; i < 6; ++i) {
        const Rect& r = nav_rects[i];
        const bool active = (app.page == Page::Home && app.channel == i);
        const bool hov = ui.hovered(r);
        const float ht = ui.tween(fnv64("nav.hov." + std::to_string(i)), hov ? 1.0f : 0.0f, 0.16f);
        if (!active && ht > 0.02f) {
            ui.fill_rect(r, dark_dock ? Color(242, 244, 247, uint8_t(18.0f * ht))
                                      : Color(18, 20, 24, uint8_t(12.0f * ht)), 15.0f);
        }
        const Color base_fg = dark_dock ? Color(242, 244, 247, 172) : Color(18, 20, 24, 160);
        const Color hi_fg = dark_dock ? Color::hex(0xF2F4F7) : Color::hex(0x121418);
        ui.draw_text(kChNames[i], r, mix_color(base_fg, hi_fg, active ? 1.0f : ht * 0.85f),
                     Style().font(13.5f).weight(500).center().middle());
        if (tap(ui, r)) {
            if (app.page != Page::Home) {
                if (app.page == Page::Detail) start_reverse_morph(st, app, ui.time());
                app.go(Page::Home);
            }
            if (app.channel == i) st.reset_scroll = true;
            else st.page_dir = (i > app.channel) ? 1 : -1;
            app.channel = i;
            if (i == 3) app.load_anime_calendar(false);
            ui.request_animation_frame();
        }
    }

    // ---- 右侧：搜索胶囊 + 收藏 + 设置 + Win32 无边框窗口控制（— □ ×）----
    const bool frameless = window_is_frameless();
    float rx = bar.right() - 12.0f;
    const Color icon_base = on_photo ? Color(242, 244, 247, 198) : th.label2;
    const Color icon_hi = on_photo ? Color::hex(0xFFFFFF) : th.label;

    if (frameless) {
        // 关闭 ×
        const Rect b_close(rx - 36.0f, bar.cy() - 15.0f, 36.0f, 30.0f);
        reg_exclude(b_close);
        const bool hc = ui.hovered(b_close);
        const float tc = ui.tween(fnv64("win.close"), hc ? 1.0f : 0.0f, 0.14f);
        {
            PressScope ps(ui, b_close, fnv64("win.close.p"), hc && ui.input().down[0], 0.90f);
            if (tc > 0.02f) ui.fill_rect(b_close, c_close_hover().with_alpha(uint8_t(238.0f * tc)), 6.0f);
            const Color xc = mix_color(icon_base, Color::white(), tc);
            ui.draw_line(b_close.cx() - 4.5f, b_close.cy() - 4.5f, b_close.cx() + 4.5f, b_close.cy() + 4.5f, xc, 1.3f);
            ui.draw_line(b_close.cx() + 4.5f, b_close.cy() - 4.5f, b_close.cx() - 4.5f, b_close.cy() + 4.5f, xc, 1.3f);
        }
        if (tap(ui, b_close)) window_close_native();
        rx -= 38.0f;

        // 最大化 / 还原 □（修复反色：使用轻柔半透明 halo）
        const Rect b_max(rx - 36.0f, bar.cy() - 15.0f, 36.0f, 30.0f);
        reg_exclude(b_max);
        const bool hm = ui.hovered(b_max);
        const float tm = ui.tween(fnv64("win.max"), hm ? 1.0f : 0.0f, 0.14f);
        {
            PressScope ps(ui, b_max, fnv64("win.max.p"), hm && ui.input().down[0], 0.90f);
            if (tm > 0.02f) ui.fill_rect(b_max, hover_halo(tm), 6.0f);
            const Color mc = mix_color(icon_base, icon_hi, tm);
            if (window_is_maximized()) {
                ui.stroke_rect(Rect(b_max.cx() - 3.0f, b_max.cy() - 5.0f, 8.0f, 8.0f), mc, 1.0f, 1.2f);
                ui.fill_rect(Rect(b_max.cx() - 5.0f, b_max.cy() - 3.0f, 8.0f, 8.0f),
                             solid_t > 0.5f ? th.window_bg : Color(14, 16, 20, 200), 1.0f);
                ui.stroke_rect(Rect(b_max.cx() - 5.0f, b_max.cy() - 3.0f, 8.0f, 8.0f), mc, 1.0f, 1.2f);
            } else {
                ui.stroke_rect(Rect(b_max.cx() - 4.5f, b_max.cy() - 4.5f, 9.0f, 9.0f), mc, 1.5f, 1.25f);
            }
        }
        if (tap(ui, b_max)) window_toggle_maximize();
        rx -= 38.0f;

        // 最小化 —（修复反色：使用轻柔半透明 halo）
        const Rect b_min(rx - 36.0f, bar.cy() - 15.0f, 36.0f, 30.0f);
        reg_exclude(b_min);
        const bool hn = ui.hovered(b_min);
        const float tn = ui.tween(fnv64("win.min"), hn ? 1.0f : 0.0f, 0.14f);
        {
            PressScope ps(ui, b_min, fnv64("win.min.p"), hn && ui.input().down[0], 0.90f);
            if (tn > 0.02f) ui.fill_rect(b_min, hover_halo(tn), 6.0f);
            const Color nc = mix_color(icon_base, icon_hi, tn);
            ui.draw_line(b_min.cx() - 5.0f, b_min.cy(), b_min.cx() + 5.0f, b_min.cy(), nc, 1.3f);
        }
        if (tap(ui, b_min)) window_minimize();
        rx -= 46.0f;
    } else {
        rx -= 16.0f;
    }

    // 设置图标（彻底修复 hover 实心白圆反色 bug！）
    const Rect b_set(rx - 34.0f, bar.cy() - 17.0f, 34.0f, 34.0f);
    reg_exclude(b_set);
    const bool set_act = (app.page == Page::Settings);
    const bool hs = ui.hovered(b_set);
    const float ts = ui.tween(fnv64("top.set.h"), hs ? 1.0f : 0.0f, 0.16f);
    const float as = ui.tween(fnv64("top.set.a"), set_act ? 1.0f : 0.0f, 0.20f);
    {
        PressScope ps(ui, b_set, fnv64("top.set.p"), hs && ui.input().down[0], 0.90f);
        if (as > 0.02f) ui.fill_circle(b_set.cx(), b_set.cy(), 17.0f, c_gold(th).with_alpha(uint8_t(36.0f * as)));
        if (ts > 0.02f) ui.fill_circle(b_set.cx(), b_set.cy(), 17.0f, hover_halo(ts));
        const Color sc = mix_color(mix_color(icon_base, icon_hi, ts), c_gold(th), as);
        ui.system_icon(SystemIcon::Settings, Rect(b_set.cx() - 8.0f, b_set.cy() - 8.0f, 16.0f, 16.0f), sc);
    }
    if (tap(ui, b_set)) {
        if (app.page == Page::Detail) start_reverse_morph(st, app, ui.time());
        app.go(Page::Settings);
        ui.request_animation_frame();
    }
    rx -= 40.0f;

    // 我的（收藏 / 历史）图标（彻底修复截图中实心白圆覆盖星标的反色 bug！）
    const Rect b_lib(rx - 34.0f, bar.cy() - 17.0f, 34.0f, 34.0f);
    reg_exclude(b_lib);
    const bool lib_act = (app.page == Page::Library);
    const bool hl = ui.hovered(b_lib);
    const float tl = ui.tween(fnv64("top.lib.h"), hl ? 1.0f : 0.0f, 0.16f);
    const float al = ui.tween(fnv64("top.lib.a"), lib_act ? 1.0f : 0.0f, 0.20f);
    {
        PressScope ps(ui, b_lib, fnv64("top.lib.p"), hl && ui.input().down[0], 0.90f);
        if (al > 0.02f) ui.fill_circle(b_lib.cx(), b_lib.cy(), 17.0f, c_gold(th).with_alpha(uint8_t(36.0f * al)));
        if (tl > 0.02f) ui.fill_circle(b_lib.cx(), b_lib.cy(), 17.0f, hover_halo(tl));
        const Color lc = mix_color(mix_color(icon_base, icon_hi, tl), c_gold(th), al);
        ui.system_icon(SystemIcon::Star, Rect(b_lib.cx() - 8.0f, b_lib.cy() - 8.0f, 16.0f, 16.0f), lc);
    }
    if (tap(ui, b_lib)) {
        if (app.page == Page::Detail) start_reverse_morph(st, app, ui.time());
        app.go(Page::Library);
        ui.request_animation_frame();
    }
    rx -= 44.0f;

    // 搜索胶囊：平滑宽度展开/收起（172px ↔ 236px）+ 边框金光渐变
    const float space_for_search = rx - dock.right() - 16.0f;
    if (space_for_search >= 148.0f) {
        const float target_sw = std::min(app.page == Page::Search ? 236.0f : 172.0f, space_for_search);
        const float sw = ui.tween(fnv64("top.search.w"), target_sw, 0.28f, aino::easing::out_quint);
        const Rect sbox(rx - sw, bar.cy() - 17.0f, sw, 34.0f);
        reg_exclude(sbox);
        if (app.page == Page::Search) {
            ui.fill_rect(sbox, dark_dock ? Color(20, 22, 28, 205) : Color::white(), 17.0f);
            ui.stroke_rect(sbox, c_gold(th).with_alpha(135), 17.0f, 1.0f);
            ui.system_icon(SystemIcon::Search, Rect(sbox.x + 11.0f, sbox.cy() - 6.5f, 13.0f, 13.0f), c_gold(th));
            const Rect inp(sbox.x + 28.0f, sbox.y + 3.0f, sbox.w - 54.0f, sbox.h - 6.0f);
            Style ist = Style().font(12.5f).background(Color(0, 0, 0, 0)).hint("搜索片名");
            ist.border_color = Color(0, 0, 0, 0);
            ist.border_width = 0.0f;
            if (ui.input(&app.keyword, inp, ist)) {
                st.search_due = ui.time() + 0.35f;
                ui.request_animation_frame();
            }
            if (!app.keyword.empty()) {
                const Rect clr(sbox.right() - 26.0f, sbox.cy() - 10.0f, 20.0f, 20.0f);
                const float hc = ui.tween(fnv64("top.search.clr"), ui.hovered(clr) ? 1.0f : 0.0f, 0.14f);
                if (hc > 0.02f) ui.fill_circle(clr.cx(), clr.cy(), 10.0f, hover_halo(hc));
                ui.system_icon(SystemIcon::Close, Rect(clr.cx() - 5.5f, clr.cy() - 5.5f, 11.0f, 11.0f),
                               mix_color(th.label3, th.label, hc));
                if (tap(ui, clr)) {
                    app.keyword.clear();
                    app.results.clear();
                    st.search_due = -1.0f;
                    ui.request_animation_frame();
                }
            }
        } else {
            const bool hq = ui.hovered(sbox);
            const float tq = ui.tween(fnv64("top.search.h"), hq ? 1.0f : 0.0f, 0.16f);
            PressScope ps(ui, sbox, fnv64("top.search.p"), hq && ui.input().down[0], 0.97f);
            ui.backdrop_blur(sbox, 17.0f, 12.0f);
            ui.fill_rect(sbox, dark_dock ? Color(20, 22, 28, uint8_t(152 + 38 * tq))
                                         : Color(255, 255, 255, uint8_t(196 + 40 * tq)), 17.0f);
            ui.stroke_rect(sbox, dark_dock ? Color(242, 244, 247, uint8_t(26 + 34 * tq))
                                           : Color(18, 20, 24, uint8_t(24 + 28 * tq)), 17.0f, 1.0f);
            const Color sc_c = dark_dock ? Color(242, 244, 247, uint8_t(140 + 60 * tq))
                                         : mix_color(th.label3, th.label2, tq);
            ui.system_icon(SystemIcon::Search, Rect(sbox.x + 12.0f, sbox.cy() - 6.5f, 13.0f, 13.0f), sc_c);
            ui.draw_text("搜索片名", Rect(sbox.x + 30.0f, sbox.y, sbox.w - 38.0f, sbox.h), sc_c,
                         Style().font(12.5f).weight(400).middle());
            if (tap(ui, sbox)) {
                if (app.page == Page::Detail) start_reverse_morph(st, app, ui.time());
                app.go(Page::Search);
                ui.request_animation_frame();
            }
        }
    } else {
        const Rect b_s(rx - 34.0f, bar.cy() - 17.0f, 34.0f, 34.0f);
        reg_exclude(b_s);
        const float ts_i = ui.tween(fnv64("top.si"), ui.hovered(b_s) ? 1.0f : 0.0f, 0.14f);
        if (ts_i > 0.02f) ui.fill_circle(b_s.cx(), b_s.cy(), 17.0f, hover_halo(ts_i));
        ui.system_icon(SystemIcon::Search, Rect(b_s.cx() - 8.0f, b_s.cy() - 8.0f, 16.0f, 16.0f),
                       mix_color(icon_base, icon_hi, ts_i));
        if (tap(ui, b_s)) {
            app.go(Page::Search);
            ui.request_animation_frame();
        }
    }

    if (frameless) {
        window_set_drag_region(bar.h, ui.dpi_scale(), excludes);
    }
}

// ---------------------------------------------------------------- 首页巨幕（滚动视差 + 切帧推镜 + 阶梯文字浮现）

std::string reel_tag_for(const Vod& v) {
    std::string kind = "DRAMA";
    if (v.remarks.find("电影") != std::string::npos) kind = "FILM";
    else if (v.remarks.find("动漫") != std::string::npos || v.remarks.find("番") != std::string::npos) kind = "ANIME";
    else if (v.remarks.find("综艺") != std::string::npos) kind = "VARIETY";
    else if (v.remarks.find("纪录") != std::string::npos) kind = "DOC";
    if (!v.year.empty()) return kind + " · " + v.year;
    return kind;
}

void draw_home_hero(aino::Ui& ui, App& app, const Rect& hero, float scroll_y, bool narrow, UiState& st) {
    const auto& th = ui.theme();
    const Color bg_edge = th.window_bg;

    if (app.hero_slides.empty()) {
        ui.fill_rect_grad(hero, c_raised(th), bg_edge, 0.0f);
        return;
    }
    const int n = int(app.hero_slides.size());
    if (st.hero_idx < 0 || st.hero_idx >= n) st.hero_idx = 0;

    if (st.hero_auto_t <= 0.0f) st.hero_auto_t = ui.time();
    if (!ui.hovered(hero) && n > 1 && ui.time() - st.hero_auto_t >= 9.0f) {
        st.prev_hero_idx = st.hero_idx;
        st.hero_idx = (st.hero_idx + 1) % n;
        st.hero_switch_t = ui.time();
        st.hero_auto_t = ui.time();
        ui.request_animation_frame();
    }

    if (hero.bottom() <= 0.0f || hero.y >= ui.height()) return;
    if (n > 1) ui.request_frame_in(1.0f / 60.0f);

    const Vod& hv = app.hero_slides[size_t(st.hero_idx)];
    const std::string& hero_url = !hv.backdrop.empty() ? hv.backdrop : hv.pic;

    // 切帧镜头推进与柔和过渡（0.46s out_quint）
    const float sw_dt = ui.time() - st.hero_switch_t;
    const bool sw_anim = (sw_dt >= 0.0f && sw_dt < 0.46f);
    const float sw_k = sw_anim ? aino::easing::out_quint(sw_dt / 0.46f) : 1.0f;
    if (sw_anim) ui.request_animation_frame();

    // 滚动视差（背景以 0.42x 速率随滚轮缓动，营造院线景深）
    const float parallax_y = std::max(0.0f, scroll_y) * 0.42f;
    const float scroll_fade = 1.0f - clamp01(scroll_y / 290.0f);

    const float s = ui.dpi_scale();
    const int px_w = std::max(1, int(std::lround(hero.w * s)));
    const int px_h = std::max(1, int(std::lround(hero.h * s)));

    ui.push_clip(hero);
    {
        bool pushed_cam = false;
        if (sw_anim || parallax_y > 0.5f) {
            Transform cam;
            cam.scale = 1.0f + (1.0f - sw_k) * 0.045f;
            cam.translate = Vec2(0.0f, parallax_y);
            cam.origin = Vec2(hero.cx(), hero.cy());
            ui.push_transform(cam);
            pushed_cam = true;
        }
        auto img = app.posters.get(hero_url, px_w, px_h);
        if (img) {
            ui.draw_image(*img, hero);
        } else if (!hv.pic.empty() && hero_url != hv.pic) {
            auto fb = app.posters.get(hv.pic, px_w, px_h);
            if (fb) ui.draw_image(*fb, hero);
            else ui.fill_rect_grad(hero, Color::hex(0x181B22), bg_edge, 0.0f);
        } else {
            ui.fill_rect_grad(hero, Color::hex(0x181B22), bg_edge, 0.0f);
        }
        if (pushed_cam) ui.pop_transform();
    }
    ui.pop_clip();

    // 柔和切帧暗幕溶解
    if (sw_anim) {
        const float veil = 1.0f - sw_k;
        ui.fill_rect(hero, bg_edge.with_alpha(uint8_t(175.0f * veil)), 0.0f);
    }

    // 放映室平滑无接缝三向电影暗角
    ui.fill_rect_grad(Rect(hero.x, hero.y, hero.w, hero.h * 0.28f),
                      Color(11, 12, 14, 140), Color(11, 12, 14, 0), 0.0f);
    fill_rect_hgrad(ui, Rect(hero.x, hero.y, hero.w * 0.64f, hero.h),
                    Color(bg_edge.r, bg_edge.g, bg_edge.b, th.is_dark() ? 228 : 210),
                    Color(bg_edge.r, bg_edge.g, bg_edge.b, 0));
    ui.fill_rect_grad(Rect(hero.x, hero.y + hero.h * 0.34f, hero.w, hero.h * 0.66f),
                      Color(bg_edge.r, bg_edge.g, bg_edge.b, 0),
                      Color(bg_edge.r, bg_edge.g, bg_edge.b, 255), 0.0f);

    const float pad_x = narrow ? 18.0f : 36.0f;
    const float copy_w = std::min(narrow ? (hero.w - 36.0f) : 520.0f, hero.w - pad_x * 2.0f);
    const float base_y = hero.bottom() - (narrow ? 162.0f : 226.0f) - std::max(0.0f, scroll_y) * 0.14f;

    const bool dark = th.is_dark();
    const Color hero_fg = dark ? Color::hex(0xF2F4F7) : Color::hex(0x121418);
    const Color hero_fg2 = dark ? Color(242, 244, 247, 196) : Color(18, 20, 24, 190);

    // 阶梯文字编排（切帧时逐行柔和上浮）
    const float t_tag = sw_anim ? stagger_progress(sw_dt, 0.00f, 0.28f) : 1.0f;
    const float t_tit = sw_anim ? stagger_progress(sw_dt, 0.05f, 0.34f) : 1.0f;
    const float t_met = sw_anim ? stagger_progress(sw_dt, 0.10f, 0.34f) : 1.0f;
    const float t_act = sw_anim ? stagger_progress(sw_dt, 0.14f, 0.32f) : 1.0f;

    // 1) 金色短线 + 胶片品类年标
    const float tag_a = t_tag * scroll_fade;
    const float tag_dy = (1.0f - t_tag) * 10.0f;
    ui.fill_rect(Rect(hero.x + pad_x, base_y + 7.0f + tag_dy, 18.0f * t_tag, 1.5f),
                 c_gold(th).scaled_alpha(tag_a), 1.0f);
    ui.draw_text(reel_tag_for(hv), Rect(hero.x + pad_x + 26.0f, base_y + tag_dy, 220.0f, 16.0f),
                 c_gold(th).scaled_alpha(tag_a), Style().font(11.0f).weight(500).middle());

    // 2) 衬线大片名
    const float title_fs = narrow ? 30.0f : 46.0f;
    const float tit_dy = (1.0f - t_tit) * 14.0f;
    draw_serif(ui, hv.name, Rect(hero.x + pad_x, base_y + 20.0f + tit_dy, copy_w, title_fs + 12.0f),
               hero_fg.scaled_alpha(t_tit * scroll_fade), title_fs, 600, false, dark);

    // 3) 单行克制元数据
    float mx = hero.x + pad_x;
    const float my = base_y + (narrow ? 66.0f : 82.0f) + (1.0f - t_met) * 12.0f;
    const float met_a = t_met * scroll_fade;
    if (hv.score > 0.05) {
        char sbuf[16];
        std::snprintf(sbuf, sizeof sbuf, "%.1f", hv.score);
        const float sw = ui.text_width(sbuf, 13.5f, 600);
        ui.draw_text(sbuf, Rect(mx, my, sw + 4.0f, 20.0f), c_gold(th).scaled_alpha(met_a),
                     Style().font(13.5f).weight(600).middle());
        mx += sw + 10.0f;
        if (!hv.type_name.empty()) {
            ui.draw_text("·", Rect(mx - 4.0f, my, 10.0f, 20.0f), hero_fg2.with_alpha(uint8_t(110.0f * met_a)),
                         Style().font(13.5f).weight(400).middle());
            mx += 10.0f;
        }
    }
    if (!hv.type_name.empty()) {
        ui.draw_text(elide(ui, hv.type_name, copy_w - (mx - hero.x - pad_x), 13.5f, 400),
                     Rect(mx, my, copy_w - (mx - hero.x - pad_x), 20.0f),
                     hero_fg2.scaled_alpha(met_a), Style().font(13.5f).weight(400).middle());
    }

    // 4) 播放 + 详情双胶囊（点击也带共享元素一镜到底）
    const float ay = base_y + (narrow ? 98.0f : 114.0f) + (1.0f - t_act) * 10.0f;
    const float act_a = t_act * scroll_fade;
    const Rect morph_seed(hero.x + pad_x, base_y + 16.0f, 160.0f, 240.0f);
    if (btn_primary(ui, "播放", Rect(hero.x + pad_x, ay, 102.0f, 40.0f),
                    SystemIcon::Play, fnv64("hero.play"), 14.0f, dark, act_a)) {
        start_morph(st, morph_seed, hv.pic, hv.name, ui.time());
        app.open_editorial(hv, true);
        ui.request_animation_frame();
    }
    if (btn_glass(ui, "详情", Rect(hero.x + pad_x + 113.0f, ay, 82.0f, 40.0f),
                  SystemIcon::Count, fnv64("hero.detail"), 14.0f, dark, act_a)) {
        start_morph(st, morph_seed, hv.pic, hv.name, ui.time());
        app.open_editorial(hv, false);
        ui.request_animation_frame();
    }

    // 右下角胶片序数缩略图切换条（丝滑宽幅弹性变形 + 顺滑金条进度）
    if (!narrow && n > 1) {
        const float gap = 8.0f;
        float total_w = 0.0f;
        float ws[5] = {};
        for (int i = 0; i < n && i < 5; ++i) {
            const float at = ui.tween(fnv64("reel.w." + std::to_string(i)),
                                      i == st.hero_idx ? 1.0f : 0.0f, 0.30f, aino::easing::out_quint);
            ws[i] = 66.0f + 32.0f * at;
            total_w += ws[i] + (i ? gap : 0.0f);
        }
        const float rx0 = hero.right() - 36.0f - total_w;
        const float ry = hero.bottom() - 122.0f;

        char cur_s[8], tot_s[12];
        std::snprintf(cur_s, sizeof cur_s, "%02d", st.hero_idx + 1);
        std::snprintf(tot_s, sizeof tot_s, " / %02d", std::min(n, 5));
        const float tw2 = ui.text_width(tot_s, 11.5f, 400);
        const float tw1 = ui.text_width(cur_s, 11.5f, 600);
        ui.draw_text(cur_s, Rect(hero.right() - 36.0f - tw1 - tw2, ry - 22.0f, tw1 + 2.0f, 16.0f),
                     c_gold(th).scaled_alpha(scroll_fade), Style().font(11.5f).weight(600).middle());
        ui.draw_text(tot_s, Rect(hero.right() - 36.0f - tw2, ry - 22.0f, tw2 + 2.0f, 16.0f),
                     (dark ? Color(242, 244, 247, 150) : Color(18, 20, 24, 150)).scaled_alpha(scroll_fade),
                     Style().font(11.5f).weight(400).middle());

        float tx = rx0;
        for (int i = 0; i < n && i < 5; ++i) {
            const Rect tb(tx, ry, ws[i], 42.0f);
            const Vod& sv = app.hero_slides[size_t(i)];
            const std::string& su = !sv.backdrop.empty() ? sv.backdrop : sv.pic;
            const bool hov_tb = ui.hovered(tb);
            const float htb = ui.tween(fnv64("reel.h." + std::to_string(i)), hov_tb ? 1.0f : 0.0f, 0.16f);
            PressScope ps(ui, tb, fnv64("reel.p." + std::to_string(i)), hov_tb && ui.input().down[0], 0.94f);

            draw_image_box(ui, app, su, sv.name, tb, 6.0f, false);
            if (i != st.hero_idx) {
                ui.fill_rect(tb, Color(11, 12, 14, uint8_t(138.0f - 78.0f * htb)), 6.0f);
            }
            const Color bc = (i == st.hero_idx)
                                 ? c_gold(th)
                                 : mix_color(Color(242, 244, 247, 36), Color(242, 244, 247, 110), htb);
            ui.stroke_rect(tb, bc, 6.0f, i == st.hero_idx ? 1.4f : 1.0f);
            if (i == st.hero_idx) {
                const float prog = clamp01((ui.time() - st.hero_auto_t) / 9.0f);
                ui.fill_rect(Rect(tb.x + 1.0f, tb.bottom() - 2.5f, (tb.w - 2.0f) * std::max(0.04f, prog), 2.0f),
                             c_gold(th), 1.0f);
            }
            if (tap(ui, tb)) {
                st.prev_hero_idx = st.hero_idx;
                st.hero_idx = i;
                st.hero_switch_t = ui.time();
                st.hero_auto_t = ui.time();
                ui.request_animation_frame();
            }
            tx += ws[i] + gap;
        }
    }
}

// ---------------------------------------------------------------- 动漫频道（共享滑动模式胶囊 + 滑动星期金胶囊）

void draw_anime_channel(aino::Ui& ui, App& app, const Rect& area, bool narrow, UiState& st) {
    const auto& th = ui.theme();
    const float pad_x = narrow ? 16.0f : 36.0f;
    const float cw = area.w - pad_x * 2.0f;
    const float top_pad = narrow ? 14.0f : (kTopBarH + 18.0f);

    const std::vector<Vod>& list =
        (st.anime_mode == 0) ? app.anime_days[std::max(0, std::min(6, app.anime_day))] : app.shelves[2];
    const Grid g = grid_for(cw, narrow);
    const int total = int(list.size());
    const int rows = (total + g.cols - 1) / g.cols;
    const bool has_banner = (!narrow && st.anime_mode == 0 && !list.empty());
    const float head_h = narrow ? 96.0f : 56.0f;
    const float banner_h = has_banner ? 168.0f : 0.0f;
    const float grid_y0 = top_pad + head_h + (has_banner ? (banner_h + 22.0f) : 14.0f) + 34.0f;
    const float total_h = grid_y0 + std::max(260.0f, float(rows) * (g.ch + g.gap)) + 40.0f;

    const float anim = update_smooth_scroll(ui, area, total_h, st);
    float y = area.y + top_pad - anim;

    draw_serif(ui, "动漫", Rect(area.x + pad_x, y, 80.0f, 32.0f), th.label, 25.0f, 600);

    // 模式切换：滑动胶囊
    static const char* kModes[2] = {"新番表", "热门番剧"};
    Rect mode_rs[2];
    float mx = area.x + pad_x + 76.0f;
    for (int m = 0; m < 2; ++m) {
        const float mw = ui.text_width(kModes[m], 12.5f, 500) + 22.0f;
        mode_rs[m] = Rect(mx, y + 3.0f, mw, 28.0f);
        mx += mw + 6.0f;
    }
    draw_sliding_pill(ui, fnv64("anime.mode.pill"), mode_rs[st.anime_mode == 0 ? 0 : 1], th.fill_hover, 14.0f);
    for (int m = 0; m < 2; ++m) {
        const bool act = (st.anime_mode == m);
        const float ht = ui.tween(fnv64("an.m." + std::to_string(m)), ui.hovered(mode_rs[m]) ? 1.0f : 0.0f, 0.14f);
        ui.draw_text(kModes[m], mode_rs[m], mix_color(th.label3, th.label, act ? 1.0f : ht * 0.8f),
                     Style().font(12.5f).weight(500).center().middle());
        if (tap(ui, mode_rs[m])) {
            st.anime_mode = m;
            if (m == 0) app.load_anime_calendar(false);
            ui.request_animation_frame();
        }
    }

    const std::time_t now_t = std::time(nullptr);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &now_t);
#else
    localtime_r(&now_t, &tmv);
#endif
    const int today = (tmv.tm_wday == 0) ? 6 : (tmv.tm_wday - 1);
    static const char* kWeek[7] = {"周一", "周二", "周三", "周四", "周五", "周六", "周日"};

    // 周一~周日：放映金胶囊整条丝滑滑动
    if (st.anime_mode == 0) {
        float wy = narrow ? (y + 42.0f) : (y + 2.0f);
        float wx = narrow ? (area.x + pad_x) : (area.right() - pad_x);
        float wws[7] = {};
        std::string wlbls[7];
        float sum_w = 0.0f;
        for (int d = 0; d < 7; ++d) {
            wlbls[d] = (!narrow && d == today) ? (std::string(kWeek[d]) + " · 今日") : kWeek[d];
            wws[d] = ui.text_width(wlbls[d], 12.0f, 500) + (narrow ? 16.0f : 24.0f);
            sum_w += wws[d] + (d ? 6.0f : 0.0f);
        }
        if (!narrow) wx -= sum_w;
        Rect day_rs[7];
        for (int d = 0; d < 7; ++d) {
            day_rs[d] = Rect(wx, wy, wws[d], 30.0f);
            ui.fill_rect(day_rs[d], th.fill, 15.0f);
            wx += wws[d] + 6.0f;
        }
        const int cur_day = std::max(0, std::min(6, app.anime_day));
        draw_sliding_pill(ui, fnv64("anime.week.pill"), day_rs[cur_day], c_gold(th), 15.0f);
        for (int d = 0; d < 7; ++d) {
            const bool act = (cur_day == d);
            const float ht = ui.tween(fnv64("an.d." + std::to_string(d)), ui.hovered(day_rs[d]) ? 1.0f : 0.0f, 0.14f);
            if (!act && ht > 0.02f) ui.fill_rect(day_rs[d], th.fill_hover.scaled_alpha(ht), 15.0f);
            ui.draw_text(wlbls[d], day_rs[d], act ? Color::hex(0x0B0C0E) : mix_color(th.label2, th.label, ht),
                         Style().font(12.0f).weight(act ? 600 : 500).center().middle());
            if (tap(ui, day_rs[d])) {
                app.anime_day = d;
                st.reset_scroll = true;
                ui.request_animation_frame();
            }
        }
    }

    y += head_h - 8.0f;
    ui.draw_line(area.x + pad_x, y, area.right() - pad_x, y, th.separator, 1.0f);
    y += 18.0f;

    if (has_banner) {
        const Vod& feat = list[0];
        const Rect bn(area.x + pad_x, y, cw, banner_h);
        draw_image_box(ui, app, !feat.backdrop.empty() ? feat.backdrop : feat.pic, feat.name, bn, 12.0f, false);
        ui.fill_rect(bn, Color(11, 12, 14, 150), 12.0f);
        ui.fill_rect_grad(bn, Color(11, 12, 14, 24), Color(11, 12, 14, 224), 12.0f);
        ui.stroke_rect(bn, th.separator, 12.0f, 1.0f);

        draw_serif(ui, feat.name, Rect(bn.x + 24.0f, bn.bottom() - 82.0f, bn.w - 260.0f, 34.0f),
                   Color::hex(0xF2F4F7), 26.0f, 600, false, true);
        std::string meta;
        if (feat.score > 0.05) {
            char b[16]; std::snprintf(b, sizeof b, "%.1f", feat.score); meta = b;
        }
        if (!feat.type_name.empty()) meta += (meta.empty() ? "" : " · ") + feat.type_name;
        ui.draw_text(meta, Rect(bn.x + 24.0f, bn.bottom() - 40.0f, bn.w - 260.0f, 20.0f),
                     Color(242, 244, 247, 195), Style().font(13.0f).weight(400).middle());

        const Rect seed_r(bn.x + 24.0f, bn.y + 12.0f, 96.0f, 144.0f);
        if (btn_primary(ui, "播放", Rect(bn.right() - 196.0f, bn.bottom() - 56.0f, 92.0f, 36.0f),
                        SystemIcon::Play, fnv64("anime.feat.play"), 13.5f, true)) {
            start_morph(st, seed_r, feat.pic, feat.name, ui.time());
            app.open_editorial(feat, true);
            ui.request_animation_frame();
        }
        if (btn_glass(ui, "详情", Rect(bn.right() - 94.0f, bn.bottom() - 56.0f, 72.0f, 36.0f),
                      SystemIcon::Count, fnv64("anime.feat.det"), 13.5f, true)) {
            start_morph(st, seed_r, feat.pic, feat.name, ui.time());
            app.open_editorial(feat, false);
            ui.request_animation_frame();
        }
        y += banner_h + 22.0f;
    }

    const std::string sec_title =
        (st.anime_mode == 0) ? (std::string(kWeek[std::max(0, std::min(6, app.anime_day))]) + "放送") : "热门番剧";
    draw_shelf_title(ui, sec_title, area.x + pad_x, y, th);
    if (total > 0) {
        ui.draw_text(std::to_string(total) + " 部", Rect(area.right() - pad_x - 80.0f, y, 80.0f, 22.0f),
                     th.label3, Style().font(12.0f).weight(400).right().middle());
    }
    y += 34.0f;

    if (list.empty()) {
        draw_skeleton_grid(ui, Rect(area.x + pad_x, y, cw, 320.0f), g, g.cols * 2);
        return;
    }

    for (int i = 0; i < total; ++i) {
        const int r = i / g.cols, c = i % g.cols;
        const float cx = area.x + pad_x + float(c) * (g.cw + g.gap);
        const float cy = y + float(r) * (g.ch + g.gap);
        if (cy + g.ch < area.y - 40.0f || cy > area.bottom() + 40.0f) continue;
        Rect card_p;
        const int act = draw_poster_card(ui, app, list[size_t(i)], Rect(cx, cy, g.cw, g.ch), g,
                                         fnv64("an." + std::to_string(st.anime_mode) + "." + list[size_t(i)].name),
                                         &card_p);
        if (act != 0) {
            start_morph(st, card_p, list[size_t(i)].pic, list[size_t(i)].name, ui.time());
            app.open_editorial(list[size_t(i)], act == 2);
        }
    }
}

// ---------------------------------------------------------------- 首页与各频道页

void page_home(aino::Ui& ui, App& app, const Rect& area, bool narrow, UiState& st) {
    if (app.channel == 3) {
        draw_anime_channel(ui, app, area, narrow, st);
        return;
    }

    const auto& th = ui.theme();
    const float pad_x = narrow ? 16.0f : 36.0f;
    const float cw = area.w - pad_x * 2.0f;
    const Grid g = grid_for(cw, narrow);

    // ---- 频道视图（剧集=1 / 电影=2 / 综艺=4 / 纪录片=5）----
    if (app.channel != 0) {
        const int sidx = (app.channel == 1) ? 0 : (app.channel == 2) ? 1 : (app.channel == 4) ? 3 : 4;
        static const char* kChanTitles[5] = {"热播剧集", "近期电影", "热门番剧", "热门综艺", "精选纪录片"};
        const auto& items = app.shelves[sidx];
        const float top_pad = narrow ? 16.0f : (kTopBarH + 22.0f);
        const int rows = (int(items.size()) + g.cols - 1) / g.cols;
        const float step = g.ch + g.gap;
        const float total_h = top_pad + 46.0f + std::max(260.0f, float(rows) * step) + 46.0f;

        const float anim = update_smooth_scroll(ui, area, total_h, st);
        float y = area.y + top_pad - anim;
        draw_serif(ui, kChanTitles[sidx], Rect(area.x + pad_x, y, 240.0f, 32.0f), th.label, 25.0f, 600);
        y += 46.0f;

        if (items.empty()) {
            draw_shelf_empty(ui, app, sidx, Rect(area.x + pad_x, y, cw, 400.0f), g, g.cols * 2);
            return;
        }
        for (int i = 0; i < int(items.size()); ++i) {
            const int r = i / g.cols, c = i % g.cols;
            const float cx = area.x + pad_x + float(c) * (g.cw + g.gap);
            const float cy = y + float(r) * step;
            if (cy + g.ch < area.y - 40.0f || cy > area.bottom() + 40.0f) continue;
            Rect card_p;
            const int act = draw_poster_card(ui, app, items[size_t(i)], Rect(cx, cy, g.cw, g.ch), g,
                                             fnv64("ch." + std::to_string(sidx) + "." + items[size_t(i)].name),
                                             &card_p);
            if (act != 0) {
                start_morph(st, card_p, items[size_t(i)].pic, items[size_t(i)].name, ui.time());
                app.open_editorial(items[size_t(i)], act == 2);
            }
        }
        if (app.shelf_more[sidx] && !app.shelf_busy[sidx] && anim + area.h >= total_h - 220.0f) {
            app.load_shelf_more(sidx);
        }
        return;
    }

    // ---- 首页总览：全出血 16:9 放映室巨幕 + 5 大精选货架 + 右上 1 键续播胶囊 ----
    const float hero_h = narrow ? 370.0f : 486.0f;
    const float shelf_block_h = 34.0f + g.ch + 28.0f;
    const float overlap = narrow ? 14.0f : 26.0f;
    const float total_h = hero_h - overlap + shelf_block_h * 5.0f + 24.0f;

    const float anim = update_smooth_scroll(ui, area, total_h, st);
    float y = area.y - anim;
    draw_home_hero(ui, app, Rect(area.x, y, area.w, hero_h), anim, narrow, st);
    y += hero_h - overlap;

    struct ShelfSpec { int idx; const char* title; int target_ch; };
    static const ShelfSpec kShelves[5] = {
        {0, "热播剧集", 1},
        {1, "近期电影", 2},
        {2, "热门番剧", 3},
        {3, "热门综艺", 4},
        {4, "精选纪录片", 5},
    };

    for (int s = 0; s < 5; ++s) {
        const auto& sp = kShelves[s];
        const auto& items = app.shelves[sp.idx];
        if (y + shelf_block_h >= area.y - 40.0f && y <= area.bottom() + 40.0f) {
            draw_shelf_title(ui, sp.title, area.x + pad_x, y, th);

            // 右侧：「全部 ›」带平滑微位移
            const Rect more_r(area.right() - pad_x - 48.0f, y, 48.0f, 22.0f);
            const float hm = ui.tween(fnv64("shelf.more." + std::to_string(s)), ui.hovered(more_r) ? 1.0f : 0.0f, 0.16f);
            ui.draw_text("全部", Rect(more_r.x, more_r.y, 32.0f, more_r.h),
                         mix_color(th.label3, th.label, hm), Style().font(12.5f).weight(400).right().middle());
            ui.draw_text("›", Rect(more_r.x + 34.0f + 3.0f * hm, more_r.y, 12.0f, more_r.h),
                         mix_color(th.label3, c_gold(th), hm), Style().font(13.5f).weight(500).middle());
            if (tap(ui, more_r)) {
                st.page_dir = 1;
                app.channel = sp.target_ch;
                if (sp.target_ch == 3) app.load_anime_calendar(false);
                st.reset_scroll = true;
                ui.request_animation_frame();
            }

            // 首栏右上角 1 键续播紧凑胶囊
            if (s == 0 && !app.hist.empty() && !narrow) {
                const Hist& h0 = app.hist[0];
                const std::string lbl = "继续 · " + h0.name + (h0.ep.empty() ? "" : (" " + h0.ep));
                const std::string show = elide(ui, lbl, 240.0f, 12.0f, 400);
                const float rw = ui.text_width(show, 12.0f, 400) + 48.0f;
                const Rect chip(more_r.x - rw - 14.0f, y - 4.0f, rw, 30.0f);
                const bool hov = ui.hovered(chip);
                const float ht = ui.tween(fnv64("home.resume"), hov ? 1.0f : 0.0f, 0.16f);
                {
                    PressScope ps(ui, chip, fnv64("home.resume.p"), hov && ui.input().down[0], 0.96f);
                    ui.fill_rect(chip, mix_color(th.fill, th.fill_hover, ht), 15.0f);
                    ui.stroke_rect(chip, mix_color(th.separator, c_gold(th).with_alpha(125), ht), 15.0f, 1.0f);
                    ui.fill_circle(chip.x + 12.0f, chip.cy(), 3.0f, c_gold(th));
                    ui.draw_text(show, Rect(chip.x + 21.0f, chip.y, rw - 44.0f, chip.h),
                                 mix_color(th.label2, th.label, ht), Style().font(12.0f).weight(400).middle());
                    ui.system_icon(SystemIcon::Play, Rect(chip.right() - 19.0f + 1.5f * ht, chip.cy() - 5.0f, 10.0f, 10.0f),
                                   c_gold(th));
                }
                if (tap(ui, chip)) {
                    if (!h0.url.empty()) app.play_url_direct(h0.url, h0.name + " " + h0.ep);
                    else {
                        start_morph(st, chip, h0.pic, h0.name, ui.time());
                        Vod v; v.src = h0.src; v.id = h0.id; v.name = h0.name; v.pic = h0.pic;
                        app.open_detail(v);
                    }
                    ui.request_animation_frame();
                }
            }

            const float row_y = y + 34.0f;
            if (items.empty()) {
                draw_shelf_empty(ui, app, sp.idx, Rect(area.x + pad_x, row_y, cw, g.ch), g, g.cols);
            } else {
                const int show_n = std::min(g.cols, int(items.size()));
                for (int i = 0; i < show_n; ++i) {
                    const float cx = area.x + pad_x + float(i) * (g.cw + g.gap);
                    Rect card_p;
                    const int act = draw_poster_card(ui, app, items[size_t(i)], Rect(cx, row_y, g.cw, g.ch), g,
                                                     fnv64("home." + std::to_string(s) + "." + items[size_t(i)].name),
                                                     &card_p);
                    if (act != 0) {
                        start_morph(st, card_p, items[size_t(i)].pic, items[size_t(i)].name, ui.time());
                        app.open_editorial(items[size_t(i)], act == 2);
                    }
                }
            }
        }
        y += shelf_block_h;
    }
}

// ---------------------------------------------------------------- 详情页（一镜到底共享海报飞行 + 阶梯信息浮现 + 滑动分段）

void page_detail(aino::Ui& ui, App& app, const Rect& area, bool narrow, UiState& st) {
    const auto& th = ui.theme();
    const Vod& v = app.cur;
    const std::string key = v.src + "|" + v.id + "|" + v.name;
    std::string active_source_name;
    int active_source_latency = -1;
    bool active_source_alive = false;
    for (const Source& source : app.sources) {
        if (source.key != v.src) continue;
        active_source_name = source.name;
        active_source_latency = source.latency_ms;
        active_source_alive = source.alive;
        break;
    }
    if (active_source_name.empty()) active_source_name = v.src;
    const std::string source_delay = app.detail_loading ? "加载中" :
                                     active_source_latency > 0 ? std::to_string(active_source_latency) + " ms" :
                                     active_source_alive ? "测速中" : "未测速";
    bool has_alternative_source = false;
    for (const Source& source : app.sources)
        if (source.enabled && source.key != v.src) {
            has_alternative_source = true;
            break;
        }
    if (st.detail_key != key) {
        st.detail_key = key;
        st.detail_expanded = false;
        st.ep_range = 0;
    }

    const float pad_x = narrow ? 16.0f : 40.0f;
    const float cw = area.w - pad_x * 2.0f;
    const float top_pad = narrow ? 18.0f : 86.0f;

    int watched_idx = -1;
    std::string watched_ep;
    for (const auto& h : app.hist) {
        if (h.name == v.name) {
            watched_ep = h.ep;
            break;
        }
    }
    const int r_idx = (app.detail_route >= 0 && app.detail_route < int(v.routes.size())) ? app.detail_route : 0;
    const Route* rt = v.routes.empty() ? nullptr : &v.routes[size_t(r_idx)];
    const int ep_total = rt ? int(rt->eps.size()) : 0;
    if (rt && !watched_ep.empty()) {
        for (int i = 0; i < ep_total; ++i)
            if (rt->eps[size_t(i)].name == watched_ep) { watched_idx = i; break; }
    }

    const int chunks = (ep_total + kEpChunk - 1) / kEpChunk;
    if (st.ep_range >= std::max(1, chunks)) st.ep_range = 0;
    const int show_start = st.ep_range * kEpChunk;
    const int show_end = std::min(ep_total, show_start + kEpChunk);
    const int show_cnt = std::max(0, show_end - show_start);
    const int ep_cols = narrow ? 5 : 10;
    const int ep_rows = (show_cnt + ep_cols - 1) / ep_cols;

    const float head_h = narrow ? 410.0f : 316.0f;
    const float ep_sec_h = 54.0f + std::max(56.0f, float(ep_rows) * (narrow ? 52.0f : 49.0f));
    const float total_h = top_pad + head_h + ep_sec_h + 72.0f;

    const float anim = update_smooth_scroll(ui, area, total_h, st);
    const float y0 = area.y - anim;
    const Color bg_edge = th.window_bg;

    // 一镜到底入场进度（共享元素飞行 0.40s out_quint + 右侧信息阶梯显现）
    const float morph_dt = ui.time() - st.morph.start_t;
    const bool morph_in = (st.morph.active && !st.morph.reverse && morph_dt >= 0.0f && morph_dt < 0.42f);
    const float mk = morph_in ? aino::easing::out_quint(morph_dt / 0.42f) : 1.0f;
    if (morph_in) ui.request_animation_frame();
    else if (st.morph.active && !st.morph.reverse && morph_dt >= 0.42f) st.morph.active = false;

    const float t_bg = morph_in ? stagger_progress(morph_dt, 0.00f, 0.36f) : 1.0f;
    const float t_tit = morph_in ? stagger_progress(morph_dt, 0.06f, 0.32f) : 1.0f;
    const float t_act = morph_in ? stagger_progress(morph_dt, 0.11f, 0.30f) : 1.0f;
    const float t_syn = morph_in ? stagger_progress(morph_dt, 0.15f, 0.28f) : 1.0f;
    const float t_eps = morph_in ? stagger_progress(morph_dt, 0.18f, 0.26f) : 1.0f;

    // 顶部 16:9 剧照氛围背景（带入场微推镜 + 滚动视差）
    const float bg_h = narrow ? 300.0f : 460.0f;
    const Rect bg_box(area.x, y0, area.w, bg_h);
    const std::string& bg_url = !v.backdrop.empty() ? v.backdrop : v.pic;
    const float s = ui.dpi_scale();
    ui.push_clip(bg_box);
    {
        const float py = std::max(0.0f, anim) * 0.35f;
        bool pushed = false;
        if (morph_in || py > 0.5f) {
            Transform cam;
            cam.scale = 1.0f + (1.0f - t_bg) * 0.05f;
            cam.translate = Vec2(0.0f, py);
            cam.origin = Vec2(bg_box.cx(), bg_box.cy());
            ui.push_transform(cam);
            pushed = true;
        }
        if (auto img = app.posters.get(bg_url, std::max(1, int(std::lround(bg_box.w * s))),
                                       std::max(1, int(std::lround(bg_box.h * s))))) {
            ui.draw_image(*img, bg_box);
            if (v.backdrop.empty()) ui.backdrop_blur(bg_box, 0.0f, 18.0f);
        }
        if (pushed) ui.pop_transform();
    }
    ui.pop_clip();

    if (morph_in) {
        ui.fill_rect(bg_box, bg_edge.with_alpha(uint8_t(215.0f * (1.0f - t_bg))), 0.0f);
    }

    ui.fill_rect_grad(bg_box, Color(bg_edge.r, bg_edge.g, bg_edge.b, th.is_dark() ? 70 : 120),
                      Color(bg_edge.r, bg_edge.g, bg_edge.b, 255), 0.0f);
    fill_rect_hgrad(ui, Rect(bg_box.x, bg_box.y, bg_box.w * 0.68f, bg_box.h),
                    Color(bg_edge.r, bg_edge.g, bg_edge.b, th.is_dark() ? 220 : 230),
                    Color(bg_edge.r, bg_edge.g, bg_edge.b, 0));
    ui.fill_rect_grad(Rect(bg_box.x, bg_box.bottom() - 150.0f, bg_box.w, 150.0f),
                      Color(bg_edge.r, bg_edge.g, bg_edge.b, 95), bg_edge, 0.0f);

    float y = y0 + top_pad;

    if (narrow) {
        const Rect bk(area.x + 8.0f, y0 + 8.0f, 46.0f, 46.0f);
        ui.fill_circle(bk.cx(), bk.cy(), 17.0f, Color(11, 12, 14, 155));
        ui.system_icon(SystemIcon::Prev, Rect(bk.cx() - 7.5f, bk.cy() - 7.5f, 15.0f, 15.0f), Color::white());
        if (tap(ui, bk)) { start_reverse_morph(st, app, ui.time()); app.back(); ui.request_animation_frame(); }
        y += 34.0f;
    }

    // ---- 头部：共享元素海报直接从列表位置平滑飞抵目标槽位！----
    const float pw = narrow ? std::min(92.0f, std::max(76.0f, cw * 0.32f)) : 194.0f;
    const float ph = std::floor(pw * 1.5f);
    const Rect poster_target(area.x + pad_x, y, pw, ph);
    st.morph.last_detail_poster = poster_target;

    const Rect poster_r = morph_in ? lerp_rect(st.morph.from_rect, poster_target, mk) : poster_target;
    ui.drop_shadow(poster_r, kCardRadius, 22.0f * (0.4f + 0.6f * mk),
                   Color(0, 0, 0, uint8_t((th.is_dark() ? 175.0f : 55.0f) * (0.5f + 0.5f * mk))), 8.0f);
    if (morph_in) {
        // 飞行过程中锁死目标分辨率缓存键，丝滑零闪烁
        draw_image_cached_size(ui, app, v.pic, v.name, poster_r,
                               int(std::lround(pw * s)), int(std::lround(ph * s)), kCardRadius);
        ui.stroke_rect(poster_r, th.separator, kCardRadius, 1.0f);
    } else {
        draw_image_box(ui, app, v.pic, v.name, poster_r, kCardRadius, true);
    }

    const float ix = narrow ? (poster_target.right() + 12.0f) : (poster_target.right() + 34.0f);
    const float iw = std::max(140.0f, area.right() - pad_x - ix);
    float iy = y + (narrow ? 4.0f : 14.0f);

    // 片名 + 元数据（阶梯滑入）
    const float tit_dy = (1.0f - t_tit) * 16.0f;
    const float title_font = narrow ? 21.0f : 38.0f;
    if (narrow) {
        const auto title_lines = take_lines(ui, wrap_lines(ui, v.name, iw, title_font, 600), 2, iw, title_font, 600);
        const float title_line_h = ui.line_height(title_font) + 2.0f;
        for (const std::string& line : title_lines) {
            draw_serif(ui, line, Rect(ix, iy + tit_dy, iw, title_line_h),
                       th.label.scaled_alpha(t_tit), title_font, 600, false, th.is_dark());
            iy += title_line_h;
        }
        if (title_lines.empty()) iy += title_line_h;
    } else {
        draw_serif(ui, v.name, Rect(ix, iy + tit_dy, iw, 46.0f),
                   th.label.scaled_alpha(t_tit), title_font, 600, false, th.is_dark());
        iy += 52.0f;
    }

    std::string meta;
    float mx = ix;
    if (v.score > 0.05) {
        char sbuf[16]; std::snprintf(sbuf, sizeof sbuf, "%.1f", v.score);
        const float sw = ui.text_width(sbuf, 13.5f, 600);
        ui.draw_text(sbuf, Rect(mx, iy + tit_dy, sw + 4.0f, 20.0f), c_gold(th).scaled_alpha(t_tit),
                     Style().font(13.5f).weight(600).middle());
        mx += sw + 10.0f;
    }
    auto add_m = [&](const std::string& p) {
        if (p.empty()) return;
        meta += (meta.empty() && v.score <= 0.05 ? "" : " · ") + p;
    };
    add_m(v.year);
    if (!v.area.empty() && v.area != v.type_name) add_m(v.area);
    add_m(v.type_name);
    if (ep_total > 1) add_m("全 " + std::to_string(ep_total) + " 集");
    ui.draw_text(elide(ui, meta, std::max(40.0f, iw - (mx - ix)), 13.0f, 400),
                 Rect(mx, iy + tit_dy, std::max(40.0f, iw - (mx - ix)), 20.0f),
                 th.label2.scaled_alpha(t_tit), Style().font(13.0f).weight(400).middle());
    iy += 34.0f;

    // 操作按钮行
    const float act_x = narrow ? (area.x + pad_x) : ix;
    const float act_y = (narrow ? (poster_target.bottom() + 14.0f) : iy) + (1.0f - t_act) * 14.0f;
    const int play_ep = (watched_idx >= 0) ? watched_idx : 0;
    const std::string play_lbl =
        (watched_idx >= 0 && !watched_ep.empty()) ? ("继续 " + watched_ep) : "播放";
    const float play_w = narrow ? std::min(170.0f, std::max(104.0f, cw - (ep_total > 1 ? 94.0f : 0.0f)))
                                : std::max(104.0f, ui.text_width(play_lbl, 14.0f, 600) + 52.0f);
    float bx = act_x;
    if (btn_primary(ui, app.play_busy ? "解析中…" : play_lbl, Rect(bx, act_y, play_w, 40.0f),
                    SystemIcon::Play, fnv64("det.play"), 14.0f, th.is_dark(), t_act)) {
        if (!v.routes.empty()) app.play(r_idx, play_ep);
        else app.open_editorial(v, true);
        ui.request_animation_frame();
    }
    bx += play_w + 10.0f;

    if (ep_total > 1 && play_ep + 1 < ep_total) {
        if (btn_glass(ui, "下一集", Rect(bx, act_y, 84.0f, 40.0f),
                      SystemIcon::Count, fnv64("det.next"), 13.5f, th.is_dark(), t_act)) {
            app.play(r_idx, play_ep + 1);
            ui.request_animation_frame();
        }
        bx += 94.0f;
    }

    const bool fav = app.is_fav(v.src, v.id);
    if (narrow) {
        const float sub_y = act_y + 48.0f;
        const float fav_w = std::min(78.0f, cw * 0.28f);
        if (btn_glass(ui, fav ? "已收藏" : "收藏", Rect(act_x, sub_y, fav_w, 42.0f),
                      fav ? SystemIcon::Check : SystemIcon::Plus, fnv64("det.fav"), 12.0f, th.is_dark(), t_act)) {
            app.toggle_fav(v);
            ui.request_animation_frame();
        }

        const float change_w = has_alternative_source ? std::min(78.0f, cw * 0.28f) : 0.0f;
        const float info_x = act_x + fav_w + 6.0f;
        const float info_w = std::max(64.0f, cw - fav_w - change_w - (has_alternative_source ? 18.0f : 12.0f));
        const Rect info(info_x, sub_y, info_w, 42.0f);
        const Color dot = active_source_alive ? th.green : th.label4;
        ui.fill_rect(info, th.fill, 10.0f);
        ui.stroke_rect(info, th.separator, 10.0f, 1.0f);
        ui.fill_circle(info.x + 10.0f, info.cy(), 3.0f, dot);
        const std::string source_info = elide(ui, active_source_name + " · " + source_delay,
                                              info.w - 24.0f, 10.5f, 500);
        ui.draw_text(source_info, Rect(info.x + 18.0f, info.y, info.w - 22.0f, info.h), th.label2,
                     Style().font(10.5f).weight(500).middle());

        if (has_alternative_source) {
            const Rect change(info.right() + 6.0f, sub_y, change_w, 42.0f);
            if (btn_glass(ui, app.detail_loading ? "搜索中" : "换源", change,
                          SystemIcon::Count, fnv64("det.source.change"), 12.0f, th.is_dark(), t_act)) {
                app.switch_detail_source();
                ui.request_animation_frame();
            }
        }
    } else {
        if (btn_glass(ui, fav ? "已收藏" : "收藏", Rect(bx, act_y, 88.0f, 40.0f),
                      fav ? SystemIcon::Check : SystemIcon::Plus, fnv64("det.fav"), 13.5f, th.is_dark(), t_act)) {
            app.toggle_fav(v);
            ui.request_animation_frame();
        }
        bx += 98.0f;

        const float change_w = has_alternative_source ? 84.0f : 0.0f;
        if (has_alternative_source && bx + change_w <= area.right() - pad_x) {
            if (btn_glass(ui, app.detail_loading ? "搜索中…" : "换源", Rect(bx, act_y, change_w, 40.0f),
                          SystemIcon::Count, fnv64("det.source.change"), 12.5f, th.is_dark(), t_act)) {
                app.switch_detail_source();
                ui.request_animation_frame();
            }
            bx += change_w + 8.0f;
        }

        const std::string source_info = active_source_name + " · " + source_delay;
        const float info_w = ui.text_width(source_info, 11.5f, 500) + 28.0f;
        if (bx + info_w <= area.right() - pad_x) {
            const Rect info(bx, act_y + 4.0f, info_w, 32.0f);
            ui.fill_rect(info, th.fill.scaled_alpha(t_act), 16.0f);
            ui.stroke_rect(info, th.separator.scaled_alpha(t_act), 16.0f, 1.0f);
            ui.fill_circle(info.x + 11.0f, info.cy(), 3.0f,
                           active_source_alive ? th.green.scaled_alpha(t_act) : th.label4.scaled_alpha(t_act));
            ui.draw_text(source_info, Rect(info.x + 19.0f, info.y, info.w - 22.0f, info.h),
                         th.label3.scaled_alpha(t_act), Style().font(11.5f).weight(500).middle());
        }
        if (!app.detected_player.empty() && bx + 110.0f <= area.right() - pad_x) {
            const float pw_chip = ui.text_width(app.detected_player, 12.0f, 400) + 32.0f;
            const Rect pc(bx + info_w + 6.0f, act_y + 4.0f, pw_chip, 32.0f);
            ui.fill_rect(pc, th.fill.scaled_alpha(t_act), 16.0f);
            ui.stroke_rect(pc, th.separator.scaled_alpha(t_act), 16.0f, 1.0f);
            ui.fill_circle(pc.x + 12.0f, pc.cy(), 3.0f, c_gold(th).scaled_alpha(t_act));
            ui.draw_text(app.detected_player, Rect(pc.x + 21.0f, pc.y, pc.w - 26.0f, pc.h),
                         th.label3.scaled_alpha(t_act), Style().font(12.0f).weight(400).middle());
        }
    }

    // 简介与演职员
    const float syn_x = narrow ? (area.x + pad_x) : ix;
    const float syn_w = narrow ? cw : std::min(660.0f, iw);
    float syn_y = (narrow ? (act_y + 98.0f) : (iy + 54.0f)) + (1.0f - t_syn) * 12.0f;
    if (!v.content.empty()) {
        const auto& lines = wrap_lines(ui, v.content, syn_w, 13.5f, 400);
        const auto show = take_lines(ui, lines, st.detail_expanded ? 8 : 3, syn_w, 13.5f, 400);
        const float lh = ui.line_height(13.5f) + 5.0f;
        for (const auto& l : show) {
            ui.draw_text(l, Rect(syn_x, syn_y, syn_w, lh), th.label2.scaled_alpha(t_syn),
                         Style().font(13.5f).weight(400).middle());
            syn_y += lh;
        }
        if (lines.size() > 3) {
            const Rect exp_r(syn_x, syn_y, 48.0f, 20.0f);
            ui.draw_text(st.detail_expanded ? "收起" : "展开", exp_r, c_gold(th).scaled_alpha(t_syn),
                         Style().font(12.0f).weight(500).middle());
            if (tap(ui, exp_r)) { st.detail_expanded = !st.detail_expanded; ui.request_animation_frame(); }
            syn_y += 22.0f;
        }
    }
    if (!v.director.empty() || !v.actor.empty()) {
        std::string cred;
        if (!v.director.empty()) cred += "导演 " + v.director;
        if (!v.actor.empty()) cred += (cred.empty() ? "" : "   ·   ") + std::string("主演 ") + v.actor;
        ui.draw_text(elide(ui, cred, syn_w, 12.5f, 400), Rect(syn_x, syn_y + 4.0f, syn_w, 18.0f),
                     th.label3.scaled_alpha(t_syn), Style().font(12.5f).weight(400).middle());
    }

    // ---- 选集区（共享滑动分段金胶囊 + 顺滑悬停/按压集数按钮）----
    y = std::max(poster_target.bottom() + (narrow ? 142.0f : 34.0f), syn_y + 38.0f) + (1.0f - t_eps) * 14.0f;

    draw_shelf_title(ui, "选集", area.x + pad_x, y, th, t_eps);

    if (!narrow && chunks > 1) {
        std::vector<Rect> range_rs;
        std::vector<std::string> range_ls;
        float tx = area.x + pad_x + 68.0f;
        for (int c = 0; c < chunks && c < 8; ++c) {
            const int a = c * kEpChunk + 1;
            const int b = std::min(ep_total, (c + 1) * kEpChunk);
            const std::string lbl = std::to_string(a) + "–" + std::to_string(b);
            const float tw = ui.text_width(lbl, 12.0f, 500) + 20.0f;
            if (tx + tw > area.right() - pad_x - 160.0f) break;
            const Rect tr(tx, y - 2.0f, tw, 26.0f);
            ui.fill_rect(tr, th.fill.scaled_alpha(t_eps), 13.0f);
            range_rs.push_back(tr);
            range_ls.push_back(lbl);
            tx += tw + 6.0f;
        }
        if (!range_rs.empty()) {
            const int active_r = std::max(0, std::min(int(range_rs.size()) - 1, st.ep_range));
            draw_sliding_pill(ui, fnv64("det.ep.range"), range_rs[size_t(active_r)],
                              c_gold_soft(th).scaled_alpha(t_eps), 13.0f);
            for (int c = 0; c < int(range_rs.size()); ++c) {
                const bool act = (c == active_r);
                const float ht = ui.tween(fnv64("det.rng." + std::to_string(c)),
                                          ui.hovered(range_rs[size_t(c)]) ? 1.0f : 0.0f, 0.14f);
                ui.draw_text(range_ls[size_t(c)], range_rs[size_t(c)],
                             (act ? c_gold(th) : mix_color(th.label3, th.label, ht)).scaled_alpha(t_eps),
                             Style().font(12.0f).weight(500).center().middle());
                if (tap(ui, range_rs[size_t(c)])) { st.ep_range = c; ui.request_animation_frame(); }
            }
        }
    }

    float rx = area.right() - pad_x;
    if (narrow) {
        y += 34.0f;
        if (chunks > 1) {
            const float w = 76.0f;
            const Rect prev(area.x + pad_x, y - 2.0f, w, 32.0f);
            const Rect next(area.right() - pad_x - w, y - 2.0f, w, 32.0f);
            const int active_start = st.ep_range * kEpChunk + 1;
            const int active_end = std::min(ep_total, (st.ep_range + 1) * kEpChunk);
            ui.draw_text(std::to_string(int(active_start)) + "–" + std::to_string(active_end) +
                             " / " + std::to_string(ep_total),
                         Rect(prev.right() + 6.0f, y - 2.0f, std::max(30.0f, cw - 2.0f * (w + 6.0f)), 32.0f),
                         th.label3.scaled_alpha(t_eps), Style().font(11.5f).weight(500).center().middle());
            if (btn_glass(ui, "上一组", prev, SystemIcon::Count, fnv64("det.ep.prev"),
                          11.0f, th.is_dark(), t_eps) && st.ep_range > 0) {
                --st.ep_range;
                ui.request_animation_frame();
            }
            if (btn_glass(ui, "下一组", next, SystemIcon::Count, fnv64("det.ep.next"),
                          11.0f, th.is_dark(), t_eps) && st.ep_range + 1 < chunks) {
                ++st.ep_range;
                ui.request_animation_frame();
            }
            y += 38.0f;
        }

        if (ep_total > 1) {
            const Rect ord_r(area.right() - pad_x - 72.0f, y - 2.0f, 72.0f, 32.0f);
            const std::string ord_lbl = st.detail_reverse_eps ? "倒序" : "正序";
            if (btn_glass(ui, ord_lbl, ord_r, SystemIcon::Count, fnv64("det.ord"),
                          11.5f, th.is_dark(), t_eps)) {
                st.detail_reverse_eps = !st.detail_reverse_eps;
                ui.request_animation_frame();
            }
        }
        if (v.routes.size() > 1) {
            const float rw = std::min(172.0f, cw - 80.0f);
            const Rect route_r(area.x + pad_x, y - 2.0f, rw, 32.0f);
            const std::string route_label = elide(ui, v.routes[size_t(r_idx)].name, rw - 28.0f, 11.5f, 500);
            if (btn_glass(ui, route_label, route_r, SystemIcon::Count, fnv64("det.rt.mobile"),
                          11.5f, th.is_dark(), t_eps)) {
                app.detail_route = (r_idx + 1) % int(v.routes.size());
                st.ep_range = 0;
                ui.request_animation_frame();
            }
        }
        y += 38.0f;
    } else if (ep_total > 1) {
        const std::string ord_lbl = st.detail_reverse_eps ? "倒序" : "正序";
        const Rect ord_r(rx - 52.0f, y - 3.0f, 52.0f, 28.0f);
        const float ho = ui.tween(fnv64("det.ord"), ui.hovered(ord_r) ? 1.0f : 0.0f, 0.14f);
        ui.fill_rect(ord_r, mix_color(th.fill, th.fill_hover, ho).scaled_alpha(t_eps), 14.0f);
        ui.draw_text(ord_lbl, ord_r, mix_color(th.label2, th.label, ho).scaled_alpha(t_eps),
                     Style().font(12.0f).weight(500).center().middle());
        if (tap(ui, ord_r)) { st.detail_reverse_eps = !st.detail_reverse_eps; ui.request_animation_frame(); }
        rx -= 60.0f;
    }
    if (!narrow && !v.routes.empty()) {
        const std::string rname = elide(ui, v.routes[size_t(r_idx)].name, 96.0f, 12.0f, 500);
        const float rw = ui.text_width(rname, 12.0f, 500) + (v.routes.size() > 1 ? 28.0f : 20.0f);
        const Rect rr(rx - rw, y - 3.0f, rw, 28.0f);
        const float hr = ui.tween(fnv64("det.rt"), ui.hovered(rr) ? 1.0f : 0.0f, 0.14f);
        ui.fill_rect(rr, mix_color(th.fill, th.fill_hover, hr).scaled_alpha(t_eps), 14.0f);
        ui.draw_text(rname, Rect(rr.x + 10.0f, rr.y, rw - (v.routes.size() > 1 ? 22.0f : 20.0f), rr.h),
                     mix_color(th.label2, th.label, hr).scaled_alpha(t_eps), Style().font(12.0f).weight(500).middle());
        if (v.routes.size() > 1) {
            ui.system_icon(SystemIcon::ChevronDown, Rect(rr.right() - 17.0f, rr.cy() - 5.5f, 11.0f, 11.0f),
                           th.label3.scaled_alpha(t_eps));
            if (tap(ui, rr)) {
                app.detail_route = (r_idx + 1) % int(v.routes.size());
                st.ep_range = 0;
                ui.request_animation_frame();
            }
        }
    }

    y += 38.0f;

    if (app.detail_loading) {
        const float skeleton_gap = narrow ? 8.0f : 9.0f;
        const float bw = std::floor((cw - skeleton_gap * float(ep_cols - 1)) / float(ep_cols));
        const float skeleton_h = narrow ? 44.0f : 40.0f;
        const float pulse = 0.5f + 0.5f * std::sin(ui.time() * 3.0f);
        for (int i = 0; i < ep_cols; ++i) {
            ui.fill_rect(Rect(area.x + pad_x + float(i) * (bw + skeleton_gap), y, bw, skeleton_h),
                         th.fill.scaled_alpha((0.6f + 0.4f * pulse) * t_eps), 7.0f);
        }
        ui.request_animation_frame();
        return;
    }

    if (!rt || ep_total == 0) {
        ui.draw_text(app.play_note.empty() ? "暂无可播集数" : app.play_note,
                     Rect(area.x + pad_x, y, cw, 32.0f), th.label3.scaled_alpha(t_eps),
                     Style().font(13.5f).weight(400).middle());
        return;
    }

    const float gap = narrow ? 8.0f : 9.0f;
    const float ep_button_h = narrow ? 44.0f : 40.0f;
    const float bw = std::floor((cw - gap * float(ep_cols - 1)) / float(ep_cols));
    for (int k = 0; k < show_cnt; ++k) {
        const int idx = st.detail_reverse_eps ? (show_end - 1 - k) : (show_start + k);
        const Episode& ep = rt->eps[size_t(idx)];
        const int row = k / ep_cols, col = k % ep_cols;
        const Rect eb(area.x + pad_x + float(col) * (bw + gap),
                      y + float(row) * (ep_button_h + gap), bw, ep_button_h);
        const bool is_cur = (idx == watched_idx);
        const bool is_watched = (watched_idx >= 0 && idx < watched_idx);
        const bool hov = ui.hovered(eb);
        const float ht = ui.tween(fnv64("ep." + std::to_string(idx)), hov ? 1.0f : 0.0f, 0.16f);
        {
            PressScope ps(ui, eb, fnv64("ep.p." + std::to_string(idx)), hov && ui.input().down[0], 0.94f);
            if (is_cur) {
                ui.fill_rect(eb, c_primary_bg(th).scaled_alpha(t_eps), 7.0f);
            } else {
                ui.fill_rect(eb, mix_color(th.fill, th.fill_hover, ht).scaled_alpha(t_eps), 7.0f);
                ui.stroke_rect(eb, mix_color(th.separator, c_gold(th).with_alpha(90), ht).scaled_alpha(t_eps), 7.0f, 1.0f);
            }
            if (is_watched) {
                ui.fill_rect(Rect(eb.x + 14.0f, eb.bottom() - 5.0f, std::max(8.0f, eb.w - 28.0f), 2.0f),
                             c_gold(th).with_alpha(uint8_t(175.0f * t_eps)), 1.0f);
            }
            ui.draw_text(elide(ui, ep.name, eb.w - 12.0f, 13.0f, is_cur ? 600 : 500), eb,
                         (is_cur ? c_primary_fg(th) : mix_color(th.label2, th.label, ht)).scaled_alpha(t_eps),
                         Style().font(13.0f).weight(is_cur ? 600 : 500).center().middle());
        }
        if (tap(ui, eb)) {
            app.play(r_idx, idx);
            ui.request_animation_frame();
        }
    }
}

// ---------------------------------------------------------------- 搜索页（滑动筛选金线 + 最佳匹配氛围卡）

bool match_search_filter(const Vod& v, int f) {
    if (f == 0) return true;
    const std::string t = v.type_name + " " + v.remarks;
    if (f == 1) return t.find("剧") != std::string::npos || v.ep_count() > 1;
    if (f == 2) return t.find("影") != std::string::npos || t.find("片") != std::string::npos;
    if (f == 3) return t.find("漫") != std::string::npos || t.find("番") != std::string::npos || t.find("动画") != std::string::npos;
    if (f == 4) return t.find("综艺") != std::string::npos;
    return true;
}

void page_search(aino::Ui& ui, App& app, const Rect& area, bool narrow, UiState& st) {
    const auto& th = ui.theme();
    const float pad_x = narrow ? 16.0f : 36.0f;
    const float cw = area.w - pad_x * 2.0f;
    const float top_pad = narrow ? 16.0f : (kTopBarH + 22.0f);

    if (ui.input().key_pressed[aino::KEY_ENTER] && !app.keyword.empty()) {
        st.search_due = -1.0f;
        app.search(app.keyword);
    }

    std::vector<const Vod*> filtered;
    for (const auto& v : app.results)
        if (match_search_filter(v, st.search_filter)) filtered.push_back(&v);

    const bool has_best = (!narrow && !filtered.empty());
    const int grid_start = has_best ? 1 : 0;
    const int grid_cnt = std::max(0, int(filtered.size()) - grid_start);
    const Grid g = grid_for(cw, narrow);
    const int rows = (grid_cnt + g.cols - 1) / g.cols;
    const float best_h = has_best ? 212.0f : 0.0f;
    const float head_h = narrow ? 96.0f : 52.0f;
    const float total_h = top_pad + head_h + (has_best ? (best_h + 24.0f) : 14.0f) +
                          std::max(240.0f, float(rows) * (g.ch + g.gap)) + 40.0f;

    const float anim = update_smooth_scroll(ui, area, total_h, st);
    float y = area.y + top_pad - anim;

    if (narrow) {
        const Rect sb(area.x + pad_x, y, cw, 38.0f);
        ui.fill_rect(sb, c_raised(th), 19.0f);
        ui.stroke_rect(sb, th.input_border, 19.0f, 1.0f);
        ui.system_icon(SystemIcon::Search, Rect(sb.x + 12.0f, sb.cy() - 7.0f, 14.0f, 14.0f), th.label3);
        Style sist = Style().font(13.5f).background(Color(0, 0, 0, 0)).hint("搜索片名");
        sist.border_color = Color(0, 0, 0, 0);
        sist.border_width = 0.0f;
        if (ui.input(&app.keyword, Rect(sb.x + 32.0f, sb.y + 4.0f, sb.w - 44.0f, 30.0f), sist)) {
            st.search_due = ui.time() + 0.35f;
        }
        y += 50.0f;
    }

    draw_serif(ui, app.keyword.empty() ? "搜索" : app.keyword,
               Rect(area.x + pad_x, y, cw * 0.5f, 34.0f), th.label, 26.0f, 600);

    // 频道筛选 Tabs：滑动放映金下划线
    static const char* kFilt[5] = {"全部", "剧集", "电影", "动漫", "综艺"};
    Rect filt_rs[5];
    float fx = area.right() - pad_x;
    for (int i = 4; i >= 0; --i) {
        const float fw = ui.text_width(kFilt[i], 13.0f, 500) + 14.0f;
        fx -= fw;
        filt_rs[i] = Rect(fx, y + 6.0f, fw, 26.0f);
        fx -= 10.0f;
    }
    const Rect& active_fr = filt_rs[std::max(0, std::min(4, st.search_filter))];
    draw_sliding_pill(ui, fnv64("sr.filt.line"),
                      Rect(active_fr.x + 4.0f, active_fr.bottom() - 2.0f, active_fr.w - 8.0f, 2.0f),
                      c_gold(th), 1.0f);
    for (int i = 0; i < 5; ++i) {
        const bool act = (st.search_filter == i);
        const float ht = ui.tween(fnv64("sr.f." + std::to_string(i)), ui.hovered(filt_rs[i]) ? 1.0f : 0.0f, 0.14f);
        ui.draw_text(kFilt[i], filt_rs[i], mix_color(th.label3, th.label, act ? 1.0f : ht * 0.8f),
                     Style().font(13.0f).weight(500).center().middle());
        if (tap(ui, filt_rs[i])) { st.search_filter = i; ui.request_animation_frame(); }
    }

    y += 50.0f;

    if (app.keyword.empty()) {
        if (!app.shelves[0].empty()) {
            draw_shelf_title(ui, "热门搜索", area.x + pad_x, y, th);
            y += 34.0f;
            float cx = area.x + pad_x;
            for (size_t i = 0; i < app.shelves[0].size() && i < 10; ++i) {
                const std::string& nm = app.shelves[0][i].name;
                const float tw = ui.text_width(nm, 13.0f, 400) + 28.0f;
                if (cx + tw > area.right() - pad_x) { cx = area.x + pad_x; y += 38.0f; }
                const Rect chip(cx, y, tw, 30.0f);
                const bool hov = ui.hovered(chip);
                const float ht = ui.tween(fnv64("sr.hot." + std::to_string(i)), hov ? 1.0f : 0.0f, 0.16f);
                {
                    PressScope ps(ui, chip, fnv64("sr.hot.p." + std::to_string(i)), hov && ui.input().down[0], 0.95f);
                    ui.fill_rect(chip, mix_color(th.fill, th.fill_hover, ht), 15.0f);
                    ui.stroke_rect(chip, mix_color(Color(0, 0, 0, 0), c_gold(th).with_alpha(90), ht), 15.0f, 1.0f);
                    ui.draw_text(nm, chip, mix_color(th.label2, th.label, ht), Style().font(13.0f).weight(400).center().middle());
                }
                if (tap(ui, chip)) { app.search(nm); ui.request_animation_frame(); }
                cx += tw + 10.0f;
            }
        }
        return;
    }

    if (app.search_busy && filtered.empty()) {
        draw_skeleton_grid(ui, Rect(area.x + pad_x, y, cw, 360.0f), g, g.cols * 2);
        return;
    }
    if (filtered.empty()) {
        ui.draw_text("未找到相关内容", Rect(area.x + pad_x, y + 40.0f, cw, 28.0f),
                     th.label3, Style().font(14.0f).weight(400).center().middle());
        return;
    }

    if (has_best) {
        const Vod& bm = *filtered[0];
        const Rect card(area.x + pad_x, y, cw, best_h);
        ui.fill_rect(card, c_surface(th), 12.0f);
        const float s = ui.dpi_scale();
        if (auto bg = app.posters.get(!bm.backdrop.empty() ? bm.backdrop : bm.pic,
                                      std::max(1, int(std::lround(card.w * s))),
                                      std::max(1, int(std::lround(card.h * s))))) {
            ui.push_clip(card);
            ui.draw_image(*bg, card);
            ui.backdrop_blur(card, 12.0f, 14.0f);
            ui.fill_rect(card, th.is_dark() ? Color(14, 16, 20, 202) : Color(255, 255, 255, 215), 12.0f);
            ui.pop_clip();
        }
        ui.stroke_rect(card, th.separator, 12.0f, 1.0f);

        const Rect pr(card.x + 22.0f, card.y + 20.0f, 114.0f, 171.0f);
        draw_image_box(ui, app, bm.pic, bm.name, pr, 8.0f, true);

        const float bx = pr.right() + 24.0f;
        const float bw = card.right() - bx - 24.0f;
        draw_serif(ui, bm.name, Rect(bx, card.y + 30.0f, bw, 32.0f), th.label, 24.0f, 600);
        std::string meta;
        if (bm.score > 0.05) { char b[16]; std::snprintf(b, sizeof b, "%.1f", bm.score); meta = b; }
        if (!bm.year.empty()) meta += (meta.empty() ? "" : " · ") + bm.year;
        if (!bm.type_name.empty()) meta += (meta.empty() ? "" : " · ") + bm.type_name;
        ui.draw_text(elide(ui, meta, bw, 13.0f, 400), Rect(bx, card.y + 68.0f, bw, 20.0f),
                     th.label2, Style().font(13.0f).weight(400).middle());

        if (btn_primary(ui, "播放", Rect(bx, card.y + 108.0f, 92.0f, 36.0f),
                        SystemIcon::Play, fnv64("bm.play"), 13.5f)) {
            start_morph(st, pr, bm.pic, bm.name, ui.time());
            app.open_detail(bm);
            ui.request_animation_frame();
        }
        if (btn_glass(ui, "详情", Rect(bx + 102.0f, card.y + 108.0f, 74.0f, 36.0f),
                      SystemIcon::Count, fnv64("bm.det"), 13.5f)) {
            start_morph(st, pr, bm.pic, bm.name, ui.time());
            app.open_detail(bm);
            ui.request_animation_frame();
        }
        y += best_h + 24.0f;
    }

    for (int i = grid_start; i < int(filtered.size()); ++i) {
        const int idx = i - grid_start;
        const int r = idx / g.cols, c = idx % g.cols;
        const float cx = area.x + pad_x + float(c) * (g.cw + g.gap);
        const float cy = y + float(r) * (g.ch + g.gap);
        if (cy + g.ch < area.y - 40.0f || cy > area.bottom() + 40.0f) continue;
        const Vod& item = *filtered[size_t(i)];
        Rect card_p;
        const int act = draw_poster_card(ui, app, item, Rect(cx, cy, g.cw, g.ch), g,
                                         fnv64("sr." + item.src + "." + item.id), &card_p);
        if (act != 0) {
            start_morph(st, card_p, item.pic, item.name, ui.time());
            app.open_detail(item);
        }
    }
}

// ---------------------------------------------------------------- 我的（滑动收藏/历史胶囊 + 顺滑列表悬停）

void page_library(aino::Ui& ui, App& app, const Rect& area, bool narrow, UiState& st) {
    const auto& th = ui.theme();
    const float pad_x = narrow ? 16.0f : 36.0f;
    const float cw = area.w - pad_x * 2.0f;
    const float top_pad = narrow ? 16.0f : (kTopBarH + 22.0f);

    const Grid g = grid_for(cw, narrow);
    const int n_fav = int(app.favs.size());
    const int n_hist = int(app.hist.size());
    const float list_h = (st.lib_tab == 0)
                             ? std::max(240.0f, float((n_fav + g.cols - 1) / g.cols) * (g.ch + g.gap))
                             : std::max(240.0f, float(n_hist) * 76.0f);
    const float total_h = top_pad + 56.0f + list_h + 40.0f;

    const float anim = update_smooth_scroll(ui, area, total_h, st);
    float y = area.y + top_pad - anim;
    draw_serif(ui, "我的", Rect(area.x + pad_x, y, 80.0f, 32.0f), th.label, 25.0f, 600);

    static const char* kTabs[2] = {"收藏", "历史"};
    const float lib_tab_w = narrow ? 58.0f : 68.0f;
    const float lib_tab_1 = narrow ? 70.0f : 76.0f;
    const float lib_tab_2 = narrow ? 136.0f : 152.0f;
    Rect tab_rs[2] = {Rect(area.x + pad_x + lib_tab_1, y + 3.0f, lib_tab_w, 28.0f),
                      Rect(area.x + pad_x + lib_tab_2, y + 3.0f, lib_tab_w, 28.0f)};
    draw_sliding_pill(ui, fnv64("lib.tab.pill"), tab_rs[st.lib_tab == 0 ? 0 : 1], th.fill_hover, 14.0f);
    for (int t = 0; t < 2; ++t) {
        const bool act = (st.lib_tab == t);
        const float ht = ui.tween(fnv64("lib.t." + std::to_string(t)), ui.hovered(tab_rs[t]) ? 1.0f : 0.0f, 0.14f);
        ui.draw_text(kTabs[t], tab_rs[t], mix_color(th.label3, th.label, act ? 1.0f : ht * 0.8f),
                     Style().font(13.0f).weight(500).center().middle());
        if (tap(ui, tab_rs[t])) { st.lib_tab = t; ui.request_animation_frame(); }
    }
    const Rect settings(area.right() - pad_x - 74.0f, y, 74.0f, 34.0f);
    if (btn_glass(ui, "设置", settings, SystemIcon::Settings, fnv64("library.settings"), 12.0f)) {
        app.go(Page::Settings);
        st.reset_scroll = true;
        ui.request_animation_frame();
    }
    y += 52.0f;

    if (st.lib_tab == 0) {
        if (app.favs.empty()) {
            ui.draw_text("暂无收藏", Rect(area.x + pad_x, y + 40.0f, cw, 28.0f),
                         th.label3, Style().font(14.0f).weight(400).center().middle());
            return;
        }
        for (int i = 0; i < n_fav; ++i) {
            const Fav& f = app.favs[size_t(i)];
            Vod v; v.name = f.name; v.pic = f.pic; v.src = f.src; v.id = f.id; v.year = f.year; v.remarks = f.remarks;
            const int r = i / g.cols, c = i % g.cols;
            const float cx = area.x + pad_x + float(c) * (g.cw + g.gap);
            const float cy = y + float(r) * (g.ch + g.gap);
            Rect card_p;
            const int act = draw_poster_card(ui, app, v, Rect(cx, cy, g.cw, g.ch), g,
                                             fnv64("fav." + f.src + "." + f.id), &card_p);
            if (act != 0) {
                start_morph(st, card_p, v.pic, v.name, ui.time());
                app.open_detail(v);
            }
        }
        return;
    }

    if (app.hist.empty()) {
        ui.draw_text("暂无历史", Rect(area.x + pad_x, y + 40.0f, cw, 28.0f),
                     th.label3, Style().font(14.0f).weight(400).center().middle());
        return;
    }
    for (int i = 0; i < n_hist; ++i) {
        const Hist& h = app.hist[size_t(i)];
        const Rect row(area.x + pad_x, y + float(i) * 76.0f, cw, 66.0f);
        const float hr = ui.tween(fnv64("hist.row." + std::to_string(i)), ui.hovered(row) ? 1.0f : 0.0f, 0.16f);
        ui.fill_rect(row, mix_color(c_surface(th), c_raised(th), hr), 10.0f);
        ui.stroke_rect(row, mix_color(th.separator, c_gold(th).with_alpha(70), hr), 10.0f, 1.0f);

        const Rect thumb(row.x + 10.0f, row.y + 8.0f, 34.0f, 50.0f);
        draw_image_box(ui, app, h.pic, h.name, thumb, 5.0f, false);
        ui.draw_text(elide(ui, h.name, row.w - 200.0f, 14.0f, 500),
                     Rect(row.x + 56.0f, row.y + 12.0f, row.w - 200.0f, 20.0f),
                     th.label, Style().font(14.0f).weight(500).middle());
        ui.draw_text(h.ep.empty() ? "继续观看" : h.ep,
                     Rect(row.x + 56.0f, row.y + 36.0f, row.w - 200.0f, 18.0f),
                     th.label3, Style().font(12.0f).weight(400).middle());

        const Rect del(row.right() - 42.0f, row.cy() - 15.0f, 30.0f, 30.0f);
        const Rect play_r(del.x - 76.0f, row.cy() - 15.0f, 68.0f, 30.0f);
        if (btn_glass(ui, "续播", play_r, SystemIcon::Play, fnv64("hist.p." + std::to_string(i)), 12.0f)) {
            if (!h.url.empty()) app.play_url_direct(h.url, h.name + " " + h.ep);
            else {
                start_morph(st, thumb, h.pic, h.name, ui.time());
                Vod v; v.src = h.src; v.id = h.id; v.name = h.name; v.pic = h.pic; app.open_detail(v);
            }
            ui.request_animation_frame();
        }
        const float hd = ui.tween(fnv64("hist.del." + std::to_string(i)), ui.hovered(del) ? 1.0f : 0.0f, 0.14f);
        if (hd > 0.02f) ui.fill_circle(del.cx(), del.cy(), 14.0f, th.red.with_alpha(uint8_t(32.0f * hd)));
        ui.system_icon(SystemIcon::Trash, Rect(del.cx() - 7.0f, del.cy() - 7.0f, 14.0f, 14.0f),
                       mix_color(th.label3, th.red, hd));
        if (tap(ui, del)) {
            app.remove_hist(i);
            ui.request_animation_frame();
            break;
        }
    }
}

// ---------------------------------------------------------------- 设置页（滑动深浅胶囊 + 滑动倍速金胶囊）

void page_settings(aino::Ui& ui, App& app, const Rect& area, bool narrow, UiState& st) {
    const auto& th = ui.theme();
    const float pad_x = narrow ? 16.0f : 36.0f;
    const float max_w = std::min(760.0f, area.w - pad_x * 2.0f);
    const float x0 = area.x + std::max(pad_x, (area.w - max_w) * 0.5f);
    const float top_pad = narrow ? 16.0f : (kTopBarH + 22.0f);

    const float src_rows_h = float(app.sources.size()) * 44.0f + 92.0f;
    const float total_h = top_pad + 46.0f + 330.0f + 104.0f + src_rows_h + 60.0f;

    const float anim = update_smooth_scroll(ui, area, total_h, st);
    float y = area.y + top_pad - anim;
    draw_serif(ui, "设置", Rect(x0, y, 120.0f, 32.0f), th.label, 25.0f, 600);
    y += 48.0f;

    const Rect card1(x0, y, max_w, 266.0f);
    ui.fill_rect(card1, c_surface(th), 12.0f);
    ui.stroke_rect(card1, th.separator, 12.0f, 1.0f);

    auto row_y = [&](int idx) { return card1.y + 10.0f + float(idx) * 50.0f; };
    auto row_sep = [&](int idx) {
        ui.draw_line(card1.x + 18.0f, row_y(idx) + 49.0f, card1.right() - 18.0f, row_y(idx) + 49.0f, th.separator, 1.0f);
    };

    // 外观深浅（共享滑动胶囊 + 全屏柔和主题过渡幕布）
    {
        const float ry = row_y(0);
        ui.draw_text("外观", Rect(card1.x + 18.0f, ry, 140.0f, 48.0f), th.label, Style().font(14.0f).weight(500).middle());
        static const char* kTh[2] = {"浅色", "深色"};
        const Rect r1(card1.right() - 18.0f - 60.0f, ry + 10.0f, 60.0f, 28.0f);
        const Rect r0(r1.x - 68.0f, ry + 10.0f, 60.0f, 28.0f);
        const Rect th_rs[2] = {r0, r1};
        ui.fill_rect(r0, th.fill, 14.0f);
        ui.fill_rect(r1, th.fill, 14.0f);
        draw_sliding_pill(ui, fnv64("set.theme.pill"), th_rs[app.theme_mode == 1 ? 1 : 0], c_primary_bg(th), 14.0f);
        for (int i = 0; i < 2; ++i) {
            const bool act = (app.theme_mode == i);
            ui.draw_text(kTh[i], th_rs[i], act ? c_primary_fg(th) : th.label2,
                         Style().font(12.5f).weight(500).center().middle());
            if (tap(ui, th_rs[i]) && app.theme_mode != i) {
                st.theme_fade_from = th.window_bg;
                st.theme_fade_t = ui.time();
                app.theme_mode = i;
                app.save_config();
                ui.request_animation_frame();
            }
        }
        row_sep(0);
    }

    // M3U8 切片过滤
    {
        const float ry = row_y(1);
        ui.draw_text("贴片广告过滤", Rect(card1.x + 18.0f, ry, 200.0f, 48.0f), th.label, Style().font(14.0f).weight(500).middle());
        bool v = app.ad_filter;
        if (ui.toggle(&v, Rect(card1.right() - 60.0f, ry + 13.0f, 42.0f, 22.0f), Style())) {
            app.ad_filter = v;
            set_ad_filter_enabled(v);
            app.save_config();
            ui.request_animation_frame();
        }
        row_sep(1);
    }

    // 隐藏解说/预告
    {
        const float ry = row_y(2);
        ui.draw_text("隐藏解说与预告", Rect(card1.x + 18.0f, ry, 200.0f, 48.0f), th.label, Style().font(14.0f).weight(500).middle());
        bool v = app.hide_commentary;
        if (ui.toggle(&v, Rect(card1.right() - 60.0f, ry + 13.0f, 42.0f, 22.0f), Style())) {
            app.hide_commentary = v;
            set_hide_commentary(v);
            app.save_config();
            ui.request_animation_frame();
        }
        row_sep(2);
    }

    // 默认倍速（滑动软金胶囊）
    {
        const float ry = row_y(3);
        ui.draw_text("播放倍速", Rect(card1.x + 18.0f, ry, 140.0f, 48.0f), th.label, Style().font(14.0f).weight(500).middle());
        static const float kSpds[4] = {1.0f, 1.25f, 1.5f, 2.0f};
        static const char* kSpdL[4] = {"1.0x", "1.25x", "1.5x", "2.0x"};
        Rect spd_rs[4];
        float bx = card1.right() - 18.0f;
        int cur_sp = 0;
        for (int i = 3; i >= 0; --i) {
            bx -= 54.0f;
            spd_rs[i] = Rect(bx, ry + 10.0f, 54.0f, 28.0f);
            ui.fill_rect(spd_rs[i], th.fill, 14.0f);
            if (std::fabs(app.play_speed - kSpds[i]) < 0.05f) cur_sp = i;
            bx -= 6.0f;
        }
        draw_sliding_pill(ui, fnv64("set.spd.pill"), spd_rs[cur_sp], c_gold_soft(th), 14.0f);
        for (int i = 0; i < 4; ++i) {
            const bool act = (i == cur_sp);
            const float ht = ui.tween(fnv64("set.sp." + std::to_string(i)), ui.hovered(spd_rs[i]) ? 1.0f : 0.0f, 0.14f);
            ui.draw_text(kSpdL[i], spd_rs[i], act ? c_gold(th) : mix_color(th.label2, th.label, ht),
                         Style().font(12.0f).weight(500).center().middle());
            if (tap(ui, spd_rs[i])) {
                app.play_speed = kSpds[i];
                set_playback_speed(app.play_speed);
                app.save_config();
                ui.request_animation_frame();
            }
        }
        row_sep(3);
    }

    // 外部播放器路径
    {
        const float ry = row_y(4);
        ui.draw_text("外部播放器", Rect(card1.x + 18.0f, ry, 100.0f, 48.0f), th.label, Style().font(14.0f).weight(500).middle());
        const Rect inp(card1.x + 122.0f, ry + 9.0f, card1.w - 140.0f, 30.0f);
        if (ui.input(&app.player_path, inp,
                     Style().font(12.5f).hint(app.detected_player.empty() ? "自动探测 PotPlayer / VLC / mpv"
                                                                          : ("自动 · " + app.detected_player)))) {
            app.refresh_detected_player();
            app.save_config();
        }
    }

    y += card1.h + 26.0f;

    const Rect updates(x0, y, max_w, 78.0f);
    ui.fill_rect(updates, c_surface(th), 12.0f);
    ui.stroke_rect(updates, th.separator, 12.0f, 1.0f);
    ui.draw_text("聚影 v" JY_VERSION, Rect(updates.x + 18.0f, y + 12.0f, max_w - 158.0f, 22.0f),
                 th.label, Style().font(14.0f).weight(500).middle());
    const std::string update_status = app.update_note.empty() ? "检查新版本与下载更新" : app.update_note;
    ui.draw_text(elide(ui, update_status, max_w - 158.0f, 11.5f, 400),
                 Rect(updates.x + 18.0f, y + 40.0f, max_w - 158.0f, 20.0f),
                 th.label3, Style().font(11.5f).weight(400).middle());
    const Rect check_update(updates.right() - 124.0f, y + 21.0f, 106.0f, 36.0f);
    if (btn_primary(ui, app.update_busy ? "检查中…" : "检查更新", check_update,
                    SystemIcon::Count, fnv64("set.update"), 12.5f) && !app.update_busy) {
        app.check_update();
        ui.request_animation_frame();
    }
    y += updates.h + 26.0f;

    // ---- 2) 片源管理 ----
    draw_shelf_title(ui, "片源", x0, y, th);
    const Rect b_chk(x0 + max_w - 64.0f, y - 3.0f, 64.0f, 28.0f);
    const Rect b_rst(b_chk.x - 86.0f, y - 3.0f, 78.0f, 28.0f);
    const Rect b_catalog(b_rst.x - 68.0f, y - 3.0f, 60.0f, 28.0f);
    const float hc = ui.tween(fnv64("set.chk"), ui.hovered(b_chk) ? 1.0f : 0.0f, 0.14f);
    const float hr = ui.tween(fnv64("set.rst"), ui.hovered(b_rst) ? 1.0f : 0.0f, 0.14f);
    const float hcat = ui.tween(fnv64("set.catalog"), ui.hovered(b_catalog) ? 1.0f : 0.0f, 0.14f);
    ui.fill_rect(b_chk, mix_color(th.fill, th.fill_hover, hc), 14.0f);
    ui.draw_text("测速", b_chk, mix_color(th.label2, th.label, hc), Style().font(12.0f).weight(500).center().middle());
    if (tap(ui, b_chk)) { app.check_sources(true); ui.request_animation_frame(); }
    ui.fill_rect(b_rst, mix_color(th.fill, th.fill_hover, hr), 14.0f);
    ui.draw_text("重新导入", b_rst, mix_color(th.label2, th.label, hr), Style().font(12.0f).weight(500).center().middle());
    if (tap(ui, b_rst)) { app.reset_curated_sources(); ui.request_animation_frame(); }
    ui.fill_rect(b_catalog, mix_color(th.fill, th.fill_hover, hcat), 14.0f);
    ui.draw_text(app.feed_busy ? "检测中" : "在线源", b_catalog, mix_color(th.label2, th.label, hcat),
                 Style().font(11.5f).weight(500).center().middle());
    if (tap(ui, b_catalog) && !app.feed_busy) {
        app.update_source_catalog(true);
        ui.request_animation_frame();
    }

    y += 36.0f;
    const Rect card2(x0, y, max_w, float(app.sources.size()) * 44.0f + 56.0f);
    ui.fill_rect(card2, c_surface(th), 12.0f);
    ui.stroke_rect(card2, th.separator, 12.0f, 1.0f);

    for (size_t i = 0; i < app.sources.size(); ++i) {
        Source& s = app.sources[i];
        const float ry = card2.y + 6.0f + float(i) * 44.0f;
        const Rect sr(card2.x + 8.0f, ry + 2.0f, card2.w - 16.0f, 40.0f);
        const float hs = ui.tween(fnv64("src.r." + s.key), ui.hovered(sr) ? 1.0f : 0.0f, 0.14f);
        if (hs > 0.02f) ui.fill_rect(sr, th.fill.scaled_alpha(hs), 8.0f);
        const Color dot = s.alive ? th.green : (s.latency_ms == -1 ? th.label4 : th.red);
        ui.fill_circle(card2.x + 22.0f, ry + 22.0f, 3.5f, dot);
        ui.draw_text(s.name, Rect(card2.x + 34.0f, ry, 180.0f, 44.0f), th.label, Style().font(13.5f).weight(500).middle());
        if (s.latency_ms > 0) {
            ui.draw_text(std::to_string(s.latency_ms) + " ms",
                         Rect(card2.right() - 142.0f, ry, 72.0f, 44.0f), th.label3,
                         Style().font(12.0f).weight(400).right().middle());
        }
        bool en = s.enabled;
        if (ui.toggle(&en, Rect(card2.right() - 58.0f, ry + 11.0f, 40.0f, 22.0f), Style())) {
            s.enabled = en;
            app.save_config();
            ui.request_animation_frame();
        }
        ui.draw_line(card2.x + 18.0f, ry + 43.5f, card2.right() - 18.0f, ry + 43.5f, th.separator, 1.0f);
    }

    const float add_y = card2.bottom() - 42.0f;
    ui.input(&st.new_name, Rect(card2.x + 16.0f, add_y, 120.0f, 30.0f), Style().font(12.5f).hint("名称"));
    ui.input(&st.new_api, Rect(card2.x + 144.0f, add_y, card2.w - 236.0f, 30.0f), Style().font(12.5f).hint("https://.../api.php/provide/vod"));
    const Rect add_b(card2.right() - 82.0f, add_y, 66.0f, 30.0f);
    if (btn_primary(ui, "添加", add_b, SystemIcon::Count, fnv64("set.add"), 12.5f) &&
        !trim(st.new_name).empty() && !trim(st.new_api).empty()) {
        if (is_adult_source(st.new_name, st.new_api)) {
            app.toast_now("该片源不符合规范");
        } else {
            Source ns;
            ns.key = "u" + std::to_string(std::time(nullptr));
            ns.name = trim(st.new_name);
            ns.api = trim(st.new_api);
            app.sources.insert(app.sources.begin(), std::move(ns));
            st.new_name.clear();
            st.new_api.clear();
            app.save_config();
            app.check_sources(true);
        }
        ui.request_animation_frame();
    }
}

// ---------------------------------------------------------------- 窄屏底栏（滑动金线指示器）+ 滑入 Toast

void draw_mobile_tabbar(aino::Ui& ui, App& app, const Rect& bar, UiState& st) {
    const auto& th = ui.theme();
    ui.backdrop_blur(bar, 0.0f, 18.0f);
    ui.fill_rect(bar, th.is_dark() ? Color(14, 16, 20, 228) : Color(255, 255, 255, 236), 0.0f);
    ui.draw_line(bar.x, bar.y, bar.right(), bar.y, th.separator, 1.0f);

    struct Tab { const char* label; SystemIcon icon; Page page; int ch; };
    static const Tab kTabs[4] = {
        {"首页", SystemIcon::Card, Page::Home, 0},
        {"电影", SystemIcon::Card, Page::Home, 2},
        {"搜索", SystemIcon::Search, Page::Search, -1},
        {"我的", SystemIcon::Star, Page::Library, -1},
    };
    const float tw = bar.w / 4.0f;
    int act_i = 0;
    for (int i = 0; i < 4; ++i) {
        if (kTabs[i].page == app.page && (kTabs[i].ch < 0 || app.channel == kTabs[i].ch)) act_i = i;
    }
    draw_sliding_pill(ui, fnv64("mob.tab.ind"),
                      Rect(bar.x + float(act_i) * tw + tw * 0.5f - 14.0f, bar.y + 1.0f, 28.0f, 2.5f),
                      c_gold(th), 1.5f);

    for (int i = 0; i < 4; ++i) {
        const Rect r(bar.x + float(i) * tw, bar.y, tw, bar.h);
        const bool act = (i == act_i);
        const Color c = act ? c_gold(th) : th.label3;
        ui.system_icon(kTabs[i].icon, Rect(r.cx() - 9.0f, r.y + 9.0f, 18.0f, 18.0f), c);
        ui.draw_text(kTabs[i].label, Rect(r.x, r.y + 32.0f, r.w, 16.0f), c,
                     Style().font(11.0f).weight(act ? 600 : 400).center().middle());
        if (tap(ui, r)) {
            if (app.page != kTabs[i].page) app.go(kTabs[i].page);
            if (kTabs[i].ch >= 0) {
                st.page_dir = (kTabs[i].ch > app.channel) ? 1 : -1;
                app.channel = kTabs[i].ch;
                if (kTabs[i].ch == 3) app.load_anime_calendar(false);
            }
            st.reset_scroll = true;
            ui.request_animation_frame();
        }
    }
}

void draw_toast(aino::Ui& ui, App& app, const Rect& screen, UiState& st) {
    if (app.toast.empty()) return;
    if (st.last_toast != app.toast) {
        st.last_toast = app.toast;
        st.toast_enter_t = ui.time();
    }
    const float remain = app.toast_until - ui.time();
    if (remain <= 0.0f) return;

    const float enter_k = clamp01((ui.time() - st.toast_enter_t) / 0.24f);
    const float enter_e = aino::easing::out_quint(enter_k);
    const float exit_e = clamp01(remain / 0.30f);
    const float alpha = enter_e * exit_e;
    const float dy = (1.0f - enter_e) * 16.0f + (1.0f - exit_e) * 8.0f;

    const auto& th = ui.theme();
    const float tw = std::min(screen.w - 48.0f, ui.text_width(app.toast, 13.0f, 500) + 34.0f);
    const Rect pill(screen.cx() - tw * 0.5f, screen.bottom() - 62.0f + dy, tw, 36.0f);
    ui.drop_shadow(pill, 18.0f, 16.0f, Color(0, 0, 0, uint8_t(120.0f * alpha)), 5.0f);
    ui.fill_rect(pill, (th.is_dark() ? Color::hex(0x22262E) : Color::hex(0x121418)).with_alpha(uint8_t(242.0f * alpha)), 18.0f);
    ui.stroke_rect(pill, th.separator.with_alpha(uint8_t(50.0f * alpha)), 18.0f, 1.0f);
    ui.draw_text(elide(ui, app.toast, tw - 24.0f, 13.0f, 500), pill,
                 Color::hex(0xF2F4F7).with_alpha(uint8_t(255.0f * alpha)),
                 Style().font(13.0f).weight(500).center().middle());
    ui.request_animation_frame();
}

}  // namespace

// ---------------------------------------------------------------- 主入口（全链路方向转场 + 主题柔和溶解）

void draw_app(aino::Ui& ui, App& app, aino::Window& win, UiState& st) {
    const auto t_frame0 = std::chrono::steady_clock::now();
    std::lock_guard<std::recursive_mutex> lk(app.mu);
    app.set_clock(ui.time());

    if (st.applied_theme != app.theme_mode) {
        st.applied_theme = app.theme_mode;
        win.set_theme(app.theme_mode == 1 ? make_projection_dark() : make_projection_light());
    }

    if (st.last_page != app.page || st.last_channel != app.channel) {
        if (st.last_page != app.page) st.page_dir = 0;
        st.last_page = app.page;
        st.last_channel = app.channel;
        st.page_enter_t = ui.time();
    }

    if (st.search_due > 0.0f && ui.time() >= st.search_due) {
        st.search_due = -1.0f;
        app.search(app.keyword);
    }

    // 滚动视图键
    {
        std::string vk;
        switch (app.page) {
            case Page::Home: vk = "h|" + std::to_string(app.channel) + "|" + std::to_string(app.anime_day); break;
            case Page::Search: vk = "s|" + app.keyword; break;
            case Page::Detail: vk = "d|" + app.cur.name; break;
            case Page::Library: vk = "l|" + std::to_string(st.lib_tab); break;
            default: vk = "cfg"; break;
        }
        if (vk != st.view_key) {
            const bool same_kind = !st.view_key.empty() && st.view_key[0] == vk[0];
            if (same_kind) st.restore_to = 0.0f;
            else {
                const auto it = st.scroll_mem.find(vk);
                st.restore_to = (it == st.scroll_mem.end()) ? 0.0f : it->second;
            }
            st.view_key = vk;
            st.anim_key.clear();
        }
        if (st.reset_scroll) {
            st.restore_to = 0.0f;
            st.reset_scroll = false;
        }
    }

    const auto& th = ui.theme();
    const float w = ui.width();
    const float h = ui.height();
    const bool narrow = w < kNarrow;
    ui.clear(th.window_bg);

    if (ui.input().key_pressed[aino::KEY_ESC] && app.page != Page::Home) {
        if (app.page == Page::Detail) start_reverse_morph(st, app, ui.time());
        app.back();
        ui.request_animation_frame();
    }

    // 全站一镜到底页面/频道转场（非详情页走方向平滑滑移 + 纵深微缩，详情页走共享元素海报飞行）
    const float enter_dt = ui.time() - st.page_enter_t;
    const bool use_page_xf = (app.page != Page::Detail) && (enter_dt >= 0.0f && enter_dt < 0.30f);
    float enter_k = 1.0f;
    if (use_page_xf) {
        enter_k = aino::easing::out_quint(enter_dt / 0.30f);
        Transform tf;
        if (st.page_dir != 0) {
            tf.translate = Vec2(float(st.page_dir) * (1.0f - enter_k) * 28.0f, 0.0f);
            tf.scale = 1.0f - (1.0f - enter_k) * 0.008f;
        } else if (st.morph.active && st.morph.reverse) {
            // 从详情退回时轻微拉远定焦
            tf.scale = 1.0f + (1.0f - enter_k) * 0.018f;
        } else {
            tf.translate = Vec2(0.0f, (1.0f - enter_k) * 14.0f);
            tf.scale = 1.0f - (1.0f - enter_k) * 0.012f;
        }
        tf.origin = Vec2(w * 0.5f, h * 0.45f);
        ui.push_transform(tf);
        ui.request_animation_frame();
    }

    const Rect screen(0.0f, 0.0f, w, h);
    if (narrow) {
        const bool show_tabbar = (app.page != Page::Detail);
        const float bar_h = show_tabbar ? 60.0f : 0.0f;
        const Rect body(0.0f, 0.0f, w, std::max(100.0f, h - bar_h));
        switch (app.page) {
            case Page::Home:
            case Page::Charts:
            case Page::Anime: page_home(ui, app, body, true, st); break;
            case Page::Search: page_search(ui, app, body, true, st); break;
            case Page::Detail: page_detail(ui, app, body, true, st); break;
            case Page::Library: page_library(ui, app, body, true, st); break;
            case Page::Settings: page_settings(ui, app, body, true, st); break;
        }
        if (use_page_xf) ui.pop_transform();
        if (show_tabbar) draw_mobile_tabbar(ui, app, Rect(0.0f, h - bar_h, w, bar_h), st);
    } else {
        const Rect body(0.0f, 0.0f, w, h);
        switch (app.page) {
            case Page::Home:
            case Page::Charts:
            case Page::Anime: page_home(ui, app, body, false, st); break;
            case Page::Search: page_search(ui, app, body, false, st); break;
            case Page::Detail: page_detail(ui, app, body, false, st); break;
            case Page::Library: page_library(ui, app, body, false, st); break;
            case Page::Settings: page_settings(ui, app, body, false, st); break;
        }
        if (use_page_xf) ui.pop_transform();

        // 切页极轻暗幕融合（消除突变感，只覆盖内容区不遮顶栏）
        if (use_page_xf) {
            ui.fill_rect(Rect(0.0f, kTopBarH, w, h - kTopBarH),
                         th.window_bg.with_alpha(uint8_t(76.0f * (1.0f - enter_k))), 0.0f);
        }

        // 详情返回时的微缩定焦海报残影（0.24s 平滑收尾）
        if (app.page != Page::Detail && st.morph.active && st.morph.reverse) {
            const float rdt = ui.time() - st.morph.start_t;
            if (rdt >= 0.0f && rdt < 0.24f) {
                const float rk = aino::easing::out_quint(rdt / 0.24f);
                const float sc = 1.0f - 0.16f * rk;
                const Rect& fr = st.morph.from_rect;
                const Rect gr(fr.cx() - fr.w * sc * 0.5f, fr.cy() - fr.h * sc * 0.5f + 10.0f * rk,
                              fr.w * sc, fr.h * sc);
                ui.fill_rect(gr, th.window_bg.with_alpha(uint8_t(45.0f * (1.0f - rk))), kCardRadius);
                ui.stroke_rect(gr, c_gold(th).with_alpha(uint8_t(95.0f * (1.0f - rk))), kCardRadius, 1.2f);
                ui.request_animation_frame();
            } else {
                st.morph.active = false;
            }
        }

        draw_top_bar(ui, app, Rect(0.0f, 0.0f, w, kTopBarH), st);
    }

    // 主题深浅切换柔和溶解幕布（0.24s）
    const float th_dt = ui.time() - st.theme_fade_t;
    if (th_dt >= 0.0f && th_dt < 0.24f) {
        const float tk = 1.0f - aino::easing::out_cubic(th_dt / 0.24f);
        ui.fill_rect(screen, st.theme_fade_from.with_alpha(uint8_t(175.0f * tk)), 0.0f);
        ui.request_animation_frame();
    }

    draw_toast(ui, app, screen, st);

    if (!st.view_key.empty()) {
        if (st.scroll_mem.size() > 64) st.scroll_mem.clear();
        st.scroll_mem[st.view_key] = st.last_offset;
    }

    if (std::getenv("JUYING_TIMING")) {
        const auto ms = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - t_frame0)
                            .count();
        if (FILE* f = std::fopen((data_dir() + "/timing.log").c_str(), "a")) {
            std::fprintf(f, "frame=%.2fms page=%d channel=%d scroll=%.1f wheel=%.1f mouse=%.1f,%.1f\n",
                         ms, int(app.page), app.channel, st.last_offset, ui.input().wheel,
                         ui.input().mouse.x, ui.input().mouse.y);
            std::fclose(f);
        }
    }
}

}  // namespace jy
