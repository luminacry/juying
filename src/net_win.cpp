// 桌面平台实现：WinHTTP 取数、WIC 解码、系统播放器拉起。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include <string>
#include <vector>

#include "aino.hpp"
#include "platform.h"
#include "text.h"

namespace jy {
namespace {

std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    int need = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(need), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), need);
    return w;
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return std::string();
    int need = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(need), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), need, nullptr, nullptr);
    return s;
}

// 采集站有的返回 GBK；非合法 UTF-8 时按 936 转一次。
std::string to_utf8(const std::vector<uint8_t>& raw) {
    std::string body(reinterpret_cast<const char*>(raw.data()), raw.size());
    if (body.empty() || valid_utf8(body)) return body;
    const int need = MultiByteToWideChar(936, 0, body.data(), int(body.size()), nullptr, 0);
    if (need <= 0) return body;
    std::wstring w(size_t(need), L'\0');
    MultiByteToWideChar(936, 0, body.data(), int(body.size()), w.data(), need);
    return narrow(w);
}

struct HttpHandle {
    HINTERNET h = nullptr;
    ~HttpHandle() { if (h) WinHttpCloseHandle(h); }
};

// WinHTTP 只吃 ASCII 的 URL：中文路径（采集站大量存在）必须先转义
std::string escape_url(const std::string& url) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(url.size() + 16);
    for (unsigned char c : url) {
        if (c >= 0x80 || c == ' ') {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 0x0F]);
        } else {
            out.push_back(char(c));
        }
    }
    return out;
}

bool http_fetch(const std::string& url, std::vector<uint8_t>& body, int timeout_ms, int& status, std::string& err,
                const wchar_t* extra_headers = nullptr, size_t max_bytes = 32u << 20) {
    body.clear();
    status = 0;
    err.clear();

    const std::wstring wurl = widen(escape_url(url));
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof parts;
    parts.dwSchemeLength = DWORD(-1);
    parts.dwHostNameLength = DWORD(-1);
    parts.dwUrlPathLength = DWORD(-1);
    parts.dwExtraInfoLength = DWORD(-1);
    if (!WinHttpCrackUrl(wurl.c_str(), DWORD(wurl.size()), 0, &parts)) {
        err = "URL 无法解析";
        return false;
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring target(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (parts.dwExtraInfoLength) target.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    if (target.empty()) target = L"/";
    const bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;

    HttpHandle session;
    session.h = WinHttpOpen(L"JuYing/1.0 (Windows)", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) session.h = WinHttpOpen(L"JuYing/1.0 (Windows)", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) { err = "无法创建会话"; return false; }

    const DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(session.h, WINHTTP_OPTION_REDIRECT_POLICY, const_cast<DWORD*>(&redirect), sizeof redirect);
    WinHttpSetTimeouts(session.h, timeout_ms, timeout_ms, timeout_ms, timeout_ms);

    HttpHandle conn;
    conn.h = WinHttpConnect(session.h, host.c_str(), parts.nPort, 0);
    if (!conn.h) { err = "连接失败"; return false; }

    HttpHandle req;
    req.h = WinHttpOpenRequest(conn.h, L"GET", target.c_str(), nullptr, WINHTTP_NO_REFERER,
                               WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
    if (!req.h) { err = "请求创建失败"; return false; }

    std::wstring headers =
        L"Accept: */*\r\nAccept-Language: zh-CN,zh;q=0.9\r\n"
        L"User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
        L"Chrome/120.0.0.0 Safari/537.36\r\n";
    if (extra_headers) headers += extra_headers;
    if (!WinHttpSendRequest(req.h, headers.c_str(), DWORD(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        err = "发送失败（" + std::to_string(GetLastError()) + "）";
        return false;
    }
    if (!WinHttpReceiveResponse(req.h, nullptr)) {
        err = "接收失败（" + std::to_string(GetLastError()) + "）";
        return false;
    }
    DWORD code = 0;
    DWORD len = sizeof code;
    WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &code, &len, WINHTTP_NO_HEADER_INDEX);
    status = int(code);

    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req.h, &avail)) break;
        if (avail == 0) break;
        const size_t off = body.size();
        body.resize(off + avail);
        DWORD got = 0;
        if (!WinHttpReadData(req.h, body.data() + off, avail, &got)) {
            body.resize(off);
            break;
        }
        body.resize(off + got);
        if (got == 0) break;
        if (body.size() >= max_bytes) {
            if (body.size() > max_bytes) body.resize(max_bytes);
            break;
        }
    }
    if (body.empty() && status == 0) { err = "空响应"; return false; }
    return true;
}

std::string file_exists(const std::wstring& path) {
    const DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) return std::string();
    return narrow(path);
}

