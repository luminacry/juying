#include "feed.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

namespace {
int failures = 0;
void check(bool ok, const char* label) {
    if (!ok) {
        ++failures;
        std::printf("FAIL %s\n", label);
    }
}
}

int main(int argc, char** argv) {
    std::string err;
    const auto links = jy::parse_feed_catalog(
        R"(<tr data-url="https://config.example/box.json?a=1&amp;b=2"><td class="td-name"><b>Test &amp; TV</b></td></tr>
        <tr data-url='https://config.example/box.json?a=1&amp;b=2'></tr>
        <tr data-url='javascript:alert(1)'></tr><tr data-url='file:///config.json'></tr>
        <tr data-url='https://'></tr><tr data-url='https://bad.example/a b'></tr>
        <tr data-url='https://cms.example/api.php/provide/vod'><td class='td-name'>CMS</td></tr>)");
    check(links.size() == 2, "catalog validates and deduplicates links");
    check(!links.empty() && links[0].url == "https://config.example/box.json?a=1&b=2", "attribute entities");
    check(!links.empty() && links[0].name == "Test & TV", "catalog names");
    auto sites = jy::parse_feed(R"({"sites":[
        // URL slashes and comments inside strings must survive.
        {"name":"CMS // name","api":"https://cms.example/api.php/provide/vod",},
        {"api":"https://bad.example/spider.jar"},
        {"api":"https://bad.example/channel.m3u"},
        {"api":"https://bad.example/box.json"},
        {"api":"https://bad.example/proxy/search"},
    ],/* trailing */})", err);
    check(err.empty() && sites.size() == 1, "commented TVBox config only imports CMS");
    check(!sites.empty() && sites[0].name == "CMS // name", "comment characters in strings survive");
    check(jy::parse_feed("<html>bad</html>", err).empty() && !err.empty(), "invalid config rejected");
    check(jy::parse_feed("{/*unterminated", err).empty(), "unterminated comment rejected");
    const auto merged = jy::merge_sites({{"first", "https://cms.example/api.php"},
                                         {"again", "https://cms.example/api.php/provide/vod"}}, 32);
    check(merged.size() == 1, "deduplicate CMS hosts");
    for (int i = 1; i < argc; ++i) {
        std::ifstream f(argv[i], std::ios::binary);
        const std::string body((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (body.find("data-url=") != std::string::npos) {
            const auto catalog = jy::parse_feed_catalog(body);
            std::printf("FILE %s: %zu links\n", argv[i], catalog.size());
            check(catalog.size() >= 90, "live catalog parses valid configured links");
            continue;
        }
        sites = jy::parse_feed(body, err);
        std::printf("FILE %s: %zu CMS sources\n", argv[i], sites.size());
        for (const auto& site : sites) std::printf("%s\t%s\n", site.name.c_str(), site.api.c_str());
    }
    std::printf("Feed checks: %s\n", failures ? "FAILED" : "PASS");
    return failures ? 1 : 0;
}
