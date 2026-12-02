#include "app.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <ctime>
#include <fstream>
#include <sstream>
#include <thread>
#include <unordered_map>

#include "json.h"
#include "platform.h"
#include "text.h"

namespace jy {
namespace {

// 把图缩放到精确的目标像素尺寸。只做一次（下载线程里），换来绘制时的
// 1:1 贴图快路径 —— 否则每帧都要对全屏像素做双线性重采样。
void resize_bilinear(RawImage& img, int w, int h) {
    if (w <= 0 || h <= 0 || img.w <= 0 || img.h <= 0) return;
    if (img.w == w && img.h == h) return;
    std::vector<uint8_t> dst(size_t(w) * size_t(h) * 4u);
    const double sx = double(img.w) / double(w);
    const double sy = double(img.h) / double(h);
    for (int y = 0; y < h; ++y) {
        const double fy = std::max(0.0, (y + 0.5) * sy - 0.5);
        const int y0 = int(fy);
        const int y1 = std::min(img.h - 1, y0 + 1);
        const float wy = float(fy - y0);
        for (int x = 0; x < w; ++x) {
            const double fx = std::max(0.0, (x + 0.5) * sx - 0.5);
            const int x0 = int(fx);
            const int x1 = std::min(img.w - 1, x0 + 1);
            const float wx = float(fx - x0);
            const uint8_t* p00 = &img.rgba[(size_t(y0) * img.w + x0) * 4u];
            const uint8_t* p10 = &img.rgba[(size_t(y0) * img.w + x1) * 4u];
            const uint8_t* p01 = &img.rgba[(size_t(y1) * img.w + x0) * 4u];
            const uint8_t* p11 = &img.rgba[(size_t(y1) * img.w + x1) * 4u];
            uint8_t* d = &dst[(size_t(y) * w + x) * 4u];
            for (int c = 0; c < 4; ++c) {
                const float v = p00[c] * (1 - wx) * (1 - wy) + p10[c] * wx * (1 - wy) +
                                p01[c] * (1 - wx) * wy + p11[c] * wx * wy;
                d[c] = uint8_t(std::max(0.0f, std::min(255.0f, v + 0.5f)));
            }
        }
    }
    img.w = w;
    img.h = h;
    img.rgba.swap(dst);
}


// 内置源：2026-12 实测可用（苹果CMS v10 标准接口）。可在设置页自行增删。
struct Seed {
    const char* key;
    const char* name;
    const char* api;
};
// 顺序按 2026-12 实测的「直链可播率」排：前面几个是真的能放的，
// 后面几个经常 404/403，留着是为了换源时多一条路。
// 在线源清单：社区维护的每日可用性检测输出（JSON：{"updated":..,"apis":[{name,api}]}）
constexpr const char* kDefaultFeed =
    "https://raw.githubusercontent.com/WDXwang/maccms-source-checker/main/output/libretv_apis.json";
// 清单超过这个时间就自动刷一次（12 小时）
constexpr long long kFeedStaleSec = 12 * 3600;

const Seed kSeeds[] = {
    {"jy", "金鹰资源", "https://jyzyapi.com/api.php/provide/vod"},
    {"md", "魔都资源", "https://caiji.moduapi.cc/api.php/provide/vod"},
    {"hy", "虎牙资源", "https://www.huyaapi.com/api.php/provide/vod"},
    {"wj", "无尽资源", "https://api.wujinapi.com/api.php/provide/vod"},
    {"lz", "量子资源", "https://cj.lziapi.com/api.php/provide/vod"},
    {"bf", "暴风资源", "https://bfzyapi.com/api.php/provide/vod"},
    {"gs", "光速资源", "https://api.guangsuapi.com/api.php/provide/vod"},
    {"ff", "非凡资源", "https://cj.ffzyapi.com/api.php/provide/vod"},
    {"js", "极速资源", "https://jszyapi.com/api.php/provide/vod"},
    {"sb", "素博资源", "https://subocaiji.com/api.php/provide/vod"},
};

std::string jesc(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(char(c));
                }
        }
    }
    return out;
}

std::string read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::string();
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

bool write_file(const std::string& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(text.data(), std::streamsize(text.size()));
    return bool(f);
}

std::atomic<float> g_clock{0.0f};

// 取年份里的四位数字；"0"、空串、乱七八糟的一律当没有
std::string year4(const std::string& s) {
    std::string digits;
    for (char c : s) {
        if (c >= '0' && c <= '9') {
            digits.push_back(c);
        } else if (!digits.empty()) {
            break;
        }
    }
    if (digits.size() < 4) return std::string();
    const std::string y = digits.substr(0, 4);
    if (y == "0000" || y < "1900" || y > "2100") return std::string();
    return y;
}

int year_num(const std::string& y) {
    return y.empty() ? 0 : std::atoi(y.c_str());
}

}  // namespace