std::string first_existing(std::initializer_list<const wchar_t*> candidates) {
    for (const wchar_t* c : candidates) {
        const std::string hit = file_exists(c);
        if (!hit.empty()) return hit;
    }
    return std::string();
}

// 简单盒式缩小：只在目标宽度明显小于原图时使用。
void downscale(RawImage& img, int max_width) {
    if (max_width <= 0 || img.w <= max_width) return;
    const int nw = max_width;
    const int nh = int(std::lround(double(img.h) * double(nw) / double(img.w)));
    if (nh <= 0) return;
    std::vector<uint8_t> dst(size_t(nw) * size_t(nh) * 4u);
    const double sx = double(img.w) / double(nw);
    const double sy = double(img.h) / double(nh);
    for (int y = 0; y < nh; ++y) {
        const int y0 = int(y * sy), y1 = std::min(img.h, std::max(y0 + 1, int((y + 1) * sy)));
        for (int x = 0; x < nw; ++x) {
            const int x0 = int(x * sx), x1 = std::min(img.w, std::max(x0 + 1, int((x + 1) * sx)));
            unsigned acc[4] = {0, 0, 0, 0};
            unsigned n = 0;
            for (int yy = y0; yy < y1; ++yy) {
                const uint8_t* row = img.rgba.data() + (size_t(yy) * size_t(img.w) + size_t(x0)) * 4u;
                for (int xx = x0; xx < x1; ++xx, row += 4) {
                    acc[0] += row[0]; acc[1] += row[1]; acc[2] += row[2]; acc[3] += row[3];
                    ++n;
                }
            }
            if (!n) n = 1;
            uint8_t* out = dst.data() + (size_t(y) * size_t(nw) + size_t(x)) * 4u;
            out[0] = uint8_t(acc[0] / n);
            out[1] = uint8_t(acc[1] / n);
            out[2] = uint8_t(acc[2] / n);
            out[3] = uint8_t(acc[3] / n);
        }
    }
    img.w = nw;
    img.h = nh;
    img.rgba.swap(dst);
}

}  // namespace

Resp http_get_text(const std::string& url, int timeout_ms, const std::string& referer) {
    // 本机常年挂着代理，偶发 TLS 断流/隧道失败很常见：传输层失败重试一次，
    // HTTP 4xx/5xx 不重试（那是服务端明确拒绝）。
    Resp r;
    for (int attempt = 0; attempt < 2; ++attempt) {
        std::vector<uint8_t> raw;
        r = Resp();
        std::wstring extra;
        if (!referer.empty()) extra = L"Referer: " + widen(referer) + L"\r\n";
        if (http_fetch(url, raw, timeout_ms, r.status, r.err,
                       extra.empty() ? nullptr : extra.c_str())) {
            r.body = to_utf8(raw);
            if (!r.ok() && r.err.empty()) r.err = "HTTP " + std::to_string(r.status);
            return r;
        }
        if (r.status != 0) return r;
        if (attempt == 0) Sleep(150);
    }
    if (r.err.empty()) r.err = "连接失败";
    return r;
}

