// 诊断工具：把「列表 → 详情 → 剧集直链 → 探活」每一步单独跑一遍，把结果打到 stdout。
// 只在开发机用；不进 APK，也不被 GUI 依赖。
//
//   jyprobe            内置源，每源 3 条
//   jyprobe 1          内置源，每源 1 条
//   jyprobe rate 12 2  读 %LOCALAPPDATA%/JuYing/config.json 里的源，取前 12 个、每源 2 条，算可播率
//   jyprobe chart      榜单
#define AINO_IMPLEMENTATION
#include "aino.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "api.h"
#include "app.h"
#include "douban.h"
#include "json.h"
#include "platform.h"

namespace {

std::vector<jy::Source> from_config(int limit) {
    std::vector<jy::Source> out;
    const std::string path = jy::data_dir() + "/config.json";
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        std::printf("读不到 %s\n", path.c_str());
        return out;
    }
    std::string text;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
    std::fclose(f);

    jy::JVal root;
    if (!jy::json_parse(text, root)) {
        std::printf("config.json 不是合法 JSON\n");
        return out;
    }
    if (const jy::JVal* list = root.find("sources")) {
        for (const jy::JVal& s : list->list()) {
            jy::Source src;
            src.key = s.s("key");
            src.name = s.s("name");
            src.api = s.s("api");
            src.enabled = s.i("enabled", 1) != 0;
            if (!src.api.empty() && src.enabled) out.push_back(std::move(src));
            if (int(out.size()) >= limit) break;
        }
    }
    return out;
}

// 把一个地址原样抓下来看看（解析页内容长什么样）
int dump(const std::string& url) {
    const jy::Resp r = jy::http_get_text(url, 12000);
    std::printf("status=%d err=%s len=%zu\n", r.status, r.err.c_str(), r.body.size());
    std::printf("%s\n", r.body.substr(0, 2500).c_str());
    const jy::Stream st = jy::resolve_stream(url, std::string(), 12000);
    std::printf("\n=> kind=%d url=%s referer=%s\n", st.kind, st.url.c_str(), st.referer.c_str());
    return 0;
}

int probe_variants(const std::string& url) {
    auto host = [](const std::string& u) {
        const size_t s = u.find("://");
        const size_t e = u.find('/', s == std::string::npos ? 0 : s + 3);
        return e == std::string::npos ? u : u.substr(0, e);
    };
    const std::string origin = host(url) + "/";
    struct Case { const char* label; std::string ref; };
    const Case cases[] = {{"无 Referer", std::string()},
                          {"站点根", origin},
                          {"网页 Referer", origin + "play/"}};
    for (const auto& c : cases) {
        const jy::Resp r = jy::http_get_text(url, 8000, c.ref);
        const int k = jy::probe_url(url, 8000, c.ref);
        std::printf("%-14s status=%d kind=%d err=%s len=%zu\n", c.label, r.status, k, r.err.c_str(),
                    r.body.size());
    }
    return 0;
}