// ---------------------------------------------------------------- PosterCache

void PosterCache::request(const std::string& url, int px_w, int px_h) {
    const std::string key = url + "#" + std::to_string(px_w) + "x" + std::to_string(px_h);
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (map_.count(key) || pending_.count(key)) return;
        pending_[key] = true;
        ++inflight_;
    }
    std::thread([this, url, px_w, px_h, key] {
        std::vector<uint8_t> bytes;
        RawImage raw;
        std::shared_ptr<aino::Image> img;
        // 直接解码到目标像素宽：后面绘制就是 1:1，不用再缩放
        if (http_get_bytes(url, bytes, 20000) && decode_image(bytes, px_w, raw) && raw.ok()) {
            // 裁成 2:3，避免 draw_image 拉伸变形
            const double want = 2.0 / 3.0;
            int cw = raw.w, ch = raw.h;
            if (double(raw.w) / double(raw.h) > want) cw = int(raw.h * want);
            else ch = int(raw.w / want);
            if (cw > 0 && ch > 0 && (cw != raw.w || ch != raw.h)) {
                const int x0 = (raw.w - cw) / 2, y0 = (raw.h - ch) / 2;
                std::vector<uint8_t> cropped(size_t(cw) * size_t(ch) * 4u);
                for (int y = 0; y < ch; ++y) {
                    const uint8_t* src_row = raw.rgba.data() + (size_t(y + y0) * size_t(raw.w) + size_t(x0)) * 4u;
                    std::memcpy(cropped.data() + size_t(y) * size_t(cw) * 4u, src_row, size_t(cw) * 4u);
                }
                raw.w = cw;
                raw.h = ch;
                raw.rgba.swap(cropped);
            }
            // 缩放到精确的目标像素：这样 draw_image 能走 1:1 快路径
            resize_bilinear(raw, std::max(1, px_w), std::max(1, px_h));

            // 圆角做进像素里：draw_image 只吃矩形，靠 alpha 让背景透出来
            {
                const float r = std::max(6.0f, float(raw.w) * 0.045f);
                for (int y = 0; y < raw.h; ++y) {
                    for (int x = 0; x < raw.w; ++x) {
                        const float dx = std::max(0.0f, std::max(r - (x + 0.5f), (x + 0.5f) - (raw.w - r)));
                        const float dy = std::max(0.0f, std::max(r - (y + 0.5f), (y + 0.5f) - (raw.h - r)));
                        if (dx <= 0.0f || dy <= 0.0f) continue;
                        const float d = std::sqrt(dx * dx + dy * dy);
                        if (d <= r - 0.5f) continue;
                        const float cov = std::max(0.0f, std::min(1.0f, r - d + 0.5f));
                        auto& a = raw.rgba[(size_t(y) * size_t(raw.w) + size_t(x)) * 4u + 3u];
                        a = uint8_t(float(a) * cov);
                    }
                }
            }
            auto holder = std::make_shared<aino::Image>();
            holder->width = raw.w;
            holder->height = raw.h;
            holder->pixels = std::move(raw.rgba);
            if (holder->valid()) img = std::move(holder);
        }
        {
            std::lock_guard<std::mutex> lk(mu_);
            pending_.erase(key);
            --inflight_;
            if (img) {
                map_[key] = img;
                used_[key] = ++tick_;
                // 粗略 LRU：超上限就把最久没用的一半清掉
                if (int(map_.size()) > limit_) {
                    std::vector<std::pair<unsigned long long, std::string>> order;
                    order.reserve(map_.size());
                    for (const auto& kv : used_) order.emplace_back(kv.second, kv.first);
                    std::sort(order.begin(), order.end());
                    const size_t drop = order.size() / 2;
                    for (size_t i = 0; i < drop; ++i) {
                        map_.erase(order[i].second);
                        used_.erase(order[i].second);
                    }
                }
            } else {
                // 失败也占位，避免反复重试（下次进程重启再说）
                map_[key] = nullptr;
                used_[key] = ++tick_;
            }
        }
        if (waker_) waker_();
    }).detach();
}

std::shared_ptr<aino::Image> PosterCache::get(const std::string& url, int px_w, int px_h) {
    if (url.empty() || px_w <= 0 || px_h <= 0) return nullptr;
    const std::string key = url + "#" + std::to_string(px_w) + "x" + std::to_string(px_h);
    {
        std::lock_guard<std::mutex> lk(mu_);
        const auto it = map_.find(key);
        if (it != map_.end()) {
            used_[key] = ++tick_;
            return it->second;
        }
    }
    request(url, px_w, px_h);
    return nullptr;
}

void PosterCache::clear() {
    std::lock_guard<std::mutex> lk(mu_);
    map_.clear();
    used_.clear();
}

int PosterCache::count() const {
    std::lock_guard<std::mutex> lk(mu_);
    return int(map_.size());
}