bool http_get_bytes(const std::string& url, std::vector<uint8_t>& out, int timeout_ms,
                    const std::string& referer) {
    int status = 0;
    std::string err;
    std::wstring extra;
    if (!referer.empty()) extra = L"Referer: " + widen(referer) + L"\r\n";
    if (!http_fetch(url, out, timeout_ms, status, err, extra.empty() ? nullptr : extra.c_str()))
        return false;
    return status >= 200 && status < 300 && !out.empty();
}

int probe_url(const std::string& url, int timeout_ms, const std::string& referer) {
    std::vector<uint8_t> body;
    int status = 0;
    std::string err;
    std::wstring extra = L"Range: bytes=0-2047\r\n";
    if (!referer.empty()) extra += L"Referer: " + widen(referer) + L"\r\n";
    // 只要头 2KB：m3u8 的 #EXTM3U 和网页的 <head 都在开头。
    // 断流重试一次：代理抖动会让「其实能播」的线路被判死。
    if (!http_fetch(url, body, timeout_ms, status, err, extra.c_str(), 4096)) {
        Sleep(120);
        if (!http_fetch(url, body, timeout_ms, status, err, extra.c_str(), 4096)) return 0;
    }
    // 带 Referer 被判 403 的，有时不带反而能过（也有反过来的）；补一次裸探。
    if ((status == 403 || status == 401) && !referer.empty()) {
        body.clear();
        if (http_fetch(url, body, timeout_ms, status, err, L"Range: bytes=0-2047\r\n", 4096) &&
            status >= 200 && status < 400 && !body.empty()) {
            // 落到下面的分类逻辑
        } else {
            return 0;
        }
    }
    if (status < 200 || status >= 400) return 0;
    if (body.empty()) return 0;
    std::string head(body.begin(), body.begin() + std::min<size_t>(body.size(), 512));
    std::string low = head;
    for (char& c : low) c = char(std::tolower(static_cast<unsigned char>(c)));

    size_t i = 0;
    while (i < head.size() && (head[i] == '\xEF' || head[i] == '\xBB' || head[i] == '\xBF' ||
                               head[i] == '\r' || head[i] == '\n' || head[i] == ' '))
        ++i;
    if (head.compare(i, 7, "#EXTM3U") == 0) return 1;
    if (low.find("#extinf") != std::string::npos) return 1;
    if (head[0] == '<') return 2;   // <head> / <!doctype / <html 一律是网页
    if (low.find("<head") != std::string::npos || low.find("<meta") != std::string::npos) return 2;
    if (body.size() > 12 && std::memcmp(body.data() + 4, "ftyp", 4) == 0) return 1;
    if (head.size() >= 3 && head.compare(0, 3, "FLV") == 0) return 1;
    if (static_cast<unsigned char>(head[0]) == 0x47) return 1;
    return 2;   // 其它一律当网页：宁可说"解析不了"也别给播放器塞 HTML
}

bool url_reachable(const std::string& url, int timeout_ms, const std::string& referer) {
    std::vector<uint8_t> body;
    int status = 0;
    std::string err;
    std::wstring extra = L"Range: bytes=0-1023\r\n";
    if (!referer.empty()) extra += L"Referer: " + widen(referer) + L"\r\n";
    if (!http_fetch(url, body, timeout_ms, status, err, extra.c_str(), 2048)) return false;
    return status >= 200 && status < 400 && !body.empty();
}

bool decode_image(const std::vector<uint8_t>& bytes, int max_width, RawImage& out) {
    if (bytes.empty()) return false;
    // WIC 按内容判格式；仍给个 .jpg 后缀，避免个别解码器按扩展名挑容器。
    wchar_t dir[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, dir)) return false;
    static volatile LONG counter = 0;
    wchar_t path[MAX_PATH];
    std::swprintf(path, MAX_PATH, L"%sjy_%ld_%ld.jpg", dir,
                  long(GetCurrentProcessId()), long(InterlockedIncrement(&counter)));

    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool wrote = WriteFile(f, bytes.data(), DWORD(bytes.size()), &written, nullptr) != 0;
    CloseHandle(f);
    if (!wrote || written != bytes.size()) { DeleteFileW(path); return false; }

    // WIC 需要线程级 COM；下载线程没初始化过就补一个。
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool need_uninit = SUCCEEDED(com);

    aino::Image img;
    const bool loaded = img.load(narrow(path));
    DeleteFileW(path);
    if (need_uninit) CoUninitialize();
    if (!loaded || !img.valid()) return false;

    out.w = img.width;
    out.h = img.height;
    out.rgba = std::move(img.pixels);
    downscale(out, max_width);
    return out.ok();
}

