// 应用状态与业务动作。所有跨线程状态都在 mu 下读写；工作线程完成后调用 waker 唤醒窗口。
#pragma once

#include <deque>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "aino.hpp"
#include "api.h"
#include "douban.h"

namespace jy {

enum class Page { Home = 0, Search = 1, Detail = 2, Library = 3, Settings = 4, Charts = 5, Anime = 6 };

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
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> failures_;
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
    int channel = 0;              // 0=首页 1=剧集 2=电影 3=动漫 4=综艺 5=纪录片
    int hero_idx = 0;             // 首页巨幕当前帧 (0..4)
    int source_idx = 0;
    int category = 0;
    int list_page = 1;
    int list_pages = 1;
    int cur_route = 0;
    int detail_route = 0;
    int theme_mode = 1;           // 0 浅 1 深（默认聚影暗夜放映室深色）
    bool ad_filter = true;        // M3U8 五重证据切片去广告
    bool hide_commentary = true;  // 隐藏「电影解说 / 预告片」
    bool auto_online_feeds = false;  // 是否按 12 小时间隔自动检查影视源目录
    float play_speed = 1.0f;      // 默认倍速（1.0 / 1.25 / 1.5 / 2.0）
    int last_ads_removed = 0;     // 最近一次播放切除的广告分片数
    double last_ads_seconds = 0.0;
    std::string detected_player;  // 静默探测到的外部播放器名（PotPlayer / VLC / mpv）
    std::string keyword;
    std::string search_active_;

    // ---- 豆瓣精选目录（前台目录与后台 9 个纯净播放源彻底解耦）----
    static constexpr int kShelfCount = 5;  // 0=tv_hot 1=movie_latest 2=tv_animation 3=tv_variety_show 4=tv_documentary
    std::vector<Vod> shelves[kShelfCount];
    bool shelf_busy[kShelfCount] = {false, false, false, false, false};
    bool shelf_more[kShelfCount] = {false, false, false, false, false};
    int shelf_page[kShelfCount] = {0, 0, 0, 0, 0};
    std::string shelf_note[kShelfCount];
    std::vector<Vod> hero_slides;
    bool hero_stills_started = false;

    // ---- 榜单（豆瓣数据：热播推荐 / 院线热播 / 豆瓣高分 / 热门动漫）----
    std::vector<Vod> charts[kChartTabs];
    bool chart_busy[kChartTabs] = {false, false, false, false};
    long long chart_time[kChartTabs] = {0, 0, 0, 0};
    std::string chart_note[kChartTabs];
    int chart_page[kChartTabs] = {0, 0, 0, 0};
    bool chart_more[kChartTabs] = {false, false, false, false};
    int chart_tab = 0;

    // ---- 番剧时间表（Bangumi.tv 每日新番放送，参考 Kazumi）----
    std::vector<Vod> anime_days[7];
    int anime_day = 0;            // 0=周一 .. 6=周日（启动时自动对齐今天）
    bool anime_busy = false;
    long long anime_time = 0;
    std::string anime_note;
    bool finding = false;            // 正在跨源找榜单/新番里点中的片
    std::string finding_name;
    // 在线源目录订阅；默认从 TVBox 配置目录提取苹果 CMS API。
    // 可保留多个目录链接，任何一个目录出错都不影响当前可用源。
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
    int source_catalog_version = 0;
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
        int ads_removed = 0;
        double ads_seconds = 0.0;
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
    void load_shelf(int idx, bool reset);
    void load_shelf_more(int idx);
    void ensure_hero_stills();
    void search(const std::string& kw);
    void open_detail(const Vod& v);
    // 从豆瓣精选/新番卡片进入详情：立刻展示真海报与 16:9 剧照，同时后台 9 源并发匹配集数与路线；
    // auto_play=true 时拿到首条线路立刻拉起播放器。
    void open_editorial(const Vod& v, bool auto_play = false);
    void refresh_detected_player();
    void play(int route, int ep);
    void switch_detail_source();
    void play_url_direct(const std::string& url, const std::string& label);
    void toggle_fav(const Vod& v);
    void remove_fav(int index);
    void remove_hist(int index);
    bool is_fav(const std::string& src, const std::string& id) const;
    void check_sources(bool all);
    void load_chart(int tab, bool force);
    void load_chart_more(int tab);
    // 拉取 Bangumi 每日新番放送表（参考 Kazumi）
    void load_anime_calendar(bool force);
    // 榜单/新番条目只有片名，没有采集站 id：到启用的源里按名字找一条，找到就打开详情。
    void find_and_open(const std::string& name, const std::string& year,
                       const std::string& alias = std::string());
    // 拉所有在线清单并合并；force=false 时只在缓存过期（12 小时）才拉。
    void refresh_sources_online(bool force);
    void update_source_catalog(bool force);
    // 重新从默认目录检测并导入源。
    void reset_curated_sources();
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
