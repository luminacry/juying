// 应用状态与业务动作。所有跨线程状态都在 mu 下读写；工作线程完成后调用 waker 唤醒窗口。
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "aino.hpp"
#include "api.h"

namespace jy {

enum class Page { Home = 0, Search = 1, Detail = 2, Library = 3, Settings = 4 };

struct Fav {
    std::string name;
    std::string pic;
    std::string src;
    std::string id;
    std::string year;
    std::string remarks;
};

struct Hist {
    std::string name;
    std::string src;
    std::string id;
    std::string pic;
    std::string route;
    std::string ep;
    std::string url;
    long long ts = 0;
};

// 海报缓存：下载 → 解码 → 裁成 2:3 → 供 draw_image 使用。
class PosterCache {
public:
    // px_w：海报在屏幕上的**物理像素宽**。按目标尺寸预缩放并缓存，
    // 绘制时就能走 1:1 贴图（否则每帧都要双线性重采样，一屏 10 张要 38ms）。
    std::shared_ptr<aino::Image> get(const std::string& url, int px_w, int px_h);
    void clear();
    int count() const;
    void set_waker(std::function<void()> w) { waker_ = std::move(w); }
    void set_limit(int n) { limit_ = n; }

private:
    void request(const std::string& url, int px_w, int px_h);

    mutable std::mutex mu_;
    std::unordered_map<std::string, std::shared_ptr<aino::Image>> map_;
    std::unordered_map<std::string, unsigned long long> used_;
    std::map<std::string, bool> pending_;
    unsigned long long tick_ = 0;
    int inflight_ = 0;
    int limit_ = 36;
    std::function<void()> waker_;
};

class App {
public:
    // ---- 数据 ----
    std::vector<Source> sources;
    std::vector<Vod> items;
    std::vector<Vod> results;
    Vod cur;
    std::vector<Fav> favs;
    std::vector<Hist> hist;

    // ---- 界面 ----
    Page page = Page::Home;
    std::vector<Page> stack;
    int source_idx = 0;
    int category = 0;
    int list_page = 1;
    int list_pages = 1;
    int cur_route = 0;
    int detail_route = 0;
    int theme_mode = 0;  // 0 浅 1 深
    std::string keyword;
    std::string search_active_;
    // 源订阅：内置列表只是兜底，正常从在线清单拉，避免写死的地址烂在包里
    std::string feed_url;
    long long feed_time = 0;     // 上次成功更新的 unix 时间
    int feed_count = 0;          // 上次更新拿到的源数量
    bool feed_busy = false;
    std::string feed_note;       // 上次更新的结果描述  // 正在搜的词，用来吞掉重复触发
    std::string player_path;
    std::string status;
    std::string toast;
    float toast_until = 0.0f;
    float now = 0.0f;

    // ---- 进行中 ----
    bool list_loading = false;
    bool detail_loading = false;
    bool search_busy = false;
    int search_done = 0;
    int search_total = 0;
    std::string search_note;

    std::recursive_mutex mu;
    std::function<void()> waker;
    PosterCache posters;

    void boot();
    void save_config();
    void save_library();

    void go(Page p);
    void back();

    void load_home(bool reset);
    void load_more();
    void search(const std::string& kw);
    void open_detail(const Vod& v);
    void play(int route, int ep);
    void play_url_direct(const std::string& url, const std::string& label);
    void toggle_fav(const Vod& v);
    bool is_fav(const std::string& src, const std::string& id) const;
    void check_sources(bool all);
    // 从 feed_url 拉在线源清单；force=false 时只在缓存过期（12 小时）才拉。
    void refresh_sources_online(bool force);
    void toast_now(const std::string& text);
    void set_clock(float t);

    Source* current_source();
    const Source* current_source() const;
    std::string source_label(const std::string& key) const;

private:
    void wake();
    std::string path(const char* name) const;

    int list_gen_ = 0;
    int search_gen_ = 0;
    int detail_gen_ = 0;
};

}  // namespace jy