std::string launch_player(const std::string& url, const std::string& custom_player,
                          const std::string& referer) {
    struct Candidate { const wchar_t* path; const wchar_t* label; bool needs_flag; };
    static const Candidate kCandidates[] = {
        {L"C:\\Program Files\\DAUM\\PotPlayer\\PotPlayerMini64.exe", L"PotPlayer", false},
        {L"C:\\Program Files (x86)\\DAUM\\PotPlayer\\PotPlayerMini.exe", L"PotPlayer", false},
        {L"C:\\Program Files\\VideoLAN\\VLC\\vlc.exe", L"VLC", true},
        {L"C:\\Program Files (x86)\\VideoLAN\\VLC\\vlc.exe", L"VLC", true},
        {L"C:\\Program Files\\mpv\\mpv.exe", L"mpv", false},
        {L"C:\\Program Files\\mpv.net\\mpvnet.exe", L"mpv.net", false},
    };

    std::wstring exe;
    std::wstring label;
    if (!custom_player.empty()) {
        const std::string hit = file_exists(widen(custom_player));
        if (!hit.empty()) {
            exe = widen(hit);
            label = L"自定义播放器";
        }
    }
    if (exe.empty()) {
        for (const auto& c : kCandidates) {
            if (!file_exists(c.path).empty()) {
                exe = c.path;
                label = c.label;
                break;
            }
        }
    }
    if (exe.empty()) return std::string();

    // 很多 CDN 靠 Referer 防盗链：能把来源页带上就带上；若用户设了倍速一并传入（VLC / mpv）
    std::wstring args;
    const std::wstring wref = widen(referer);
    const float spd = playback_speed();
    const bool custom_spd = (spd < 0.99f || spd > 1.01f);
    wchar_t spdbuf[32] = {};
    if (custom_spd) std::swprintf(spdbuf, 32, L"%.2f", spd);
    const bool is_vlc = label == L"VLC";
    const bool is_mpv = label == L"mpv";
    if (is_vlc) {
        args += L"--no-video-title-show ";
        if (custom_spd) args += std::wstring(L"--rate=") + spdbuf + L" ";
        if (!wref.empty()) args += L"--http-referrer=\"" + wref + L"\" ";
    } else if (is_mpv) {
        if (custom_spd) args += std::wstring(L"--speed=") + spdbuf + L" ";
        if (!wref.empty()) args += L"--referrer=\"" + wref + L"\" ";
    }
    args += L"\"" + widen(url) + L"\"";
    const HINSTANCE r = ShellExecuteW(nullptr, L"open", exe.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(r) <= 32) return std::string();
    return narrow(label);
}

bool open_external(const std::string& url) {
    const HINSTANCE r = ShellExecuteW(nullptr, L"open", widen(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(r) > 32;
}

std::string data_dir() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    std::wstring dir;
    if (n > 0 && n < MAX_PATH) {
        dir.assign(buf, n);
    } else {
        n = GetTempPathW(MAX_PATH, buf);
        dir.assign(buf, n);
    }
    dir += L"\\JuYing";
    CreateDirectoryW(dir.c_str(), nullptr);
    return narrow(dir);
}

std::string url_encode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 3);
    for (unsigned char c : s) {
        const bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                          c == '-' || c == '_' || c == '.' || c == '~';
        if (safe) {
            out.push_back(char(c));
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 0x0F]);
        }
    }
    return out;
}

void platform_init(void*) {}