// ---------------------------------------------------------------------- App

void App::boot() {
    sources.clear();
    std::string cfg = read_file(path("config.json"));
    if (!cfg.empty()) {
        JVal root;
        if (json_parse(cfg, root)) {
            theme_mode = root.i("theme", 0);
            player_path = root.s("player");
            source_idx = root.i("source_idx", 0);
            feed_url = root.s("feed");
            feed_time = static_cast<long long>(root.n("feed_time"));
            feed_count = root.i("feed_count", 0);
            if (const JVal* list = root.find("sources")) {
                for (const JVal& s : list->list()) {
                    Source src;
                    src.key = s.s("key");
                    src.name = s.s("name");
                    src.api = s.s("api");
                    src.enabled = s.i("enabled", 1) != 0;
                    if (!src.key.empty() && !src.api.empty()) sources.push_back(std::move(src));
                }
            }
        }
    }
    if (sources.empty()) {
        for (const auto& seed : kSeeds) {
            Source s;
            s.key = seed.key;
            s.name = seed.name;
            s.api = seed.api;
            sources.push_back(std::move(s));
        }
    }
    if (source_idx < 0 || source_idx >= int(sources.size())) source_idx = 0;
    if (feed_url.empty()) feed_url = kDefaultFeed;

    // 收藏 / 记录
    favs.clear();
    JVal fv;
    if (json_parse(read_file(path("favs.json")), fv)) {
        for (const JVal& v : fv.list()) {
            Fav f;
            f.name = v.s("name");
            f.pic = v.s("pic");
            f.src = v.s("src");
            f.id = v.s("id");
            f.year = v.s("year");
            f.remarks = v.s("remarks");
            if (!f.id.empty()) favs.push_back(std::move(f));
        }
    }
    hist.clear();
    JVal hv;
    if (json_parse(read_file(path("hist.json")), hv)) {
        for (const JVal& v : hv.list()) {
            Hist h;
            h.name = v.s("name");
            h.src = v.s("src");
            h.id = v.s("id");
            h.pic = v.s("pic");
            h.route = v.s("route");
            h.ep = v.s("ep");
            h.url = v.s("url");
            h.ts = static_cast<long long>(v.n("ts"));
            if (!h.id.empty()) hist.push_back(std::move(h));
        }
    }

    posters.set_waker(waker);
    posters.set_limit(80);
    check_sources(false);
    load_home(true);
    // 清单过期（或首次运行）就去拉一次；失败不影响内置源可用
    if (feed_time == 0 || static_cast<long long>(std::time(nullptr)) - feed_time > kFeedStaleSec) {
        refresh_sources_online(true);
    }
}

std::string App::path(const char* name) const {
    return data_dir() + "/" + name;
}

void App::save_config() {
    std::string text = "{\"theme\":" + std::to_string(theme_mode) + ",\"player\":\"" + jesc(player_path) +
                       "\",\"source_idx\":" + std::to_string(source_idx) + ",\"feed\":\"" + jesc(feed_url) +
                       "\",\"feed_time\":" + std::to_string(feed_time) + ",\"feed_count\":" +
                       std::to_string(feed_count) + ",\"sources\":[";
    for (size_t i = 0; i < sources.size(); ++i) {
        const Source& s = sources[i];
        if (i) text += ",";
        text += "{\"key\":\"" + jesc(s.key) + "\",\"name\":\"" + jesc(s.name) + "\",\"api\":\"" + jesc(s.api) +
                "\",\"enabled\":" + (s.enabled ? "1" : "0") + "}";
    }
    text += "]}";
    write_file(path("config.json"), text);
}

void App::save_library() {
    std::string f = "[";
    for (size_t i = 0; i < favs.size(); ++i) {
        const Fav& v = favs[i];
        if (i) f += ",";
        f += "{\"name\":\"" + jesc(v.name) + "\",\"pic\":\"" + jesc(v.pic) + "\",\"src\":\"" + jesc(v.src) +
             "\",\"id\":\"" + jesc(v.id) + "\",\"year\":\"" + jesc(v.year) + "\",\"remarks\":\"" +
             jesc(v.remarks) + "\"}";
    }
    write_file(path("favs.json"), f + "]");

    std::string h = "[";
    for (size_t i = 0; i < hist.size(); ++i) {
        const Hist& v = hist[i];
        if (i) h += ",";
        h += "{\"name\":\"" + jesc(v.name) + "\",\"src\":\"" + jesc(v.src) + "\",\"id\":\"" + jesc(v.id) +
             "\",\"pic\":\"" + jesc(v.pic) + "\",\"route\":\"" + jesc(v.route) + "\",\"ep\":\"" + jesc(v.ep) +
             "\",\"url\":\"" + jesc(v.url) + "\",\"ts\":" + std::to_string(v.ts) + "}";
    }
    write_file(path("hist.json"), h + "]");
}

