// 版本与发布信息：设置页的「检测更新」、安装器、CI 打 tag 都读这一份。
#pragma once

#define JY_VERSION "0.2.4"
#define JY_VERSION_RESOURCE 0,2,4,0
#define JY_REPO "sudoevolve/juying"
#define JY_RELEASES_URL "https://github.com/" JY_REPO "/releases/latest"
#define JY_RELEASES_API "https://api.github.com/repos/" JY_REPO "/releases/latest"

#ifndef RC_INVOKED
#include <array>
#include <limits>
#include <string>

namespace jy {

// GitHub latest 只返回正式版本；拒绝不完整或预发布标签，按数值比较三段版本。
inline bool is_newer_release(const std::string& candidate, const std::string& current) {
    auto parse = [](const std::string& text, std::array<unsigned, 3>& parts) {
        size_t pos = !text.empty() && (text[0] == 'v' || text[0] == 'V') ? 1 : 0;
        for (size_t part = 0; part < parts.size(); ++part) {
            if (pos >= text.size() || text[pos] < '0' || text[pos] > '9') return false;
            unsigned value = 0;
            while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
                const unsigned digit = unsigned(text[pos++] - '0');
                if (value > ((std::numeric_limits<unsigned>::max)() - digit) / 10) return false;
                value = value * 10 + digit;
            }
            parts[part] = value;
            if (part + 1 < parts.size() && (pos >= text.size() || text[pos++] != '.')) return false;
        }
        return pos == text.size();
    };
    std::array<unsigned, 3> next{}, installed{};
    return parse(candidate, next) && parse(current, installed) && next > installed;
}

} // namespace jy
#endif