bool set_clipboard(const std::string& text) {
    const std::wstring w = widen(text);
    if (!OpenClipboard(nullptr)) return false;
    EmptyClipboard();
    const size_t bytes = (w.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) { CloseClipboard(); return false; }
    if (void* dst = GlobalLock(mem)) {
        std::memcpy(dst, w.c_str(), bytes);
        GlobalUnlock(mem);
        SetClipboardData(CF_UNICODETEXT, mem);
    }
    CloseClipboard();
    return true;
}

namespace {

HWND g_frameless_hwnd = nullptr;
WNDPROC g_orig_wndproc = nullptr;
float g_drag_bar_h = 64.0f;
float g_drag_dpi = 1.0f;
std::vector<DragExcludeRect> g_drag_excludes;

BOOL CALLBACK find_aino_hwnd(HWND h, LPARAM lp) {
    wchar_t cls[64] = {};
    if (GetClassNameW(h, cls, 64) > 0 && std::wcscmp(cls, L"AinoWindowClass") == 0) {
        *reinterpret_cast<HWND*>(lp) = h;
        return FALSE;
    }
    return TRUE;
}

LRESULT CALLBACK frameless_wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCALCSIZE && w == TRUE) {
        auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(l);
        if (IsZoomed(h)) {
            const int pad = GetSystemMetrics(SM_CXSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
            params->rgrc[0].left += pad;
            params->rgrc[0].top += pad;
            params->rgrc[0].right -= pad;
            params->rgrc[0].bottom -= pad;
        }
        return 0;
    }
    if (m == WM_NCHITTEST) {
        POINT pt{int(short(LOWORD(l))), int(short(HIWORD(l)))};
        RECT wr{};
        GetWindowRect(h, &wr);
        const float dpi = g_drag_dpi > 0.25f ? g_drag_dpi : 1.0f;
        const int border = int(std::round(6.0f * dpi));
        if (!IsZoomed(h)) {
            const bool left = pt.x < wr.left + border;
            const bool right = pt.x >= wr.right - border;
            const bool top = pt.y < wr.top + border;
            const bool bottom = pt.y >= wr.bottom - border;
            if (top && left) return HTTOPLEFT;
            if (top && right) return HTTOPRIGHT;
            if (bottom && left) return HTBOTTOMLEFT;
            if (bottom && right) return HTBOTTOMRIGHT;
            if (left) return HTLEFT;
            if (right) return HTRIGHT;
            if (top) return HTTOP;
            if (bottom) return HTBOTTOM;
        }
        POINT cl = pt;
        ScreenToClient(h, &cl);
        const float lx = float(cl.x) / dpi;
        const float ly = float(cl.y) / dpi;
        if (ly >= 0.0f && ly < g_drag_bar_h) {
            bool hit_control = false;
            for (const auto& r : g_drag_excludes) {
                if (lx >= r.x && lx <= r.x + r.w && ly >= r.y && ly <= r.y + r.h) {
                    hit_control = true;
                    break;
                }
            }
            if (!hit_control) return HTCAPTION;
        }
        return HTCLIENT;
    }
    if (m == WM_NCDESTROY) {
        WNDPROC orig = g_orig_wndproc;
        if (orig) SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(orig));
        g_frameless_hwnd = nullptr;
        g_orig_wndproc = nullptr;
        return orig ? CallWindowProcW(orig, h, m, w, l) : DefWindowProcW(h, m, w, l);
    }
    return g_orig_wndproc ? CallWindowProcW(g_orig_wndproc, h, m, w, l) : DefWindowProcW(h, m, w, l);
}

int CALLBACK font_exists_cb(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lp) {
    *reinterpret_cast<bool*>(lp) = true;
    return 0;
}

bool has_font_family(const wchar_t* name) {
    HDC dc = GetDC(nullptr);
    if (!dc) return false;
    LOGFONTW lf{};
    lf.lfCharSet = DEFAULT_CHARSET;
    std::wcsncpy(lf.lfFaceName, name, LF_FACESIZE - 1);
    bool found = false;
    EnumFontFamiliesExW(dc, &lf, font_exists_cb, reinterpret_cast<LPARAM>(&found), 0);
    ReleaseDC(nullptr, dc);
    return found;
}

}  // namespace