void App::wake() {
    if (waker) waker();
}

void App::go(Page p) {
    std::lock_guard<std::recursive_mutex> lk(mu);
    if (p == page) return;
    stack.push_back(page);
    page = p;
    if (p == Page::Search && keyword.empty()) results.clear();
}

void App::back() {
    std::lock_guard<std::recursive_mutex> lk(mu);
    if (stack.empty()) {
        page = Page::Home;
        return;
    }
    page = stack.back();
    stack.pop_back();
}

Source* App::current_source() {
    if (sources.empty()) return nullptr;
    if (source_idx < 0 || source_idx >= int(sources.size())) source_idx = 0;
    return &sources[source_idx];
}

const Source* App::current_source() const {
    if (sources.empty()) return nullptr;
    const int i = (source_idx >= 0 && source_idx < int(sources.size())) ? source_idx : 0;
    return &sources[i];
}

std::string App::source_label(const std::string& key) const {
    for (const auto& s : sources)
        if (s.key == key) return s.name;
    return key;
}

void App::load_home(bool reset) {
    std::unique_lock<std::recursive_mutex> lk(mu);
    // 只有"加载更多"需要等上一页；切换源/分类必须能立刻打断上一次请求，
    // 否则网络慢的时候点分类完全没反应 —— 这是最容易被当成"卡死"的交互。
    if (list_loading && !reset) return;
    if (sources.empty()) return;
    if (!sources[source_idx].enabled) {
        for (size_t i = 0; i < sources.size(); ++i) {
            if (sources[i].enabled) { source_idx = int(i); break; }
        }
    }
    const Source s = sources[source_idx];
    const int cat = category;
    const int pg = reset ? 1 : list_page + 1;
    if (!reset && list_pages > 0 && pg > list_pages) return;
    list_loading = true;
    if (reset) status = "正在从 " + s.name + " 取数据…";
    const int gen = ++list_gen_;
    lk.unlock();
    wake();

    std::thread([this, s, cat, pg, gen, reset] {
        VodPage p = api_list(s, cat, pg);
        {
            std::lock_guard<std::recursive_mutex> g(mu);
            if (gen != list_gen_) return;
            list_loading = false;
            if (!p.ok) {
                status = s.name + " · " + (p.err.empty() ? "无返回" : p.err);
                if (reset) items.clear();
                return;
            }
            if (reset) items.clear();
            const size_t before = items.size();
            items.insert(items.end(), p.items.begin(), p.items.end());
            // 同一源内按 id 去重（翻页边界常见重复）
            if (before > 0 && items.size() > before) {
                std::vector<Vod> uniq;
                std::unordered_map<std::string, bool> seen;
                for (auto& v : items) {
                    const std::string k = v.src + "/" + v.id;
                    if (seen.count(k)) continue;
                    seen[k] = true;
                    uniq.push_back(std::move(v));
                }
                items.swap(uniq);
            }
            list_page = pg;
            list_pages = p.pages > 0 ? p.pages : 1;
            status = s.name + " · " + std::to_string(items.size()) + " 条已载入 · 共 " +
                     std::to_string(p.total) + " 条 / " + std::to_string(list_pages) + " 页";
        }
        wake();
    }).detach();
}

void App::load_more() {
    load_home(false);
}

