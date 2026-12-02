// 应用状态与业务动作。所有跨线程状态都在 mu 下读写；工作线程完成后调用 waker 唤醒窗口。
#pragma once

#include <deque>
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

enum class Page { Home = 0, Search = 1, Detail = 2, Library = 3, Settings = 4, Charts = 5 };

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
    struct Pending {
        std::string url;
        int w = 0;
        int h = 0;
        std::string key;
    };

    void request(const std::string& url, int px_w, int px_h);
    void pump();            // 拉起排队中的请求（调用时须持有 mu_）
    void run(Pending p);

    mutable std::mutex mu_;
    std::unordered_map<std::string, std::shared_ptr<aino::Image>> map_;
    std::unordered_map<std::string, unsigned long long> used_;
    std::unordered_map<std::string, bool> pending_;
    std::deque<Pending> queue_;
    unsigned long long tick_ = 0;
    int inflight_ = 0;
    // 同时最多 5 个下载：一屏 20 张一起冲会把连接池和 UI 线程都拖住（切换页面尤其明显）
    int max_inflight_ = 5;
    int limit_ = 96;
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

    // ---- 榜单（豆瓣数据）----
    std::vector<Vod> charts[3];      // 0 热播推荐 / 1 院线热播 / 2 豆瓣高分
    bool chart_busy[3] = {false, false, false};
    long long chart_time[3] = {0, 0, 0};
    std::string chart_note[3];
    int chart_page[3] = {0, 0, 0};         // 已加载到第几页（0 起）
    bool chart_more[3] = {false, false, false};  // 还能不能往下刷
    int chart_tab = 0;
    bool finding = false;            // 正在跨源找榜单里点中的片
    std::string finding_name;
    // 源订阅：同时拉多份在线清单再合并，任何一份挂掉都不影响其它。
    // feeds[0] 是用户可改的主清单，其余是内置备用。
    struct Feed {
        std::string url;
        std::string note;  // 「62 条」或失败原因
        int count = 0;
        bool ok = false;
    };
    std::vector<Feed> feeds;
    long long feed_time = 0;     // 上次成功更新的 unix 时间
    int feed_count = 0;          // 上次更新合并后的源数量
    int feed_dup = 0;            // 跨清单去重掉的数量
    bool feed_busy = false;
    std::string feed_note;       // 上次更新的结果描述
    std::string player_path;
    std::string status;     // 列表/源的状态（首页标题下面那行）
    std::string play_note;  // 播放这条链路的状态（详情页操作行下面那行）
    // 检测更新
    std::string update_note;
    bool update_busy = false;
    bool play_busy = false; // 正在解析上一条：别让连点开出一堆播放器
    std::string toast;
    float toast_until = 0.0f;
    float now = 0.0f;

    // ---- 进行中 ----
    bool list_loading = false;
    float next_more_at = 0.0f;  // 翻页失败后的冷却：别在底部一帧一次地重试
    bool detail_loading = false;
    bool search_busy = false;
    int search_done = 0;
    int search_total = 0;
    std::string search_note;

    // 解析过的直链缓存：同一集重复点不该再走一遍网络
    struct CachedPlay {
        std::string url;
        std::string referer;
        std::string route;
        std::string ep;
        long long ts = 0;
    };
    std::unordered_map<std::string, CachedPlay> play_cache;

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
    void remove_fav(int index);
    void remove_hist(int index);
    bool is_fav(const std::string& src, const std::string& id) const;
    void check_sources(bool all);
    void load_chart(int tab, bool force);
    void load_chart_more(int tab);
    // 榜单条目只有片名，没有采集站 id：到启用的源里按名字找一条，找到就打开详情。
    void find_and_open(const std::string& name, const std::string& year);
    // 拉所有在线清单并合并；force=false 时只在缓存过期（12 小时）才拉。
    void refresh_sources_online(bool force);
    void toast_now(const std::string& text);
    // 查 GitHub 上最新 release：有新版本就让调用方打开发布页
    void check_update();
    void set_clock(float t);

    Source* current_source();
    const Source* current_source() const;
    std::string source_label(const std::string& key) const;

private:
    void wake();
    std::string path(const char* name) const;
    // 一轮探测结束：能用的排前面，手工添加的源仍排最前。按 key 重新定位选中项。
    void reorder_by_health();
    int probe_pending_ = 0;

    void fetch_chart(int tab, int page);
    int list_gen_ = 0;
    int search_gen_ = 0;
    int detail_gen_ = 0;
};

}  // namespace jy
