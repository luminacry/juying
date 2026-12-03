#include "douban.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include "platform.h"

namespace jy {
Resp http_get_text(const std::string&, int, const std::string&) {
    Resp response;
    response.err = "network disabled in parser regression test";
    return response;
}
}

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
    const auto page = jy::parse_douban_collection(
        R"({"start":0,"count":2,"total":41,"subject_collection_items":[
          {"id":"movie-1","title":"封面对象电影","cover":{"url":"https://img.example/poster.jpg","width":1080,"height":1350},"rating":{"value":8.2},"year":"2026","type":"movie"},
          {"id":"movie-2","title":"旧格式电影","pic":{"large":"https://img.example/large.jpg","normal":"https://img.example/normal.jpg"},"rating":{"value":7.1}}
        ]})",
        "movie_latest", 0, 2, err);
    check(err.empty() && page.items.size() == 2, "parse current Rexxar movie page");
    check(!page.items.empty() && page.items[0].pic == "https://img.example/poster.jpg",
          "parse current cover.url poster");
    check(page.items.size() > 1 && page.items[1].pic == "https://img.example/large.jpg",
          "preserve legacy pic.large poster");
    check(page.more, "preserve paging metadata");
    check(!page.items.empty() && page.items[0].badge == "电影" && page.items[0].year == "2026",
          "preserve movie metadata");
    const auto invalid = jy::parse_douban_collection("not json", "movie_latest", 0, 20, err);
    check(invalid.items.empty() && !err.empty(), "reject invalid page");

    for (int i = 1; i < argc; ++i) {
        std::ifstream file(argv[i], std::ios::binary);
        const std::string body((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        const auto live = jy::parse_douban_collection(body, "movie_latest", 0, 21, err);
        const size_t with_covers = static_cast<size_t>(std::count_if(
            live.items.begin(), live.items.end(), [](const jy::ChartItem& item) { return !item.pic.empty(); }));
        std::printf("FILE %s: %zu/%zu movie covers\n", argv[i], with_covers, live.items.size());
        check(live.items.size() >= 10 && with_covers >= 10, "live movie collection has poster URLs");
    }
    std::printf("Douban checks: %s\n", failures ? "FAILED" : "PASS");
    return failures ? 1 : 0;
}
