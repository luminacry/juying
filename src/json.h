// 极简 JSON 解析器 —— 只服务采集站返回，够用即止。
// 不追求完整 JSON 规范：容忍 BOM、容忍顶层尾随垃圾、限制递归深度。
#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace jy {

struct JVal {
    enum class T { Null, Bool, Num, Str, Arr, Obj };

    T t = T::Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<JVal> arr;
    std::vector<std::pair<std::string, JVal>> obj;

    bool is_obj() const { return t == T::Obj; }
    bool is_arr() const { return t == T::Arr; }
    bool valid() const { return t != T::Null; }

    const JVal* find(const char* key) const {
        if (t != T::Obj) return nullptr;
        for (const auto& kv : obj)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }

    static std::string num_to_str(double v);

    // 取字符串；数字也转成字符串（部分站把 id 写成数字）
    std::string s(const char* key, const std::string& def = std::string()) const {
        const JVal* v = find(key);
        if (!v) return def;
        if (v->t == T::Str) return v->str;
        if (v->t == T::Num) return num_to_str(v->num);
        if (v->t == T::Bool) return v->b ? "1" : "0";
        return def;
    }

    double n(const char* key, double def = 0.0) const {
        const JVal* v = find(key);
        if (!v) return def;
        if (v->t == T::Num) return v->num;
        if (v->t == T::Str) {
            char* end = nullptr;
            const double d = std::strtod(v->str.c_str(), &end);
            return (end && end != v->str.c_str()) ? d : def;
        }
        return def;
    }

    int i(const char* key, int def = 0) const {
        return static_cast<int>(n(key, static_cast<double>(def)));
    }

    const std::vector<JVal>& list() const {
        static const std::vector<JVal> kEmpty;
        return t == T::Arr ? arr : kEmpty;
    }
};

inline std::string JVal::num_to_str(double v) {
    if (!std::isfinite(v)) return "0";
    if (v == std::floor(v) && std::fabs(v) < 1e15) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%lld", static_cast<long long>(v));
        return buf;
    }
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.10g", v);
    return buf;
}

namespace detail {

struct Parser {
    const char* p = nullptr;
    const char* e = nullptr;
    bool bad = false;

    void skip_ws() {
        while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
    }

    static void put_utf8(std::string& out, unsigned cp) {
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool hex4(unsigned& out) {
        if (e - p < 4) return false;
        unsigned v = 0;
        for (int k = 0; k < 4; ++k) {
            const char c = p[k];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= unsigned(c - '0');
            else if (c >= 'a' && c <= 'f') v |= unsigned(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= unsigned(c - 'A' + 10);
            else return false;
        }
        p += 4;
        out = v;
        return true;
    }

    std::string parse_string() {
        std::string out;
        if (p >= e || *p != '"') { bad = true; return out; }
        ++p;
        while (p < e) {
            const char c = *p;
            if (c == '"') { ++p; return out; }
            if (c == '\\') {
                ++p;
                if (p >= e) break;
                const char esc = *p++;
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        unsigned cp = 0;
                        if (!hex4(cp)) { bad = true; return out; }
                        if (cp >= 0xD800 && cp <= 0xDBFF && e - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                            const char* save = p;
                            p += 2;
                            unsigned lo = 0;
                            if (hex4(lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            } else {
                                p = save;
                            }
                        }
                        put_utf8(out, cp);
                        break;
                    }
                    default: out.push_back(esc); break;
                }
                continue;
            }
            out.push_back(c);
            ++p;
        }
        bad = true;
        return out;
    }

    JVal parse_value(int depth) {
        JVal v;
        if (depth > 64) { bad = true; return v; }
        skip_ws();
        if (p >= e) { bad = true; return v; }
        const char c = *p;
        if (c == '{') {
            v.t = JVal::T::Obj;
            ++p;
            skip_ws();
            if (p < e && *p == '}') { ++p; return v; }
            while (p < e) {
                skip_ws();
                std::string key = parse_string();
                if (bad) return v;
                skip_ws();
                if (p >= e || *p != ':') { bad = true; return v; }
                ++p;
                JVal item = parse_value(depth + 1);
                if (bad) return v;
                v.obj.emplace_back(std::move(key), std::move(item));
                skip_ws();
                if (p < e && *p == ',') { ++p; continue; }
                if (p < e && *p == '}') { ++p; return v; }
                bad = true;
                return v;
            }
            bad = true;
            return v;
        }
        if (c == '[') {
            v.t = JVal::T::Arr;
            ++p;
            skip_ws();
            if (p < e && *p == ']') { ++p; return v; }
            while (p < e) {
                JVal item = parse_value(depth + 1);
                if (bad) return v;
                v.arr.push_back(std::move(item));
                skip_ws();
                if (p < e && *p == ',') { ++p; continue; }
                if (p < e && *p == ']') { ++p; return v; }
                bad = true;
                return v;
            }
            bad = true;
            return v;
        }
        if (c == '"') {
            v.t = JVal::T::Str;
            v.str = parse_string();
            return v;
        }
        if (e - p >= 4 && std::string(p, p + 4) == "true") { p += 4; v.t = JVal::T::Bool; v.b = true; return v; }
        if (e - p >= 5 && std::string(p, p + 5) == "false") { p += 5; v.t = JVal::T::Bool; v.b = false; return v; }
        if (e - p >= 4 && std::string(p, p + 4) == "null") { p += 4; return v; }
        {
            char* end = nullptr;
            const double d = std::strtod(p, &end);
            if (end && end != p) {
                v.t = JVal::T::Num;
                v.num = d;
                p = end;
                return v;
            }
        }
        bad = true;
        return v;
    }
};

}  // namespace detail

inline bool json_parse(const std::string& text, JVal& out, std::string* err = nullptr) {
    const char* begin = text.data();
    const char* end = begin + text.size();
    if (text.size() >= 3 && static_cast<unsigned char>(begin[0]) == 0xEF &&
        static_cast<unsigned char>(begin[1]) == 0xBB && static_cast<unsigned char>(begin[2]) == 0xBF) {
        begin += 3;
    }
    detail::Parser ps;
    ps.p = begin;
    ps.e = end;
    out = ps.parse_value(0);
    if (ps.bad) {
        if (err) *err = "JSON 解析失败（偏移 " + std::to_string(ps.p - begin) + "）";
        out = JVal();
        return false;
    }
    return true;
}

}  // namespace jy