// 可播率统计：每个源取若干条，每条试前 2 条线路的第 1 集
int rate(int limit, int per_source) {
    const std::vector<jy::Source> sources = from_config(limit);
    std::printf("源 %zu 个，每源 %d 条\n", sources.size(), per_source);
    int total = 0, playable = 0, list_fail = 0, detail_fail = 0, no_routes = 0;
    for (const jy::Source& s : sources) {
        const jy::VodPage page = jy::api_list(s, 0, 1);
        if (!page.ok || page.items.empty()) {
            std::printf("[%s] list FAIL %s\n", s.name.c_str(), page.err.c_str());
            ++list_fail;
            continue;
        }
        int ok = 0, tried = 0;
        for (int i = 0; i < per_source && i < int(page.items.size()); ++i) {
            jy::Vod v;
            if (!jy::api_detail(s, page.items[size_t(i)].id, v)) {
                ++detail_fail;
                continue;
            }
            if (v.routes.empty()) {
                ++no_routes;
                continue;
            }
            bool hit = false;
            std::string why;
            for (size_t r = 0; r < v.routes.size() && r < 2; ++r) {
                if (v.routes[r].eps.empty()) continue;
                ++tried;
                const std::string raw = v.routes[r].eps[0].url;
                const jy::Stream st = jy::resolve_stream(raw, std::string(), 9000);
                if (st.ok()) {
                    hit = true;
                    break;
                }
                why += " k" + std::to_string(st.kind) + "=" + raw;
            }
            ++total;
            if (hit) ++ok;
            else std::printf("  [%s] %s 不可播:%s\n", s.name.c_str(), v.name.c_str(), why.c_str());
        }
        playable += ok;
        std::printf("[%s] %d/%d\n", s.name.c_str(), ok, std::min(per_source, int(page.items.size())));
    }
    std::printf("\n合计 可播 %d / %d = %.0f%%  源不可用 %d 详情失败 %d 无线路 %d\n", playable, total,
                total ? 100.0 * playable / total : 0.0, list_fail, detail_fail, no_routes);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "chart") {
        for (int tab = 0; tab < jy::kChartTabs; ++tab) {
            std::string err;
            const auto pg = jy::chart_fetch_page(tab, 0, err);
            const auto& items = pg.items;
            std::printf("== tab %d %s: %zu 条 more=%d err=%s\n", tab, jy::chart_title(tab), items.size(),
                        pg.more ? 1 : 0, err.c_str());
            for (size_t i = 0; i < items.size() && i < 3; ++i)
                std::printf("   %s | %s | %s | %.1f\n", items[i].name.c_str(), items[i].year.c_str(),
                            items[i].pic.c_str(), items[i].rate);
        }
        return 0;
    }
    if (argc > 2 && std::string(argv[1]) == "dump") return dump(argv[2]);
    if (argc > 2 && std::string(argv[1]) == "probe") return probe_variants(argv[2]);
    if (argc > 1 && std::string(argv[1]) == "chartp") {
        for (int tab = 0; tab < jy::kChartTabs; ++tab) {
            for (int page = 0; page < 3; ++page) {
                std::string err;
                const jy::ChartPage pg = jy::chart_fetch_page(tab, page, err);
                std::printf("tab %d page %d: %zu 条 more=%d err=%s", tab, page, pg.items.size(),
                            pg.more ? 1 : 0, err.c_str());
                if (!pg.items.empty())
                    std::printf(" | %s ... %s", pg.items.front().name.c_str(), pg.items.back().name.c_str());
                std::printf("\n");
            }
        }
        return 0;
    }
    if (argc > 1 && std::string(argv[1]) == "rate") {
        const int n = argc > 2 ? std::atoi(argv[2]) : 12;
        const int m = argc > 3 ? std::atoi(argv[3]) : 2;
        return rate(n, m);
    }
    auto mk = [](const char* key, const char* name, const char* api) {
        jy::Source s;
        s.key = key;
        s.name = name;
        s.api = api;
        return s;
    };
    std::vector<jy::Source> sources;
    sources.push_back(mk("wj", "无尽资源", "https://api.wujinapi.com/api.php/provide/vod"));
    sources.push_back(mk("gs", "光速资源", "https://api.guangsuapi.com/api.php/provide/vod"));
    sources.push_back(mk("jy", "金鹰资源", "https://jyzyapi.com/api.php/provide/vod"));
    sources.push_back(mk("js", "极速资源", "https://jszyapi.com/api.php/provide/vod"));
    sources.push_back(mk("bf", "暴风资源", "https://bfzyapi.com/api.php/provide/vod"));

    const int want = argc > 1 ? std::atoi(argv[1]) : 3;  // 每个源看前 N 条
    for (const jy::Source& s : sources) {
        std::printf("===== %s %s\n", s.name.c_str(), s.api.c_str());
        const jy::VodPage page = jy::api_list(s, 0, 1);
        std::printf("  list ok=%d items=%zu err=%s\n", page.ok ? 1 : 0, page.items.size(), page.err.c_str());
        if (!page.ok) continue;
        for (int i = 0; i < want && i < int(page.items.size()); ++i) {
            jy::Vod v;
            if (!jy::api_detail(s, page.items[size_t(i)].id, v)) {
                std::printf("  [%d] %s detail FAILED\n", i, page.items[size_t(i)].name.c_str());
                continue;
            }
            std::printf("  [%d] %s routes=%zu\n", i, v.name.c_str(), v.routes.size());
            for (size_t r = 0; r < v.routes.size() && r < 3; ++r) {
                const jy::Route& rt = v.routes[r];
                if (rt.eps.empty()) {
                    std::printf("      route %s: 0 eps\n", rt.name.c_str());
                    continue;
                }
                const std::string& url = rt.eps[0].url;
                const jy::Stream st = jy::resolve_stream(url, std::string(), 9000);
                std::printf("      route %-10s ep0=%-8s kind=%d url=%s\n", rt.name.c_str(),
                            rt.eps[0].name.c_str(), st.kind,
                            url.size() > 100 ? url.substr(0, 100).c_str() : url.c_str());
                if (st.ok() && st.url != url)
                    std::printf("          -> 解析出 %s\n", st.url.substr(0, 110).c_str());
            }
        }
    }
    return 0;
}