void App::search(const std::string& kw) {
    std::unique_lock<std::recursive_mutex> lk(mu);
    keyword = trim(kw);
    if (search_busy && keyword == search_active_) return;
    if (keyword.empty()) {
        results.clear();
        search_note.clear();
        search_busy = false;
        return;
    }
    std::vector<Source> use;
    for (const auto& s : sources)
        if (s.enabled) use.push_back(s);
    if (use.empty()) {
        status = "没有启用的源";
        return;
    }
    const int gen = ++search_gen_;
    const std::string word = keyword;
    search_active_ = word;
    results.clear();
    search_busy = true;
    search_done = 0;
    search_total = int(use.size());
    search_note = "正在 " + std::to_string(use.size()) + " 个源里搜「" + word + "」…";
    lk.unlock();
    wake();

    for (const Source& s : use) {
        std::thread([this, s, gen, word] {
            VodPage p = api_search(s, word, 1);
            bool last = false;
            {
                std::lock_guard<std::recursive_mutex> g(mu);
                if (gen != search_gen_) return;
                if (p.ok) results.insert(results.end(), p.items.begin(), p.items.end());
                ++search_done;
                last = search_done >= search_total;
            }
            if (last) {
                std::lock_guard<std::recursive_mutex> g(mu);
                if (gen != search_gen_) return;
                // 合并去重：先按片名归组，组内再按年份分桶（差 1 年以内算同一部，
                // 没有年份的条目并进最近的那桶 —— 采集站的年份字段经常是 0 或空）
                std::vector<Vod> merged;
                std::vector<std::string> merged_year;
                std::unordered_map<std::string, std::vector<int>> groups;
                for (auto& v : results) {
                    const std::string norm = name_key(v.name);
                    const std::string y4 = year4(v.year);
                    int hit = -1;
                    for (int idx : groups[norm]) {
                        const std::string& ry = merged_year[size_t(idx)];
                        if (y4.empty() || ry.empty() || y4 == ry) {
                            hit = idx;
                            break;
                        }
                        if (std::abs(year_num(y4) - year_num(ry)) <= 1) {
                            hit = idx;
                            break;
                        }
                    }
                    if (hit < 0) {
                        merged.push_back(v);
                        merged_year.push_back(y4);
                        groups[norm].push_back(int(merged.size()) - 1);
                        continue;
                    }
                    Vod& t = merged[size_t(hit)];
                    t.alt_sources += 1;
                    if (t.pic.empty() && !v.pic.empty()) t.pic = v.pic;
                    if (t.remarks.empty()) t.remarks = v.remarks;
                    if (v.score > t.score) t.score = v.score;
                    if (t.content.size() < v.content.size()) t.content = v.content;
                    if (merged_year[size_t(hit)].empty() && !y4.empty()) {
                        merged_year[size_t(hit)] = y4;
                        if (t.year.empty() || t.year == "0") t.year = v.year;
                    }
                }
                const std::string key = name_key(keyword);
                std::stable_sort(merged.begin(), merged.end(), [&](const Vod& a, const Vod& b) {
                    const bool ea = name_key(a.name) == key, eb = name_key(b.name) == key;
                    if (ea != eb) return ea;
                    if (a.has_pic() != b.has_pic()) return a.has_pic();
                    if (a.alt_sources != b.alt_sources) return a.alt_sources > b.alt_sources;
                    if (a.year != b.year) return a.year > b.year;
                    return a.score > b.score;
                });
                results.swap(merged);
                search_busy = false;
                if (results.empty()) {
                    search_note = "换个关键词试试";
                } else {
                    search_note = "找到 " + std::to_string(results.size()) + " 部作品，来自 " +
                                  std::to_string(search_total) + " 个源";
                }
            }
            wake();
        }).detach();
    }
}

void App::open_detail(const Vod& v) {
    std::unique_lock<std::recursive_mutex> lk(mu);
    cur = v;
    cur.routes.clear();
    cur_route = 0;
    detail_route = 0;
    // 记住从哪一页进来的：搜索 → 详情 → 返回，应该回到搜索结果而不是首页
    const Page from = (page == Page::Detail) ? (stack.empty() ? Page::Home : stack.back()) : page;
    page = Page::Detail;
    stack.clear();
    stack.push_back(from == Page::Detail ? Page::Home : from);
    detail_loading = true;
    const int gen = ++detail_gen_;
    Source s;
    bool found = false;
    for (const auto& item : sources)
        if (item.key == v.src) { s = item; found = true; break; }
    if (!found) {
        detail_loading = false;
        status = "源已移除：" + v.src;
        return;
    }
    const Vod seed = v;
    lk.unlock();
    wake();

    std::thread([this, s, seed, gen] {
        Vod full;
        const bool ok = api_detail(s, seed.id, full);
        {
            std::lock_guard<std::recursive_mutex> g(mu);
            if (gen != detail_gen_) return;
            detail_loading = false;
            if (!ok) {
                status = "详情拉取失败：" + seed.name;
                return;
            }
            const int alt = cur.alt_sources;
            if (full.pic.empty()) full.pic = cur.pic;
            if (full.content.empty()) full.content = cur.content;
            if (full.year.empty()) full.year = cur.year;
            full.alt_sources = alt;
            cur = std::move(full);
            detail_route = 0;
            cur_route = 0;
        }
        wake();
    }).detach();
}

