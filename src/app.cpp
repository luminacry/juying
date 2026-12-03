#include "app.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <ctime>
#include <fstream>
#include <sstream>
#include <thread>
#include <unordered_map>

#include "douban.h"
#include "feed.h"
#include "json.h"
#include "platform.h"
#include "text.h"
#include "version.h"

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
// 在线源清单。三份用途不同、互相备份：
//   1) ziyuanzhan：专门监控苹果CMS 采集站可用性的平台，每天凌晨跑一遍，
//      清单里自带 uptime / rating / responseTime，可以直接按健康度排序；
//   2) libretv-source-list：把 LibreTV 生态里几份订阅合并后每天重新生成；
//   3) maccms-source-checker：老名单，条数少但接口形态最标准。
// 任何一份挂了都不影响其它 —— 以前只认一份，那份挂了就等于没源可用。
const char* kDefaultFeeds[] = {
    "https://raw.githubusercontent.com/mylazily/ziyuanzhan/main/docs/data/online.json",
    "https://raw.githubusercontent.com/haojun19980728-prog/libretv-source-list/main/libretv-sources.json",
    "https://raw.githubusercontent.com/WDXwang/maccms-source-checker/main/output/libretv_apis.json",
};
// 清单超过这个时间就自动刷一次（12 小时）
constexpr long long kFeedStaleSec = 12 * 3600;
// 合并后的源数量上限：再多也不会一次探活完，反而拖慢启动
constexpr size_t kMaxSources = 32;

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

// 清单地址：只要是 http(s) 就认（清单本身不是采集接口，别用 looks_like_cms_api 判）
bool looks_like_feed(const std::string& url) {
    return url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0;
}

// raw.githubusercontent.com 在国内经常连不上；同样的文件 jsDelivr 有镜像。
// 只在原始地址网络层失败时用，避免多花一次请求。
std::string jsdelivr_mirror(const std::string& url) {
    const std::string k = "https://raw.githubusercontent.com/";
    if (url.rfind(k, 0) != 0) return std::string();
    std::string rest = url.substr(k.size());
    const size_t p1 = rest.find('/');
    if (p1 == std::string::npos) return std::string();
    const size_t p2 = rest.find('/', p1 + 1);
    if (p2 == std::string::npos) return std::string();
    const std::string user = rest.substr(0, p1);
    const std::string repo = rest.substr(p1 + 1, p2 - p1 - 1);
    const std::string tail = rest.substr(p2 + 1);
    const size_t p3 = tail.find('/');
    if (p3 == std::string::npos) return std::string();
    return "https://cdn.jsdelivr.net/gh/" + user + "/" + repo + "@" + tail.substr(0, p3) + "/" +
           tail.substr(p3 + 1);
}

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
    std::lock_guard<std::mutex> lk(mu_);
    if (map_.count(key) || pending_.count(key)) return;
    pending_[key] = true;
    queue_.push_back(Pending{url, px_w, px_h, key});
    pump();
}

void PosterCache::pump() {
    while (inflight_ < max_inflight_ && !queue_.empty()) {
        const Pending p = std::move(queue_.front());
        queue_.pop_front();
        ++inflight_;
        std::thread([this, p] { run(p); }).detach();
    }
}

