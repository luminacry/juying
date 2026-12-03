// Linux 平台实现：libcurl 取数、libjpeg/libpng 解码、xdg-open 拉起播放器。
//
// 为什么不用 aino 的 Image::load：它走 dlopen 的 gdk-pixbuf，很多纯 CLI 桌面
// 环境没这个库；这里直接链 libjpeg/libpng，依赖更明确。
#include <curl/curl.h>
#include <iconv.h>
#include <jpeglib.h>
#include <png.h>

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "platform.h"
#include "text.h"

namespace jy {
namespace {

struct CurlGlobal {
    CurlGlobal() { curl_global_init(CURL_GLOBAL_DEFAULT); }
    ~CurlGlobal() { curl_global_cleanup(); }
};
CurlGlobal& curl_global() {
    static CurlGlobal g;
    return g;
}

struct Sink {
    std::vector<uint8_t>* out = nullptr;
    size_t max_bytes = 0;
    bool truncated = false;
};

size_t write_cb(char* ptr, size_t size, size_t nmemb, void* user) {
    auto* s = static_cast<Sink*>(user);
    const size_t n = size * nmemb;
    if (s->max_bytes && s->out->size() + n > s->max_bytes) {
        s->truncated = true;
        return 0;   // 够了，主动中断
    }
    s->out->insert(s->out->end(), reinterpret_cast<uint8_t*>(ptr),
                   reinterpret_cast<uint8_t*>(ptr) + n);
    return n;
}

size_t header_cb(char*, size_t size, size_t nmemb, void*) { return size * nmemb; }

struct FetchResult {
    bool ok = false;
    int status = 0;
    std::string err;
};

FetchResult fetch(const std::string& url, std::vector<uint8_t>& body, int timeout_ms,
                  const std::string& referer, const char* range, size_t max_bytes) {
    curl_global();
    FetchResult r;
    CURL* h = curl_easy_init();
    if (!h) {
        r.err = "curl 初始化失败";
        return r;
    }
    Sink sink;
    sink.out = &body;
    sink.max_bytes = max_bytes;

    curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Accept: */*");
    headers = curl_slist_append(headers, "Accept-Language: zh-CN,zh;q=0.9");
    std::string ref;
    if (!referer.empty()) {
        ref = "Referer: " + referer;
        headers = curl_slist_append(headers, ref.c_str());
    }
    std::string rng;
    if (range && *range) {
        rng = std::string("Range: ") + range;
        headers = curl_slist_append(headers, rng.c_str());
    }

    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(h, CURLOPT_USERAGENT,
                     "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
                     "Chrome/120.0.0.0 Safari/537.36");
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, long(std::max(3000, timeout_ms)));
    curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, long(std::max(3000, timeout_ms)));
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, "");   // 让它自己解 gzip/deflate
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(h, CURLOPT_HEADERFUNCTION, header_cb);
    // 采集站多是 http 跳 https，证书按系统 CA
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 2L);

    const CURLcode rc = curl_easy_perform(h);
    long code = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
    r.status = int(code);
    if (rc == CURLE_OK || (rc == CURLE_WRITE_ERROR && sink.truncated)) {
        r.ok = code >= 200 && code < 300;
        if (!r.ok) r.err = "HTTP " + std::to_string(code);
    } else {
        r.err = curl_easy_strerror(rc);
    }
    curl_slist_free_all(headers);
    curl_easy_cleanup(h);
    return r;
}

// GBK 页面转 UTF-8（采集站还有不少 GBK）。iconv 在 glibc 里，不用额外依赖。
std::string to_utf8(const std::vector<uint8_t>& raw) {
    std::string body(reinterpret_cast<const char*>(raw.data()), raw.size());
    if (body.empty() || valid_utf8(body)) return body;
    iconv_t cd = iconv_open("UTF-8", "GB18030");
    if (cd == (iconv_t)-1) return body;
    std::string out;
    out.resize(body.size() * 2 + 16);
    char* in_ptr = const_cast<char*>(body.data());
    size_t in_left = body.size();
    char* out_ptr = out.data();
    size_t out_left = out.size();
    while (in_left > 0) {
        const size_t rc = iconv(cd, &in_ptr, &in_left, &out_ptr, &out_left);
        if (rc == size_t(-1)) {
            if (errno == E2BIG) {
                const size_t used = out.size() - out_left;
                out.resize(out.size() * 2);
                out_ptr = out.data() + used;
                out_left = out.size() - used;
                continue;
            }
            // 非法字节：塞一个替换字符，跳过 1 字节继续
            if (out_left < 3) {
                const size_t used = out.size() - out_left;
                out.resize(out.size() * 2);
                out_ptr = out.data() + used;
                out_left = out.size() - used;
            }
            *out_ptr++ = '?';
            out_left -= 1;
            ++in_ptr;
            --in_left;
        }
    }
    out.resize(out.size() - out_left);
    iconv_close(cd);
    return out;
}

void downscale(RawImage& img, int max_width) {
    if (max_width <= 0 || img.w <= max_width) return;
    const int nw = max_width;
    const int nh = std::max(1, int(double(img.h) * nw / img.w));
    std::vector<uint8_t> dst(size_t(nw) * size_t(nh) * 4u);
    const double sx = double(img.w) / nw, sy = double(img.h) / nh;
    for (int y = 0; y < nh; ++y) {
        const int y0 = int(y * sy);
        for (int x = 0; x < nw; ++x) {
            const int x0 = int(x * sx);
            const uint8_t* s = &img.rgba[(size_t(y0) * img.w + x0) * 4u];
            uint8_t* d = &dst[(size_t(y) * nw + x) * 4u];
            d[0] = s[0];
            d[1] = s[1];
            d[2] = s[2];
            d[3] = s[3];
        }
    }
    img.w = nw;
    img.h = nh;
    img.rgba.swap(dst);
}

struct JpegErr {
    jpeg_error_mgr pub;
    jmp_buf jump;
};

void jpeg_fail(j_common_ptr cinfo) {
    auto* e = reinterpret_cast<JpegErr*>(cinfo->err);
    longjmp(e->jump, 1);
}

bool decode_jpeg(const std::vector<uint8_t>& bytes, RawImage& out) {
    jpeg_decompress_struct cinfo{};
    JpegErr err{};
    cinfo.err = jpeg_std_error(&err.pub);
    err.pub.error_exit = jpeg_fail;
    if (setjmp(err.jump)) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, bytes.data(), static_cast<unsigned long>(bytes.size()));
    jpeg_read_header(&cinfo, TRUE);
    // libjpeg-turbo 支持直接吐 RGB（老 libjpeg 需要 JCS_RGB + 自己展开）
    cinfo.out_color_space = JCS_RGB;
    jpeg_start_decompress(&cinfo);
    const int w = int(cinfo.output_width), h = int(cinfo.output_height);
    if (w <= 0 || h <= 0) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }
    out.w = w;
    out.h = h;
    out.rgba.assign(size_t(w) * size_t(h) * 4u, 255);
    std::vector<uint8_t> row(size_t(w) * 3u);
    while (cinfo.output_scanline < cinfo.output_height) {
        JSAMPROW p = row.data();
        jpeg_read_scanlines(&cinfo, &p, 1);
        const size_t y = cinfo.output_scanline - 1;
        uint8_t* d = &out.rgba[y * size_t(w) * 4u];
        for (int x = 0; x < w; ++x) {
            d[size_t(x) * 4u + 0] = row[size_t(x) * 3u + 0];
            d[size_t(x) * 4u + 1] = row[size_t(x) * 3u + 1];
            d[size_t(x) * 4u + 2] = row[size_t(x) * 3u + 2];
        }
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    return true;
}

bool decode_png(const std::vector<uint8_t>& bytes, RawImage& out) {
    png_image image;
    std::memset(&image, 0, sizeof image);
    image.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_memory(&image, bytes.data(), bytes.size())) return false;
    image.format = PNG_FORMAT_RGBA;
    out.w = int(image.width);
    out.h = int(image.height);
    out.rgba.resize(PNG_IMAGE_SIZE(image));
    const bool ok = png_image_finish_read(&image, nullptr, out.rgba.data(), 0, nullptr) != 0;
    png_image_free(&image);
    return ok;
}

std::string find_exe(const char* name) {
    const char* path = std::getenv("PATH");
    if (!path) return std::string();
    std::string p(path);
    size_t pos = 0;
    while (pos <= p.size()) {
        const size_t e = p.find(':', pos);
        const std::string dir = p.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        if (!dir.empty()) {
            const std::string full = dir + "/" + name;
            if (access(full.c_str(), X_OK) == 0) return full;
        }
        if (e == std::string::npos) break;
        pos = e + 1;
    }
    return std::string();
}

void spawn(const std::vector<std::string>& args) {
    if (args.empty()) return;
    std::vector<char*> argv;
    argv.reserve(args.size() + 1);
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    const pid_t pid = fork();
    if (pid == 0) {
        setsid();
        execvp(argv[0], argv.data());
        _exit(127);
    }
}

}  // namespace

Resp http_get_text(const std::string& url, int timeout_ms, const std::string& referer) {
    Resp r;
    std::vector<uint8_t> raw;
    const FetchResult f = fetch(url, raw, timeout_ms, referer, nullptr, 32u << 20);
    r.status = f.status;
    if (!f.ok) {
        r.err = f.err.empty() ? "连接失败" : f.err;
        return r;
    }
    r.body = to_utf8(raw);
    if (r.body.empty()) r.err = "空响应";
    return r;
}

bool http_get_bytes(const std::string& url, std::vector<uint8_t>& out, int timeout_ms,
                    const std::string& referer) {
    out.clear();
    const FetchResult f = fetch(url, out, timeout_ms, referer, nullptr, 24u << 20);
    return f.ok && !out.empty();
}

int probe_url(const std::string& url, int timeout_ms, const std::string& referer) {
    std::vector<uint8_t> body;
    const FetchResult f = fetch(url, body, timeout_ms, referer, "bytes=0-2047", 4096);
    if (!f.ok && f.status == 0) return 0;
    if (f.status < 200 || f.status >= 400 || body.empty()) return 0;
    std::string head(body.begin(), body.begin() + std::min<size_t>(body.size(), 512));
    std::string low = head;
    for (char& c : low) c = char(std::tolower(static_cast<unsigned char>(c)));
    size_t i = 0;
    while (i < head.size() && (head[i] == '\xEF' || head[i] == '\xBB' || head[i] == '\xBF' ||
                               head[i] == '\r' || head[i] == '\n' || head[i] == ' '))
        ++i;
    if (head.compare(i, 7, "#EXTM3U") == 0) return 1;
    if (low.find("#extinf") != std::string::npos) return 1;
    if (head[0] == '<') return 2;
    if (low.find("<head") != std::string::npos || low.find("<meta") != std::string::npos) return 2;
    if (body.size() > 12 && std::memcmp(body.data() + 4, "ftyp", 4) == 0) return 1;
    if (head.size() >= 3 && head.compare(0, 3, "FLV") == 0) return 1;
    if (static_cast<unsigned char>(head[0]) == 0x47) return 1;
    return 2;
}

bool url_reachable(const std::string& url, int timeout_ms, const std::string& referer) {
    std::vector<uint8_t> body;
    const FetchResult f = fetch(url, body, timeout_ms, referer, "bytes=0-1023", 2048);
    return f.status >= 200 && f.status < 400 && !body.empty();
}

bool decode_image(const std::vector<uint8_t>& bytes, int max_width, RawImage& out) {
    if (bytes.size() < 8) return false;
    bool ok = false;
    if (bytes[0] == 0xFF && bytes[1] == 0xD8) ok = decode_jpeg(bytes, out);
    else if (bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G')
        ok = decode_png(bytes, out);
    if (!ok || !out.ok()) {
        out = RawImage();
        return false;
    }
    downscale(out, max_width);
    return out.ok();
}

std::string launch_player(const std::string& url, const std::string& custom_player,
                          const std::string& referer) {
    struct Cand {
        const char* exe;
        const char* label;
        const char* ref_flag;   // 为空表示不会带 Referer
    };
    static const Cand kCands[] = {
        {"vlc", "VLC", "--http-referrer="},
        {"mpv", "mpv", "--referrer="},
        {"celluloid", "Celluloid", "--mpv-referrer="},
        {"smplayer", "SMPlayer", nullptr},
    };
    std::string exe;
    std::string label;
    std::string flag;
    if (!custom_player.empty() && access(custom_player.c_str(), X_OK) == 0) {
        exe = custom_player;
        label = "自定义播放器";
    }
    if (exe.empty()) {
        for (const auto& c : kCands) {
            const std::string p = find_exe(c.exe);
            if (p.empty()) continue;
            exe = p;
            label = c.label;
            if (c.ref_flag) flag = c.ref_flag;
            break;
        }
    }
    if (exe.empty()) {
        spawn({"xdg-open", url});
        return std::string();
    }
    std::vector<std::string> args{exe};
    if (!referer.empty() && !flag.empty()) args.push_back(flag + referer);
    args.push_back(url);
    spawn(args);
    return label;
}

bool open_external(const std::string& url) {
    spawn({"xdg-open", url});
    return true;
}

std::string data_dir() {
    std::string dir;
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) dir = xdg;
    else if (const char* home = std::getenv("HOME"); home && *home) dir = std::string(home) + "/.local/share";
    else dir = "/tmp";
    dir += "/JuYing";
    // 递归建目录
    std::string cur;
    for (size_t i = 0; i <= dir.size(); ++i) {
        if (i == dir.size() || dir[i] == '/') {
            if (!cur.empty()) mkdir(cur.c_str(), 0755);
        }
        if (i < dir.size()) cur.push_back(dir[i]);
    }
    return dir;
}

std::string url_encode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        const bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                          c == '-' || c == '_' || c == '.' || c == '~';
        if (safe) out.push_back(char(c));
        else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 0x0F]);
        }
    }
    return out;
}

void platform_init(void*) {}

bool set_clipboard(const std::string&) { return false; }

bool window_enable_frameless() { return false; }
bool window_is_frameless() { return false; }
void window_set_drag_region(float, float, const std::vector<DragExcludeRect>&) {}
void window_minimize() {}
void window_toggle_maximize() {}
bool window_is_maximized() { return false; }
void window_close_native() {}
std::string pick_ui_font(bool) { return std::string(); }
std::string detect_player_label(const std::string& custom_player) {
    if (!custom_player.empty() && access(custom_player.c_str(), X_OK) == 0) return "外部播放器";
    for (const char* name : {"vlc", "mpv", "celluloid", "smplayer"})
        if (!find_exe(name).empty()) return name;
    return std::string();
}

}  // namespace jy
