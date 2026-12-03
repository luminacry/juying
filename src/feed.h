// 在线源清单解析。
//
// 社区里流传的清单有四五种格式，而且隔几个月就换一次：
//   {"apis":[{"name","api"}]}                       maccms-source-checker
//   {"sources":[{"name","url"}]}                    LibreTV 订阅
//   {"data":[{"name","api","uptime","rating"}]}     ziyuanzhan 监控平台
//   {"sites":[{"name","api","type":3}]}            TVBox 配置
//   {"api_site":{"key":{"name","api"}}}            MoonTV 聚合
// 与其给每种格式写一个分支（新格式出来就得改代码），这里做结构无关的
// 递归遍历：任何对象只要带一个「长得像采集接口」的字符串字段，就当成一条源。
#pragma once

#include <string>
#include <vector>

namespace jy {

struct FeedSite {
    std::string name;
    std::string api;
    int uptime = -1;         // 清单自带的可用率（百分比），没有则 -1
    double rating = 0.0;     // 清单自带评分
    int response_ms = -1;    // 清单自带的响应耗时
    bool marked_down = false;  // 清单明确标了 status=down
};

struct FeedLink {
    std::string name;
    std::string url;
};

// 读取目录表格中的订阅链接；返回的配置 URL 需继续解析，不能作为采集接口使用。
std::vector<FeedLink> parse_feed_catalog(const std::string& body);

// 判断是不是苹果CMS 采集接口（不是 .js/.py 的爬虫规则，也不是 m3u8 播放地址）
bool looks_like_cms_api(const std::string& url);

// 取主机名（小写），用于跨清单去重
std::string host_of(const std::string& url);

// 解析任意结构的清单。解析不出任何条目时 err 非空。
std::vector<FeedSite> parse_feed(const std::string& body, std::string& err);

// 去重 + 排序：清单自带健康信息的优先，然后可用率、评分、响应耗时。
// 同一主机只留一条（不同清单常把同一个站换个名字重复收录）。
std::vector<FeedSite> merge_sites(std::vector<FeedSite> sites, size_t limit, int* dup_dropped = nullptr);

}  // namespace jy