void PosterCache::run(Pending p) {
    const std::string& url = p.url;
    const int px_w = p.w;
    const int px_h = p.h;
    const std::string& key = p.key;
    {
        std::vector<uint8_t> bytes;
        RawImage raw;
        std::shared_ptr<aino::Image> img;
        // 直接解码到目标像素宽：后面绘制就是 1:1，不用再缩放
        // 图床普遍做防盗链：豆瓣认 movie.douban.com，采集站的 CDN 认自己域名。
        // 先按最可能成功的 Referer 试一次，失败再用图片所在域的根地址重试一次。
        const std::string referer =
            url.find("doubanio.com") != std::string::npos ? "https://movie.douban.com/" : std::string();
        bool got = http_get_bytes(url, bytes, 20000, referer) && decode_image(bytes, px_w, raw) && raw.ok();
        if (!got && referer.empty()) {
            const size_t b = url.find("://");
            const size_t e = url.find('/', b == std::string::npos ? 0 : b + 3);
            if (b != std::string::npos && e != std::string::npos) {
                bytes.clear();
                raw = RawImage();
                const std::string self = url.substr(0, e) + "/";
                got = http_get_bytes(url, bytes, 20000, self) && decode_image(bytes, px_w, raw) && raw.ok();
            }
        }
        if (got) {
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
        pump();          // 腾出名额，继续下一个
    }
    if (waker_) waker_();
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
            feed_time = static_cast<long long>(root.n("feed_time"));
            feed_count = root.i("feed_count", 0);
            feed_dup = root.i("feed_dup", 0);
            feeds.clear();
            if (const JVal* fl = root.find("feeds")) {
                for (const JVal& f : fl->list()) {
                    if (f.t != JVal::T::Str || !looks_like_feed(f.str)) continue;
                    Feed fd;
                    fd.url = trim(f.str);
                    feeds.push_back(std::move(fd));
                }
            }
            const std::string legacy = root.s("feed");
            if (feeds.empty() && looks_like_feed(legacy)) {
                Feed fd;
                fd.url = trim(legacy);
                feeds.push_back(std::move(fd));
            }
            if (const JVal* list = root.find("sources")) {
                for (const JVal& s : list->list()) {
                    Source src;
                    src.key = s.s("key");
                    src.name = s.s("name");
                    src.api = s.s("api");
                    src.enabled = s.i("enabled", 1) != 0;
                    src.play_ok = s.i("play_ok", 0);
                    src.play_fail = s.i("play_fail", 0);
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
    // 清单里混着成人站：源名命中就直接丢掉，别让首页一进来就是这些
    sources.erase(std::remove_if(sources.begin(), sources.end(),
                                 [](const Source& s) { return is_adult_text(s.name); }),
                  sources.end());
    if (source_idx < 0 || source_idx >= int(sources.size())) source_idx = 0;
    // 主清单缺失就补默认，再把内置备用逐条补上（按 URL 去重）
    if (feeds.empty()) {
        for (const char* u : kDefaultFeeds) {
            Feed fd;
            fd.url = u;
            feeds.push_back(std::move(fd));
        }
    } else {
        for (const char* u : kDefaultFeeds) {
            bool has = false;
            for (const auto& f : feeds)
                if (f.url == u) has = true;
            if (!has) {
                Feed fd;
                fd.url = u;
                feeds.push_back(std::move(fd));
            }
        }
    }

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
    // 顺手把榜单第一页取回来：切到「榜单」时直接有内容，不用先看一屏骨架
    load_chart(0, false);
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
                       "\",\"source_idx\":" + std::to_string(source_idx) + ",\"feed_time\":" +
                       std::to_string(feed_time) + ",\"feed_count\":" + std::to_string(feed_count) +
                       ",\"feed_dup\":" + std::to_string(feed_dup) + ",\"feeds\":[";
    for (size_t i = 0; i < feeds.size(); ++i) {
        if (i) text += ",";
        text += "\"" + jesc(feeds[i].url) + "\"";
    }
    text += "],\"sources\":[";
    for (size_t i = 0; i < sources.size(); ++i) {
        const Source& s = sources[i];
        if (i) text += ",";
        text += "{\"key\":\"" + jesc(s.key) + "\",\"name\":\"" + jesc(s.name) + "\",\"api\":\"" + jesc(s.api) +
                "\",\"enabled\":" + (s.enabled ? "1" : "0") + ",\"play_ok\":" + std::to_string(s.play_ok) +
                ",\"play_fail\":" + std::to_string(s.play_fail) + "}";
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
    // 清单里混着成人站：源名命中就直接丢掉，别让首页一进来就是这些
    sources.erase(std::remove_if(sources.begin(), sources.end(),
                                 [](const Source& s) { return is_adult_text(s.name); }),
                  sources.end());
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
        std::string used_key = s.key;
        std::string used_name = s.name;
        int used_cat = cat;
        // 首屏失败就自动往下一个「已探活」的源找：源站挂掉是常态，
        // 让用户对着一句"发送失败"自己一个个换源是最难受的交互。
        if (!p.ok && reset) {
            std::vector<Source> alts;
            {
                std::lock_guard<std::recursive_mutex> g(mu);
                for (const auto& x : sources)
                    if (x.enabled && x.alive && x.key != s.key && !x.cats.empty()) alts.push_back(x);
            }
            for (size_t i = 0; i < alts.size() && i < 3; ++i) {
                VodPage q = api_list(alts[i], 0, 1);
                if (q.ok && !q.items.empty()) {
                    p = std::move(q);
                    used_key = alts[i].key;
                    used_name = alts[i].name;
                    used_cat = 0;
                    break;
                }
            }
        }
        {
            std::lock_guard<std::recursive_mutex> g(mu);
            if (gen != list_gen_) return;
            list_loading = false;
            if (!p.ok) {
                status = used_name + " · " + (p.err.empty() ? "无返回" : p.err);
                if (reset) items.clear();
                next_more_at = g_clock.load() + 4.0f;   // 自动翻页失败：停 4 秒再试
                wake();                                  // 提前返回也必须唤醒，否则加载态停在屏幕上
                return;
            }
            if (reset) items.clear();
            for (size_t i = 0; i < sources.size(); ++i) {
                if (sources[i].key != used_key) continue;
                source_idx = int(i);
                category = used_cat;
                break;
            }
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
            // 有些站不认 pg 参数，翻到第 2 页还是那 20 条：直接当成到底，
            // 否则滚到底会无限重复拉同一页
            if (!reset && items.size() == before) {
                list_pages = pg;
                status = used_name + " · 已经到底了";
                wake();
                return;
            }
            list_page = pg;
            list_pages = p.pages > 0 ? p.pages : 1;
            next_more_at = 0.0f;
            status = used_name + " · " + std::to_string(items.size()) + " 部";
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

// 解析成功的结果：交给播放器的直链，以及它属于哪个源、哪条线路、哪一集
struct PlayResult {
    bool ok = false;
    std::string url;
    std::string referer;
    std::string route;
    std::string ep;
    std::string src_key;
    std::string src_name;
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

}  // namespace

// 从一份详情里挑出「同一集」在各条线路上的地址，按可播概率排序。
std::vector<Cand> build_cands(const Vod& v, int route_hint, int ep_hint, const std::string& want_ep) {
    std::vector<Cand> out;
    if (v.routes.empty()) return out;
    if (route_hint < 0 || route_hint >= int(v.routes.size())) route_hint = 0;
    if (ep_hint < 0) ep_hint = 0;

    std::string want = want_ep;
    if (want.empty()) {
        const Route& rr = v.routes[size_t(route_hint)];
        if (!rr.eps.empty()) {
            int j = ep_hint < int(rr.eps.size()) ? ep_hint : int(rr.eps.size()) - 1;
            want = rr.eps[size_t(j)].name;
        }
    }

    for (int k = 0; k < int(v.routes.size()); ++k) {
        const int i = (route_hint + k) % int(v.routes.size());
        const Route& rr = v.routes[size_t(i)];
        int idx = -1;
        for (int j = 0; j < int(rr.eps.size()); ++j) {
            if (!want.empty() && rr.eps[size_t(j)].name == want) {
                idx = j;
                break;
            }
        }
        // 集数名对不上（"第01集" vs "第1集"）时退回同序号
        if (idx < 0 && ep_hint < int(rr.eps.size())) idx = ep_hint;
        if (idx < 0) continue;
        out.push_back(Cand{rr.name, rr.eps[size_t(idx)].name, rr.eps[size_t(idx)].url});
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const Cand& a, const Cand& b) { return cand_rank(a) > cand_rank(b); });
    return out;
}

void App::play(int route, int ep) {
    jlog("[play] route=%d ep=%d", route, ep);

    std::vector<Cand> cands;
    std::vector<Source> alts;
    Source home;
    std::string name, src, id, pic, player, year, want_ep;
    bool cached_hit = false;
    CachedPlay cached;
    {
        std::lock_guard<std::recursive_mutex> lk(mu);
        if (cur.id.empty()) return;
        if (play_busy) {
            toast_now("上一条还在解析，稍等一下");
            wake();
            return;
        }
        play_busy = true;
        if (route < 0 || route >= int(cur.routes.size())) route = 0;
        if (!cur.routes.empty()) {
            const Route& rr = cur.routes[size_t(route)];
            if (ep >= 0 && ep < int(rr.eps.size())) want_ep = rr.eps[size_t(ep)].name;
        }
        cands = build_cands(cur, route, ep, want_ep);
        name = cur.name;
        src = cur.src;
        id = cur.id;
        pic = cur.pic;
        year = cur.year;
        player = player_path;
        cur_route = route;
        for (const auto& s : sources) {
            if (s.key == src) { home = s; break; }
        }
        // 换源名单：能用的源排前面，最多 6 个。全瘫的时候多试几个，
        // 以前只试 3 个，热门片子经常正好都不在。
        for (int pass = 0; pass < 2 && alts.size() < 6; ++pass) {
            for (const auto& s : sources) {
                if (!s.enabled || s.key == src) continue;
                if (pass == 0 && !s.alive) continue;
                bool dup = false;
                for (const auto& a : alts) if (a.key == s.key) dup = true;
                if (dup) continue;
                alts.push_back(s);
                if (alts.size() >= 6) break;
            }
        }
        const std::string ck = src + "|" + id + "|" + want_ep;
        const auto it = play_cache.find(ck);
        if (it != play_cache.end() &&
            static_cast<long long>(std::time(nullptr)) - it->second.ts < 1800) {
            cached = it->second;
            cached_hit = true;
        }
        play_note = cached_hit ? "正在打开播放器…" : "正在解析播放线路…";
        status = play_note;
        jlog("[play] name=%s cands=%zu alts=%zu cache=%d", name.c_str(), cands.size(), alts.size(),
             cached_hit ? 1 : 0);
    }
    wake();

    std::thread([this, cands, alts, home, name, src, id, pic, player, want_ep, year, ep,
                 cached_hit, cached] {
        std::mutex m;
        std::condition_variable cv;
        PlayResult hit;
        bool done = false;
        if (cached_hit) {
            hit.ok = true;
            hit.url = cached.url;
            hit.referer = cached.referer;
            hit.route = cached.route;
            hit.ep = cached.ep;
            hit.src_key = src;
            hit.src_name = home.name;
            done = true;
        }
        std::atomic<int> running{0};

        // 谁先解析出来谁赢：失败一条不再傻等，直接换下一条
        auto finish = [&](const PlayResult& r) {
            std::lock_guard<std::mutex> lk(m);
            if (done) return;
            hit = r;
            done = true;
            cv.notify_all();
        };
        auto resolved = [&](const Cand& c, const std::string& key, const std::string& sname) {
            {
                std::lock_guard<std::mutex> lk(m);
                if (done) return;
            }
            Stream st = resolve_stream(c.url, std::string(), 9000);
            jlog("[play] try %s/%s kind=%d -> %s", sname.c_str(), c.route.c_str(), st.kind, st.url.c_str());
            if (!st.ok()) return;
            PlayResult r;
            r.ok = true;
            r.url = st.url;
            r.referer = st.referer;
            r.route = c.route;
            r.ep = c.ep;
            r.src_key = key;
            r.src_name = sname;
            finish(r);
        };

        std::vector<std::thread> pool;
        // 1) 本条的线路（详情还没到就现补一次，别让用户"等详情加载完再点"）
        pool.emplace_back([&] {
            ++running;
            std::vector<Cand> own = cands;
            if (own.empty()) {
                Vod full;
                if (api_detail(home, id, full)) own = build_cands(full, 0, ep, want_ep);
            }
            for (size_t i = 0; i < own.size() && i < 6; ++i) {
                {
                    std::lock_guard<std::mutex> lk(m);
                    if (done) break;
                }
                resolved(own[i], src, home.name);
            }
            if (--running == 0) cv.notify_all();
        });
        // 2) 其它源：先等 1.2 秒，本源能放就不打扰别人
        for (size_t i = 0; i < alts.size(); ++i) {
            const Source s = alts[i];
            pool.emplace_back([&, s] {
                ++running;
                {
                    std::unique_lock<std::mutex> lk(m);
                    if (cv.wait_for(lk, std::chrono::milliseconds(1200), [&] { return done; })) {
                        if (--running == 0) cv.notify_all();
                        return;
                    }
                }
                VodPage p = api_search(s, name, 1);
                if (p.ok && !p.items.empty()) {
                    const std::string key = name_key(name);
                    const Vod* pick = nullptr;
                    for (const Vod& v : p.items) {
                        const std::string k = name_key(v.name);
                        const bool same = (k == key) || (k.size() > key.size() && k.find(key) == 0);
                        if (!same) continue;
                        if (!pick) pick = &v;
                        else if (!year.empty() && v.year == year) pick = &v;
                    }
                    if (pick) {
                        Vod full;
                        if (api_detail(s, pick->id, full)) {
                            const std::vector<Cand> cs = build_cands(full, 0, ep, want_ep);
                            for (size_t j = 0; j < cs.size() && j < 3; ++j) {
                                {
                                    std::lock_guard<std::mutex> lk(m);
                                    if (done) break;
                                }
                                resolved(cs[j], s.key, s.name);
                            }
                        }
                    }
                }
                if (--running == 0) cv.notify_all();
            });
        }

        PlayResult r;
        {
            std::unique_lock<std::mutex> lk(m);
            cv.wait_for(lk, std::chrono::seconds(30), [&] { return done || running.load() == 0; });
            r = hit;
            // 让还在跑的线程尽快收手（它们的请求无法取消，但至少不再开新的）
            done = true;
            cv.notify_all();
        }

        if (!r.ok) {
            for (auto& t : pool) t.join();
            std::lock_guard<std::recursive_mutex> lk(mu);
            play_busy = false;
            play_note = "这个片暂时放不出来（线路已过期）";
            status = play_note;

            // 记账：连续放不出来、又从来没放成功过的源，判为「接口活着但片子全死」。
            // 如果它正好是首页当前选中的源，直接换到下一个能用的 —— 否则用户
            // 在这个源里点十部有八部黑屏，只会觉得"整个软件都坏了"。
            int cur = -1;
            bool broken = false;
            for (int i = 0; i < int(sources.size()); ++i) {
                if (sources[size_t(i)].key != home.key) continue;
                ++sources[size_t(i)].play_fail;
                broken = sources[size_t(i)].play_fail >= 3 && sources[size_t(i)].play_ok == 0;
                cur = i;
                break;
            }
            bool switched = false;
            if (broken && cur >= 0 && cur == source_idx) {
                for (int j = 0; j < int(sources.size()); ++j) {
                    const Source& s2 = sources[size_t(j)];
                    if (j == cur || !s2.enabled || !s2.alive) continue;
                    source_idx = j;
                    category = 0;
                    switched = true;
                    toast_now("这个源最近都放不出来，已换到「" + s2.name + "」");
                    load_home(true);
                    break;
                }
            }
            if (!switched) toast_now("线路全部失效：试试别的片，或到设置里多启用几个源");
            save_config();
            wake();
            return;
        }

        // 先开播，再等剩下的线程收尾 —— 别让用户为别人的超时买单
        const std::string used = launch_player(r.url, player, r.referer);
        jlog("[play] launch=$%s$ player=%s url=%s", used.c_str(), player.c_str(), r.url.c_str());
        {
            std::lock_guard<std::recursive_mutex> lk(mu);
            for (int i = 0; i < int(cur.routes.size()); ++i)
                if (cur.routes[size_t(i)].name == r.route) cur_route = i;

            CachedPlay cp;
            cp.url = r.url;
            cp.referer = r.referer;
            cp.route = r.route;
            cp.ep = r.ep;
            cp.ts = static_cast<long long>(std::time(nullptr));
            play_cache[src + "|" + id + "|" + (want_ep.empty() ? r.ep : want_ep)] = cp;
            if (play_cache.size() > 120) play_cache.clear();

            for (auto& s : sources) {
                if (s.key != r.src_key) continue;
                ++s.play_ok;
                break;
            }

            Hist h;
            h.name = name;
            h.src = r.src_key;
            h.id = id;
            h.pic = pic;
            h.route = r.route;
            h.ep = r.ep;
            h.url = r.url;
            h.ts = static_cast<long long>(std::time(nullptr));
            hist.erase(std::remove_if(hist.begin(), hist.end(),
                                      [&](const Hist& x) { return x.name == h.name && x.src == h.src; }),
                       hist.end());
            hist.insert(hist.begin(), h);
            if (hist.size() > 200) hist.resize(200);
            save_library();
            save_config();

            play_busy = false;
            if (used.empty()) {
                if (set_clipboard(r.url)) toast_now("没找到本机播放器，链接已复制");
                else toast_now("没有可用的播放器（装 VLC / PotPlayer / mpv 任一即可）");
                play_note = "播放地址：" + r.url;
            } else {
                const std::string who =
                    (r.src_key == src) ? std::string() : ("（换到" + r.src_name + "源）");
                toast_now("已用 " + used + " 播放 · " + r.ep + who);
                play_note = "正在用 " + used + " 播放 · " + r.route + " · " + r.ep + who;
            }
            status = play_note;
        }
        wake();
        for (auto& t : pool) t.join();
    }).detach();
}

void App::play_url_direct(const std::string& url, const std::string& label) {
    if (url.empty()) return;
    const std::string player = player_path;
    {
        std::lock_guard<std::recursive_mutex> lk(mu);
        if (play_busy) {
            toast_now("上一条还在解析，稍等一下");
            wake();
            return;
        }
        play_busy = true;
        play_note = "正在解析历史记录里的地址…";
        status = play_note;
    }
    wake();
    std::thread([this, url, label, player] {
        const Stream s = resolve_stream(url, std::string(), 8000);
        const std::string used = s.ok() ? launch_player(s.url, player, s.referer) : std::string();
        std::lock_guard<std::recursive_mutex> lk(mu);
        play_busy = false;
        if (!s.ok()) {
            toast_now("这条历史地址已经失效，回详情页重新点一集");
            play_note = "链接已失效";
            status = play_note;
            wake();
            return;
        }
        if (used.empty()) {
            if (set_clipboard(s.url)) toast_now("没找到本机播放器，链接已复制");
            else toast_now("没有可用的播放器");
            play_note = "播放地址：" + s.url;
        } else {
            toast_now("已交给 " + used + " 播放 · " + label);
            play_note = "正在用 " + used + " 播放 · " + label;
        }
        status = play_note;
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

void App::remove_fav(int index) {
    std::lock_guard<std::recursive_mutex> lk(mu);
    if (index < 0 || index >= int(favs.size())) return;
    favs.erase(favs.begin() + index);
    save_library();
    toast_now("已从收藏移除");
    wake();
}

void App::remove_hist(int index) {
    std::lock_guard<std::recursive_mutex> lk(mu);
    if (index < 0 || index >= int(hist.size())) return;
    hist.erase(hist.begin() + index);
    save_library();
    toast_now("已删除这条记录");
    wake();
}

bool App::is_fav(const std::string& src, const std::string& id) const {
    for (const auto& f : favs)
        if (f.src == src && f.id == id) return true;
    return false;
}

// 榜单：按页取，第二页起用 load_chart_more 追加（下滑自动触发）
void App::load_chart(int tab, bool force) {
    if (tab < 0 || tab >= kChartTabs) return;
    {
        std::lock_guard<std::recursive_mutex> lk(mu);
        if (chart_busy[tab]) return;
        const long long now = static_cast<long long>(std::time(nullptr));
        // 榜单一天也就变一次，10 分钟内不重复拉
        if (!force && chart_time[tab] > 0 && now - chart_time[tab] < 600 && !charts[tab].empty())
            return;
        chart_busy[tab] = true;
        chart_page[tab] = 0;
        chart_note[tab] = "正在获取 " + std::string(chart_title(tab)) + "…";
    }
    wake();
    fetch_chart(tab, 0);
}

void App::load_chart_more(int tab) {
    if (tab < 0 || tab >= kChartTabs) return;
    {
        std::lock_guard<std::recursive_mutex> lk(mu);
        if (chart_busy[tab] || !chart_more[tab]) return;
        chart_busy[tab] = true;
        chart_note[tab] = "正在加载更多…";
    }
    wake();
    fetch_chart(tab, chart_page[tab] + 1);
}

void App::fetch_chart(int tab, int page) {
    std::thread([this, tab, page] {
        std::string err;
        const ChartPage pg = chart_fetch_page(tab, page, err);
        std::vector<Vod> items;
        items.reserve(pg.items.size());
        for (const auto& c : pg.items) {
            Vod v;
            v.name = c.name;
            v.pic = c.pic;
            v.year = c.year;
            v.type_name = c.extra;
            v.src = "chart";           // 榜单没有采集源 id，标记一下
            v.remarks = c.badge;       // 角标：剧集 · 26集全 / 电影 / 院线
            if (c.rate > 0.0) {
                char buf[16];
                std::snprintf(buf, sizeof buf, "%.1f", c.rate);
                v.remarks = buf;       // 有评分就优先显示评分
                v.score = c.rate;
            }
            items.push_back(std::move(v));
        }

        std::lock_guard<std::recursive_mutex> lk(mu);
        chart_busy[tab] = false;
        if (items.empty()) {
            if (page == 0) {
                charts[tab].clear();
                chart_note[tab] = "没取到榜单" + (err.empty() ? std::string() : "（" + err + "）");
            } else {
                chart_note[tab] = "已经到底了";
            }
            // 失败也要记时间：否则榜单页每帧都会重新发起请求
            chart_time[tab] = static_cast<long long>(std::time(nullptr));
            chart_more[tab] = false;
            next_more_at = g_clock.load() + 4.0f;
            wake();
            return;
        }
        if (page == 0) charts[tab].clear();
        // 跨页去重：豆瓣同一个片会在电影/剧集里都出现
        std::unordered_map<std::string, bool> seen;
        for (const auto& v : charts[tab]) seen[v.name] = true;
        int added = 0;
        for (auto& v : items) {
            if (seen.count(v.name)) continue;
            seen[v.name] = true;
            charts[tab].push_back(std::move(v));
            ++added;
        }
        chart_page[tab] = page;
        chart_more[tab] = pg.more;
        chart_time[tab] = static_cast<long long>(std::time(nullptr));
        const int total = int(charts[tab].size());
        chart_note[tab] = std::to_string(total) + " 部" + (pg.more ? " · 下滑加载更多" : " · 已经到底");
        if (page > 0 && added == 0) chart_more[tab] = false;   // 源不认分页时别死循环
        next_more_at = 0.0f;
        wake();
    }).detach();
}

void App::find_and_open(const std::string& name, const std::string& year) {
    if (name.empty() || finding) return;
    std::vector<Source> pool;
    {
        std::lock_guard<std::recursive_mutex> lk(mu);
        for (const auto& s : sources) {
            if (!s.enabled) continue;
            pool.push_back(s);
            if (pool.size() >= 8) break;
        }
        if (pool.empty()) {
            toast_now("没有启用任何源");
            wake();
            return;
        }
        finding = true;
        finding_name = name;
        status = "正在各源找《" + name + "》…";
    }
    wake();

    const std::string want = name_key(name);
    const std::string want_year = year;
    std::thread([this, pool, name, want, want_year] {
        // 并发查，第一个片名对得上的就用；同年份优先
        std::mutex mu2;
        bool done = false;
        Vod best;
        int best_score = -1;
        std::vector<std::thread> workers;
        for (const Source& s : pool) {
            workers.emplace_back([&, s] {
                {
                    std::lock_guard<std::mutex> lk(mu2);
                    if (done) return;
                }
                VodPage p = api_search(s, name, 1);
                if (!p.ok) return;
                for (const Vod& v : p.items) {
                    const std::string k = name_key(v.name);
                    if (k != want && k.find(want) == std::string::npos) continue;
                    if (k != want && v.name.size() > name.size() + 8) continue;
                    int score = (k == want) ? 4 : 2;
                    if (!want_year.empty() && v.year == want_year) score += 3;
                    if (!v.pic.empty()) score += 1;
                    std::lock_guard<std::mutex> lk(mu2);
                    if (score > best_score) {
                        best_score = score;
                        best = v;
                        if (score >= 7) done = true;
                    }
                }
            });
        }
        for (auto& t : workers) t.join();

        std::lock_guard<std::recursive_mutex> lk(mu);
        finding = false;
        finding_name.clear();
        if (best_score < 0) {
            // 找不到就别把人晾在原地：切到搜索页，结果留着让用户自己挑
            status = "各源都没搜到《" + name + "》";
            toast_now("没找到，已切到搜索页，可以手动挑");
            keyword = name;
            go(Page::Search);
            search(name);
            wake();
            return;
        }
        open_detail(best);
        status = "《" + best.name + "》来自 " + source_label(best.src);
        wake();
    }).detach();
}

void App::refresh_sources_online(bool force) {
    std::vector<std::string> urls;
    {
        std::lock_guard<std::recursive_mutex> lk(mu);
        if (feed_busy) return;
        if (!force && feed_time > 0 &&
            static_cast<long long>(std::time(nullptr)) - feed_time <= kFeedStaleSec)
            return;
        feed_busy = true;
        feed_note = "正在并行拉取 " + std::to_string(feeds.size()) + " 份源清单…";
        for (auto& f : feeds) {
            f.ok = false;
            f.count = 0;
            f.note = "拉取中…";
            if (!f.url.empty()) urls.push_back(f.url);
        }
    }
    wake();

    std::thread([this, urls] {
        // 每份清单一个线程：一份超时或者 404，其它照样能回来
        std::vector<std::vector<FeedSite>> per(urls.size());
        std::vector<std::string> notes(urls.size());
        {
            std::vector<std::thread> workers;
            workers.reserve(urls.size());
            for (size_t i = 0; i < urls.size(); ++i) {
                workers.emplace_back([&, i] {
                    Resp r = http_get_text(urls[i], 12000);
                    if (!r.ok()) {
                        const std::string mirror = jsdelivr_mirror(urls[i]);
                        if (!mirror.empty()) r = http_get_text(mirror, 12000);
                    }
                    std::string err;
                    std::vector<FeedSite> got;
                    if (!r.ok()) {
                        err = r.err.empty() ? ("HTTP " + std::to_string(r.status)) : r.err;
                    } else {
                        got = parse_feed(r.body, err);
                    }
                    per[i] = std::move(got);
                    notes[i] = err;
                });
            }
            for (auto& t : workers) t.join();
        }

        size_t raw_total = 0;
        for (const auto& v : per) raw_total += v.size();
        std::vector<FeedSite> all;
        all.reserve(raw_total);
        for (auto& v : per)
            for (auto& x : v) all.push_back(std::move(x));
        int dup = 0;
        std::vector<FeedSite> merged = merge_sites(std::move(all), kMaxSources, &dup);

        std::lock_guard<std::recursive_mutex> lk(mu);
        feed_busy = false;
        for (size_t i = 0; i < feeds.size() && i < per.size(); ++i) {
            feeds[i].count = int(per[i].size());
            feeds[i].ok = !per[i].empty();
            feeds[i].note = feeds[i].ok ? (std::to_string(per[i].size()) + " 条") : notes[i];
            if (feeds[i].note.empty()) feeds[i].note = "没有条目";
        }
        if (merged.empty()) {
            feed_note = "所有清单都没拉到可用源，继续用本地列表";
            wake();
            return;
        }

        // 合并：手动添加的源永远排最前并保留；在线条目按主机去重；
        // 用户之前关掉的源保持关闭（否则一刷新就把设置改回去）。
        std::unordered_map<std::string, bool> enabled_by_key;
        for (const auto& s : sources) enabled_by_key[s.key] = s.enabled;

        std::vector<Source> next;
        for (const auto& s : sources)
            if (!s.key.empty() && s.key[0] == 'u') next.push_back(s);
        for (const auto& e : merged) {
            Source s;
            s.key = "f:" + host_of(e.api);   // 按主机取 key：清单重排也不会丢收藏
            s.name = e.name.empty() ? host_of(e.api) : e.name;
            if (is_adult_text(s.name)) continue;
            s.api = e.api;
            const auto it = enabled_by_key.find(s.key);
            s.enabled = (it == enabled_by_key.end()) ? true : it->second;
            next.push_back(std::move(s));
        }
        sources.swap(next);
        source_idx = 0;
        for (size_t i = 0; i < sources.size(); ++i)
            if (sources[i].enabled) {
                source_idx = int(i);
                break;
            }
        feed_count = int(merged.size());
        feed_dup = dup;
        feed_time = static_cast<long long>(std::time(nullptr));
        char buf[192];
        std::snprintf(buf, sizeof buf, "合并 %d 个源（去重 %d）", feed_count, feed_dup);
        feed_note = buf;
        status = "源地已更新：" + std::to_string(feed_count) + " 个源";
        save_config();
        wake();
        check_sources(true);   // 全部重探一遍，探完按延迟排序
        load_home(true);
    }).detach();
}

void App::check_sources(bool all) {
    std::vector<Source> todo;
    {
        std::lock_guard<std::recursive_mutex> lk(mu);
        for (const auto& s : sources) {
            if (!s.enabled) continue;
            if (!all && !s.cats.empty()) continue;
            todo.push_back(s);
        }
        probe_pending_ = int(todo.size());
        if (!todo.empty() && all) status = "正在重新探测 " + std::to_string(todo.size()) + " 个源…";
    }
    // 按 key 回写而不是按下标：探测期间清单可能被刷新替换掉，下标会错位
    for (const Source& item : todo) {
        std::thread([this, item] {
            Source copy = item;
            int latency = -1;
            const bool ok = api_classes(copy, &latency);
            {
                std::lock_guard<std::recursive_mutex> lk(mu);
                for (Source& s : sources) {
                    if (s.key != copy.key) continue;
                    s.alive = ok;
                    s.latency_ms = ok ? latency : -1;
                    if (ok) s.cats = copy.cats;
                    break;
                }
                if (--probe_pending_ <= 0) {
                    probe_pending_ = 0;
                    reorder_by_health();
                    save_config();
                }
            }
            wake();
        }).detach();
    }
}

void App::reorder_by_health() {
    // 一轮探测结束后把「能用的」顶到前面（延迟小的更前），这样默认选中的
    // 就是刚验证过的源；手工添加的源仍排最前不动。选中项按 key 重新定位。
    std::string keep;
    if (source_idx >= 0 && source_idx < int(sources.size())) keep = sources[size_t(source_idx)].key;

    // 「接口能通但片子全放不出来」的源沉到后面：采集站里这种站很多，
    // 只按接口延迟排会把它们排到第一个，用户点十部有八部黑屏。
    auto broken = [](const Source& s) { return s.play_fail >= 2 && s.play_ok == 0; };
    std::stable_sort(sources.begin(), sources.end(), [&](const Source& a, const Source& b) {
        const bool ua = !a.key.empty() && a.key[0] == 'u';
        const bool ub = !b.key.empty() && b.key[0] == 'u';
        if (ua != ub) return ua;
        if (a.enabled != b.enabled) return a.enabled;
        if (a.alive != b.alive) return a.alive;
        if (broken(a) != broken(b)) return !broken(a);
        if (a.alive && b.alive) return a.latency_ms < b.latency_ms;
        return false;
    });

    int found = -1;
    for (size_t i = 0; i < sources.size(); ++i)
        if (sources[i].key == keep) {
            found = int(i);
            break;
        }
    if (found >= 0) {
        source_idx = found;
        // 当前这个源已经不通：直接切到排在最前的可用源，别让首页空着
        if (!sources[size_t(found)].alive) {
            for (size_t i = 0; i < sources.size(); ++i) {
                if (sources[i].enabled && sources[i].alive) {
                    source_idx = int(i);
                    category = 0;
                    load_home(true);
                    break;
                }
            }
        }
        return;
    }
    for (size_t i = 0; i < sources.size(); ++i)
        if (sources[i].enabled) {
            source_idx = int(i);
            return;
        }
    source_idx = 0;
}

void App::check_update() {
    {
        std::lock_guard<std::recursive_mutex> lk(mu);
        if (update_busy) return;
        update_busy = true;
        update_note = "正在检查更新…";
    }
    wake();
    std::thread([this] {
        const Resp r = http_get_text(JY_RELEASES_API, 12000);
        std::string tag, html = JY_RELEASES_URL, note;
        if (r.ok()) {
            JVal root;
            if (json_parse(r.body, root)) {
                tag = trim(root.s("tag_name"));
                const std::string u = root.s("html_url");
                if (!u.empty()) html = u;
            }
        }
        // tag 形如 v0.2.1；只比较 "0.2.1" 部分
        auto ver_of = [](std::string t) {
            if (!t.empty() && (t[0] == 'v' || t[0] == 'V')) t.erase(0, 1);
            return t;
        };
        const std::string latest = ver_of(tag);
        const bool newer = !latest.empty() && latest != JY_VERSION && latest > JY_VERSION;
        std::lock_guard<std::recursive_mutex> lk(mu);
        update_busy = false;
        if (!r.ok()) {
            update_note = "检查失败（" + (r.err.empty() ? "HTTP " + std::to_string(r.status) : r.err) + "）";
            toast_now("检查更新失败，网络问题？");
        } else if (newer) {
            update_note = "发现新版本 " + tag + "，正在打开发布页";
            toast_now("发现新版本 " + tag);
            open_external(html);
        } else if (!latest.empty()) {
            update_note = "已是最新版本 v" + std::string(JY_VERSION);
            toast_now("已是最新版本");
        } else {
            update_note = "还没有发布版本，先去仓库看看";
            toast_now("暂未发布 release");
            open_external("https://github.com/" JY_REPO "/releases");
        }
        wake();
    }).detach();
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
