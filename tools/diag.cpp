// 诊断工具：把「列表 → 详情 → 剧集直链 → 探活」每一步单独跑一遍，把结果打到 stdout。
// 只在开发机用；不进 APK，也不被 GUI 依赖。
#define AINO_IMPLEMENTATION
#include "aino.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "api.h"
#include "douban.h"
#include "platform.h"

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "chart") {
        for (int tab = 0; tab < jy::kChartTabs; ++tab) {
            std::string err;
            const auto items = jy::chart_fetch(tab, err);
            std::printf("== tab %d %s: %zu 条 err=%s\n", tab, jy::chart_title(tab), items.size(),
                        err.c_str());
            for (size_t i = 0; i < items.size() && i < 3; ++i)
                std::printf("   %s | %s | %s | %.1f\n", items[i].name.c_str(), items[i].year.c_str(),
                            items[i].pic.c_str(), items[i].rate);
        }
        return 0;
    }
    auto mk = [](const char* key, const char* name, const char* api) {
        jy::Source s;
        s.key = key;
        s.name = name;
        s.api = api;
        return s;
    };
    std::vector<jy::Source> sources;
    sources.push_back(mk("lz", "量子资源", "https://cj.lziapi.com/api.php/provide/vod"));
    sources.push_back(mk("bf", "暴风资源", "https://bfzyapi.com/api.php/provide/vod"));
    sources.push_back(mk("wj", "无尽资源", "https://api.wujinapi.com/api.php/provide/vod"));
    sources.push_back(mk("gs", "光速资源", "https://api.guangsuapi.com/api.php/provide/vod"));
    sources.push_back(mk("jy", "金鹰资源", "https://jyzyapi.com/api.php/provide/vod"));
    sources.push_back(mk("ff", "非凡资源", "https://cj.ffzyapi.com/api.php/provide/vod"));
    sources.push_back(mk("md", "魔都资源", "https://caiji.moduapi.cc/api.php/provide/vod"));
    sources.push_back(mk("js", "极速资源", "https://jszyapi.com/api.php/provide/vod"));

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