bool window_enable_frameless() {
    if (g_frameless_hwnd && IsWindow(g_frameless_hwnd)) return true;
    HWND hwnd = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), find_aino_hwnd, reinterpret_cast<LPARAM>(&hwnd));
    if (!hwnd) return false;

    g_frameless_hwnd = hwnd;
    g_orig_wndproc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(frameless_wndproc)));

    // 保留 Win11 原生阴影与圆角，同时消除白边
    const MARGINS margins = {0, 0, 0, 1};
    DwmExtendFrameIntoClientArea(hwnd, &margins);
    const DWORD dark = 1;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    const DWORD corner_round = 2;  // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner_round, sizeof(corner_round));

    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    return true;
}

bool window_is_frameless() {
    return g_frameless_hwnd != nullptr && IsWindow(g_frameless_hwnd);
}

void window_set_drag_region(float bar_h, float dpi_scale, const std::vector<DragExcludeRect>& excludes) {
    g_drag_bar_h = bar_h;
    g_drag_dpi = dpi_scale > 0.25f ? dpi_scale : 1.0f;
    g_drag_excludes = excludes;
}

void window_minimize() {
    if (g_frameless_hwnd) ShowWindow(g_frameless_hwnd, SW_MINIMIZE);
}

void window_toggle_maximize() {
    if (!g_frameless_hwnd) return;
    ShowWindow(g_frameless_hwnd, IsZoomed(g_frameless_hwnd) ? SW_RESTORE : SW_MAXIMIZE);
}

bool window_is_maximized() {
    return g_frameless_hwnd && IsZoomed(g_frameless_hwnd);
}

void window_close_native() {
    if (g_frameless_hwnd) PostMessageW(g_frameless_hwnd, WM_CLOSE, 0, 0);
}

std::string pick_ui_font(bool serif) {
    if (serif) {
        static const wchar_t* kSerif[] = {L"Noto Serif SC", L"STSong", L"Songti SC", L"SimSun", L"FangSong"};
        for (const wchar_t* f : kSerif)
            if (has_font_family(f)) return narrow(f);
        return std::string();
    }
    static const wchar_t* kSans[] = {L"Noto Sans SC", L"Microsoft YaHei UI", L"Segoe UI Variable Text", L"Segoe UI"};
    for (const wchar_t* f : kSans)
        if (has_font_family(f)) return narrow(f);
    return std::string();
}

std::string detect_player_label(const std::string& custom_player) {
    if (!custom_player.empty() && !file_exists(widen(custom_player)).empty()) {
        std::string low = custom_player;
        for (char& c : low) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (low.find("potplayer") != std::string::npos) return "PotPlayer";
        if (low.find("vlc") != std::string::npos) return "VLC";
        if (low.find("mpv") != std::string::npos) return "mpv";
        return "外部播放器";
    }
    struct Cand { const wchar_t* path; const char* label; };
    static const Cand kCands[] = {
        {L"C:\\Program Files\\DAUM\\PotPlayer\\PotPlayerMini64.exe", "PotPlayer"},
        {L"C:\\Program Files (x86)\\DAUM\\PotPlayer\\PotPlayerMini.exe", "PotPlayer"},
        {L"C:\\Program Files\\VideoLAN\\VLC\\vlc.exe", "VLC"},
        {L"C:\\Program Files (x86)\\VideoLAN\\VLC\\vlc.exe", "VLC"},
        {L"C:\\Program Files\\mpv\\mpv.exe", "mpv"},
        {L"C:\\Program Files\\mpv.net\\mpvnet.exe", "mpv.net"},
    };
    for (const auto& c : kCands)
        if (!file_exists(c.path).empty()) return c.label;
    return std::string();
}

}  // namespace jy