namespace {

// 调试日志：只有设了 JUYING_DEBUG 才写，出问题时可回溯到底卡在哪一步。
void jlog(const char* fmt, ...) {
    static const bool on = std::getenv("JUYING_DEBUG") != nullptr;
    if (!on) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (FILE* f = std::fopen((data_dir() + "/play.log").c_str(), "a")) {
        std::fprintf(f, "%s\n", buf);
        std::fclose(f);
    }
}

// 一条待尝试的线路
struct Cand {
    std::string route;
    std::string ep;
    std::string url;
};

// m3u8 优先：采集站常把「解析页」放在第一条线路，直接丢给播放器就是黑屏。
int cand_rank(const Cand& c) {
    int s = 0;
    const std::string& u = c.url;
    if (u.find(".m3u8") != std::string::npos) s += 4;
    std::string r = c.route;
    for (char& ch : r) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    if (r.find("m3u8") != std::string::npos) s += 2;
    if (r.find("yun") != std::string::npos) s -= 1;
    return s;
}

std::string lower_copy(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

}  // namespace

// 播放：解析线路 → 探活 → 交给播放器；全线不通就自动换源。
// 现实里「点了播放没反应」有三种原因，这里逐层兜住：
//   1) 给的是播放页而不是 m3u8  → resolve_stream 把 m3u8 抠出来
//   2) 这条线路的 CDN 已经 404/403 → 继续试本片其它线路
//   3) 整个源都失效 → 拿片名去别的源找同一条，用它的线路播
void App::play(int route, int ep) {
    jlog("[play] route=%d ep=%d", route, ep);
    std::vector<Cand> cands;
    std::string name, src, id, pic, player, want_ep, year;
    {
        std::lock_guard<std::recursive_mutex> lk(mu);
        if (cur.routes.empty()) {
            toast_now("这一条还没有剧集信息，等详情加载完再点");
            wake();
            return;
        }
        if (route < 0 || route >= int(cur.routes.size())) route = 0;
        const Route& chosen = cur.routes[size_t(route)];
        if (ep < 0 || ep >= int(chosen.eps.size())) return;
        const std::string want = chosen.eps[size_t(ep)].name;
        want_ep = want;
        year = cur.year;
        name = cur.name;
        src = cur.src;
        id = cur.id;
        pic = cur.pic;
        player = player_path;

        for (int k = 0; k < int(cur.routes.size()); ++k) {
            const int i = (route + k) % int(cur.routes.size());
            const Route& rr = cur.routes[size_t(i)];
            int idx = -1;
            for (int j = 0; j < int(rr.eps.size()); ++j) {
                if (rr.eps[j].name == want) {
                    idx = j;
                    break;
                }
            }
            if (idx < 0 && ep < int(rr.eps.size())) idx = ep;
            if (idx < 0) continue;
            cands.push_back(Cand{rr.name, rr.eps[size_t(idx)].name, rr.eps[size_t(idx)].url});
        }
        if (cands.empty()) {
            // 线路里没同名集数：退回各线路的第一集，总比什么都不做强
            for (const Route& rr : cur.routes) {
                if (!rr.eps.empty()) cands.push_back(Cand{rr.name, rr.eps[0].name, rr.eps[0].url});
            }
        }
        std::stable_sort(cands.begin(), cands.end(),
                         [](const Cand& a, const Cand& b) { return cand_rank(a) > cand_rank(b); });
        cur_route = route;
        status = "正在解析播放线路…";
        jlog("[play] name=%s cands=%zu", name.c_str(), cands.size());
    }
    wake();

    std::thread([this, cands, name, src, id, pic, player, want_ep, year] {
        const int total = int(cands.size());
        Stream best;
        Cand picked;
        int tried = 0;
        for (const Cand& c : cands) {
            ++tried;
            {
                std::lock_guard<std::recursive_mutex> lk(mu);
                status = "正在解析线路 " + c.route + "（" + std::to_string(tried) + "/" +
                         std::to_string(total) + "）…";
            }
            wake();
            Stream s = resolve_stream(c.url, std::string(), 8000);
            jlog("[play] try %s kind=%d -> %s", c.route.c_str(), s.kind, s.url.c_str());
            if (s.ok()) {
                best = s;
                picked = c;
                break;
            }
        }

        std::string played_src = src;
        std::string played_name;
        if (!best.ok()) {
            // ---- 换源：拿片名去其它源找同一条 ----
            std::vector<Source> others;
            {
                std::lock_guard<std::recursive_mutex> lk(mu);
                for (const auto& s : sources) {
                    if (!s.enabled || s.key == src) continue;
                    others.push_back(s);
                    if (others.size() >= 3) break;
                }
            }
            if (!others.empty()) {
                {
                    std::lock_guard<std::recursive_mutex> lk(mu);
                    status = "本源的线路都失效了，正在换源…";
                }
                wake();

                std::mutex out_mu;
                bool done = false;
                std::string out_url, out_ref, out_route, out_ep, out_src, out_src_name;
                const std::string key = name_key(name);
                std::vector<std::thread> workers;
                for (size_t i = 0; i < others.size(); ++i) {
                    const Source s = others[i];
                    workers.emplace_back([&, s, i] {
                        {
                            std::lock_guard<std::recursive_mutex> lk(mu);
                            if (done) return;
                            status = "换源 " + std::to_string(i + 1) + "/" +
                                     std::to_string(others.size()) + "：" + s.name + "…";
                        }
                        wake();
                        VodPage p = api_search(s, name, 1);
                        if (!p.ok || p.items.empty()) return;
                        // 只认片名（去掉标点/空白后）完全一致的，避免串到同名续作
                        const Vod* hit = nullptr;
                        for (const Vod& v : p.items) {
                            if (name_key(v.name) != key) continue;
                            if (!hit) hit = &v;
                            else if (!year.empty() && v.year == year) hit = &v;
                        }
                        if (!hit) return;
                        const std::string vid = hit->id;
                        Vod full;
                        if (!api_detail(s, vid, full) || full.routes.empty()) return;
                        std::vector<Cand> cs;
                        for (const Route& r : full.routes) {
                            if (r.eps.empty()) continue;
                            // 同名集数优先，其次第一集
                            int idx = 0;
                            for (int j = 0; j < int(r.eps.size()); ++j) {
                                if (!want_ep.empty() && r.eps[size_t(j)].name == want_ep) {
                                    idx = j;
                                    break;
                                }
                            }
                            cs.push_back(Cand{r.name, r.eps[size_t(idx)].name, r.eps[size_t(idx)].url});
                        }
                        std::stable_sort(cs.begin(), cs.end(),
                                         [](const Cand& a, const Cand& b) { return cand_rank(a) > cand_rank(b); });
                        for (const Cand& c : cs) {
                            {
                                std::lock_guard<std::mutex> lk(out_mu);
                                if (done) return;
                            }
                            Stream st = resolve_stream(c.url, std::string(), 8000);
                            if (!st.ok()) continue;
                            std::lock_guard<std::mutex> lk(out_mu);
                            if (done) return;
                            done = true;
                            out_url = st.url;
                            out_ref = st.referer;
                            out_route = c.route;
                            out_ep = c.ep;
                            out_src = s.key;
                            out_src_name = s.name;
                            return;
                        }
                    });
                }
                for (auto& t : workers) t.join();

                if (done) {
                    best.url = out_url;
                    best.referer = out_ref;
                    best.kind = 1;
                    picked.route = out_route;
                    picked.ep = out_ep;
                    played_src = out_src;
                    played_name = out_src_name;
                }
            }
        }

        if (!best.ok()) {
            std::lock_guard<std::recursive_mutex> lk(mu);
            status = "这个源和其它源都放不出来（线路已过期）";
            toast_now("线路全部失效：换个片名，或到设置里多启用几个源");
            wake();
            return;
        }

        const std::string used = launch_player(best.url, player, best.referer);
        jlog("[play] launch=$%s$ player=%s", used.c_str(), player.c_str());
        {
            std::lock_guard<std::recursive_mutex> lk(mu);
            for (int i = 0; i < int(cur.routes.size()); ++i)
                if (cur.routes[size_t(i)].name == picked.route) cur_route = i;
            Hist h;
            h.name = name;
            h.src = played_src;
            h.id = id;
            h.pic = pic;
            h.route = picked.route;
            h.ep = picked.ep;
            h.url = best.url;
            h.ts = static_cast<long long>(std::time(nullptr));
            hist.erase(std::remove_if(hist.begin(), hist.end(),
                                      [&](const Hist& x) { return x.name == h.name && x.src == h.src; }),
                       hist.end());
            hist.insert(hist.begin(), h);
            if (hist.size() > 200) hist.resize(200);
            save_library();
            if (used.empty()) {
                if (set_clipboard(best.url)) toast_now("没找到本机播放器，链接已复制");
                else toast_now("没有可用的播放器（装 VLC / PotPlayer / mpv 任一即可）");
                status = "播放地址：" + best.url;
            } else {
                const std::string who = played_name.empty() ? std::string() : ("（" + played_name + "源）");
                toast_now("已用 " + used + " 播放" + who + " · " + picked.ep);
                status = "正在用 " + used + " 播放 · " + picked.route + " · " + picked.ep +
                         (played_name.empty() ? "" : (" · 换源到 " + played_name));
            }
        }
        wake();
    }).detach();
}

void App::play_url_direct(const std::string& url, const std::string& label) {
    if (url.empty()) return;
    const std::string player = player_path;
    {
        std::lock_guard<std::recursive_mutex> lk(mu);
        status = "正在解析历史记录里的地址…";
    }
    wake();
    std::thread([this, url, label, player] {
        const Stream s = resolve_stream(url, std::string(), 8000);
        if (!s.ok()) {
            std::lock_guard<std::recursive_mutex> lk(mu);
            toast_now("这条历史地址已经失效，回详情页重新点一集");
            status = "链接失效：" + url;
            wake();
            return;
        }
        const std::string used = launch_player(s.url, player, s.referer);
        std::lock_guard<std::recursive_mutex> lk(mu);
        if (used.empty()) {
            if (set_clipboard(s.url)) toast_now("没找到本机播放器，链接已复制");
            else toast_now("没有可用的播放器");
        } else {
            toast_now("已交给 " + used + " 播放 · " + label);
            status = "正在用 " + used + " 播放 · " + label;
        }
        wake();
    }).detach();
}

void App::toggle_fav(const Vod& v) {
    std::lock_guard<std::recursive_mutex> lk(mu);
    const auto it = std::find_if(favs.begin(), favs.end(), [&](const Fav& f) {
        return f.src == v.src && f.id == v.id;
    });
    if (it != favs.end()) {
        favs.erase(it);
        toast_now("已取消收藏");
    } else {
        favs.push_back(Fav{v.name, v.pic, v.src, v.id, v.year, v.remarks});
        toast_now("已加入收藏");
    }
    save_library();
    wake();
}

bool App::is_fav(const std::string& src, const std::string& id) const {
    for (const auto& f : favs)
        if (f.src == src && f.id == id) return true;
    return false;
}

void App::refresh_sources_online(bool force) {
    std::string url;
    {
        std::lock_guard<std::recursive_mutex> lk(mu);
        if (feed_busy) return;
        url = feed_url.empty() ? kDefaultFeed : feed_url;
        if (!force && feed_time > 0 &&
            static_cast<long long>(std::time(nullptr)) - feed_time <= kFeedStaleSec)
            return;
        feed_busy = true;
        feed_note = "正在拉取在线源清单…";
    }
    wake();

    std::thread([this, url] {
        const Resp r = http_get_text(url, 12000);

        // 只认 {"apis":[{"name","api"}]}；也兼容裸数组 [{"name","api"}]
        std::vector<std::pair<std::string, std::string>> list;
        std::string err;
        JVal root;
        if (!r.ok()) {
            err = "拉取失败（" + (r.err.empty() ? "HTTP " + std::to_string(r.status) : r.err) + "）";
        } else if (!json_parse(r.body, root)) {
            err = "清单格式无法解析";
        } else {
            const JVal* arr = nullptr;
            if (root.is_arr()) arr = &root;
            else if (const JVal* a = root.find("apis")) arr = a;
            if (!arr || !arr->is_arr()) {
                err = "清单里没有 apis 数组";
            } else {
                for (const JVal& it : arr->arr) {
                    const std::string name = trim(it.s("name"));
                    std::string api = trim(it.s("api"));
                    if (name.empty() || api.empty()) continue;
                    if (api.find("http") != 0) continue;
                    list.emplace_back(name, api);
                    if (list.size() >= 24) break;
                }
                if (list.empty()) err = "清单里没有可用条目";
            }
        }

        std::lock_guard<std::recursive_mutex> lk(mu);
        feed_busy = false;
        if (!err.empty()) {
            feed_note = err + "，继续用本地列表";
            wake();
            return;
        }

        // 合并：用户手动加的源放最前并保留；在线条目按 api 去重，
        // 用户之前关掉的源保持关闭（否则一刷新就把设置改回去了）。
        std::vector<Source> next;
        std::unordered_map<std::string, bool> enabled_by_api;
        for (const auto& s : sources) enabled_by_api[s.api] = s.enabled;
        for (const auto& s : sources)
            if (!s.key.empty() && s.key[0] == 'u') next.push_back(s);
        int idx = 0;
        for (const auto& e : list) {
            Source s;
            s.key = "f" + std::to_string(++idx);
            s.name = e.first;
            s.api = e.second;
            const auto it = enabled_by_api.find(s.api);
            s.enabled = (it == enabled_by_api.end()) ? true : it->second;
            next.push_back(std::move(s));
        }
        sources.swap(next);
        source_idx = 0;
        feed_count = int(list.size());
        feed_time = static_cast<long long>(std::time(nullptr));
        char buf[160];
        std::snprintf(buf, sizeof buf, "已更新 %d 个源", feed_count);
        feed_note = buf;
        status = "在线清单已更新：" + std::to_string(feed_count) + " 个源";
        save_config();
        wake();
        check_sources(false);
        load_home(true);
    }).detach();
}

void App::check_sources(bool all) {
    std::vector<size_t> todo;
    {
        std::lock_guard<std::recursive_mutex> lk(mu);
        for (size_t i = 0; i < sources.size(); ++i) {
            if (!sources[i].enabled) continue;
            if (!all && !sources[i].groups[0].empty()) continue;
            todo.push_back(i);
        }
    }
    for (size_t idx : todo) {
        std::thread([this, idx] {
            Source copy;
            {
                std::lock_guard<std::recursive_mutex> lk(mu);
                if (idx >= sources.size()) return;
                copy = sources[idx];
            }
            int latency = -1;
            const bool ok = api_classes(copy, &latency);
            {
                std::lock_guard<std::recursive_mutex> lk(mu);
                if (idx >= sources.size()) return;
                Source& target = sources[idx];
                target.alive = ok;
                target.latency_ms = ok ? latency : -1;
                if (ok) {
                    for (int i = 0; i < 4; ++i) target.groups[i] = copy.groups[i];
                }
            }
            wake();
        }).detach();
    }
}

void App::toast_now(const std::string& text) {
    toast = text;
    toast_until = g_clock.load() + 2.6f;
}

void App::set_clock(float t) {
    g_clock.store(t);
    now = t;
    if (!toast.empty() && toast_until > 0 && t > toast_until) toast.clear();
}

}  // namespace jy
