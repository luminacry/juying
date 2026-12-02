// 文本小工具：编码校验、HTML 清洗、切分。
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace jy {

inline bool valid_utf8(const std::string& s) {
    const auto* p = reinterpret_cast<const unsigned char*>(s.data());
    const auto* e = p + s.size();
    while (p < e) {
        const unsigned char c = *p;
        int n = 0;
        unsigned cp = 0;
        if (c < 0x80) { ++p; continue; }
        if ((c & 0xE0) == 0xC0) { n = 1; cp = c & 0x1F; }
        else if ((c & 0xF0) == 0xE0) { n = 2; cp = c & 0x0F; }
        else if ((c & 0xF8) == 0xF0) { n = 3; cp = c & 0x07; }
        else return false;
        if (p + n >= e) return false;
        for (int i = 1; i <= n; ++i) {
            if ((p[i] & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (p[i] & 0x3F);
        }
        if (n == 1 && cp < 0x80) return false;
        if (n == 2 && cp < 0x800) return false;
        if (n == 3 && cp < 0x10000) return false;
        if (cp > 0x10FFFF) return false;
        p += n + 1;
    }
    return true;
}

inline std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (b < e && space(s[b])) ++b;
    while (e > b && space(s[e - 1])) --e;
    return s.substr(b, e - b);
}

inline std::string lower_ascii(std::string s) {
    for (auto& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

inline bool starts_with(const std::string& s, const char* prefix) {
    const size_t n = std::char_traits<char>::length(prefix);
    return s.size() >= n && s.compare(0, n, prefix) == 0;
}

inline bool ends_with(const std::string& s, const char* suffix) {
    const size_t n = std::char_traits<char>::length(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

inline std::string replace_all(std::string s, const std::string& from, const std::string& to) {
    if (from.empty()) return s;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

// 简介里的 HTML：去标签、还原常见实体、压空白。
inline std::string strip_html(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    bool in_tag = false;
    for (size_t i = 0; i < in.size(); ++i) {
        const char c = in[i];
        if (c == '<') { in_tag = true; continue; }
        if (c == '>') { in_tag = false; out.push_back(' '); continue; }
        if (!in_tag) out.push_back(c);
    }
    out = replace_all(out, "&nbsp;", " ");
    out = replace_all(out, "&amp;", "&");
    out = replace_all(out, "&quot;", "\"");
    out = replace_all(out, "&#39;", "'");
    out = replace_all(out, "&apos;", "'");
    out = replace_all(out, "&lt;", "<");
    out = replace_all(out, "&gt;", ">");
    out = replace_all(out, "&ldquo;", "“");
    out = replace_all(out, "&rdquo;", "”");
    // 压缩连续空白（保留一个）
    std::string compact;
    compact.reserve(out.size());
    bool prev_space = false;
    for (char c : out) {
        const bool is_space = (c == ' ' || c == '\t' || c == '\r' || c == '\n');
        if (is_space) {
            if (!prev_space) compact.push_back(' ');
        } else {
            compact.push_back(c);
        }
        prev_space = is_space;
    }
    return trim(compact);
}

inline std::vector<std::string> split(const std::string& s, const std::string& sep) {
    std::vector<std::string> out;
    if (sep.empty()) { out.push_back(s); return out; }
    size_t pos = 0;
    for (;;) {
        const size_t nx = s.find(sep, pos);
        if (nx == std::string::npos) {
            out.push_back(s.substr(pos));
            break;
        }
        out.push_back(s.substr(pos, nx - pos));
        pos = nx + sep.size();
    }
    return out;
}

// 只保留汉字/字母/数字，用于跨源去重比对（"三体2023" → "三体"）。
inline std::string normalize_name(const std::string& s) {
    std::string out;
    const auto* p = reinterpret_cast<const unsigned char*>(s.data());
    const size_t n = s.size();
    for (size_t i = 0; i < n;) {
        const unsigned char c = p[i];
        if (c < 0x80) {
            if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
                out.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
            }
            ++i;
            continue;
        }
        int len = 1;
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        if (i + len > n) break;
        out.append(s, i, len);
        i += len;
    }
    return out;
}

// 去掉名字里的年份与常见后缀，做去重主键："三体2023" / "三体(2023)" → "三体"
inline std::string name_key(const std::string& s) {
    std::string t = s;
    // 去括号内容
    for (;;) {
        const size_t a = t.find_first_of("([【");
        if (a == std::string::npos) break;
        size_t b = t.find_first_of(")]】", a);
        if (b == std::string::npos) break;
        t.erase(a, b - a + 1);
    }
    std::string out;
    for (char c : t) {
        if (c >= '0' && c <= '9') continue;
        if (c == ' ' || c == '-' || c == ':') continue;
        out.push_back(c);
    }
    const std::string k = normalize_name(out);
    return k.empty() ? normalize_name(s) : k;
}

}  // namespace jy
