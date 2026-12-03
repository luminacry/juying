// 平台层：HTTP、图像解码、外部播放器、数据目录。
// 桌面实现 net_win.cpp，Android 实现 net_android.cpp —— 两边签名一致。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace jy {

struct RawImage {
    int w = 0;
    int h = 0;
    std::vector<uint8_t> rgba;  // 非预乘 RGBA8
    bool ok() const { return w > 0 && h > 0 && rgba.size() == size_t(w) * size_t(h) * 4u; }
};

struct Resp {
    int status = 0;
    std::string body;
    std::string err;
    bool ok() const { return err.empty() && status >= 200 && status < 300; }
};

// 拉文本（JSON）。内部按 Content-Type 与 UTF-8 合法性判定编码，输出统一 UTF-8。
Resp http_get_text(const std::string& url, int timeout_ms = 15000,
                   const std::string& referer = std::string());

// 拉二进制（海报）。
// 拉二进制（海报）。有的图床校验 Referer（豆瓣 img*.doubanio.com 没有就 403），
// 所以留一个可选的 referer。
bool http_get_bytes(const std::string& url, std::vector<uint8_t>& out, int timeout_ms = 20000,
                    const std::string& referer = std::string());

// 播放前探活：0 = 不可用，1 = 可播放（m3u8 或视频流），2 = 返回的是网页（解析页，播放器放不了）
// 注意：2 不代表没救 —— 用 resolve_stream() 可以把网页里的 m3u8 抠出来。
// referer 非空时会带上（不少 CDN 的防盗链只认播放页，不带就 403，看着像"线路全失效"）。
int probe_url(const std::string& url, int timeout_ms = 9000,
              const std::string& referer = std::string());

// 只问「这个地址能不能取到字节」：2xx/3xx 且响应非空。
// 用来验 HLS 分片 —— 加密分片是密文，不能按内容猜格式，只能看状态码。
bool url_reachable(const std::string& url, int timeout_ms = 6000,
                   const std::string& referer = std::string());

// 解析结果：交给播放器时用的直链与它要求的 Referer。
struct Stream {
    std::string url;          // 可直接播放的地址（或本地清洗去广后的 .m3u8 路径）
    std::string raw_url;      // 原始远端流地址（用于浏览器打开/复制链接）
    std::string referer;      // 播放器要带的 Referer，可为空
    int kind = 0;             // 1 可播放 / 2 只有网页 / 0 不可用
    int ads_removed = 0;      // M3U8 清洗切除的广告分片数
    double ads_seconds = 0.0; // M3U8 清洗切除的广告总时长（秒）
    std::string ad_evidence;  // 命中证据链（cue/marker/path/fingerprint/foreign）
    bool ok() const { return kind == 1 && !url.empty(); }
};

// M3U8 切片去广告总开关（参考 PandaTv 五重证据过滤）
void set_ad_filter_enabled(bool on);
bool ad_filter_enabled();

// 默认播放倍速（传给支持倍速参数的外部播放器 VLC / mpv，参考 Kazumi 倍速播放）
void set_playback_speed(float speed);
float playback_speed();

// 对单个媒体播放列表执行五重证据切片去广告（供播放链路与单测共用）
struct M3u8FilterResult {
    std::string text;
    int removed_segments = 0;
    double removed_seconds = 0.0;
    std::string reason;
    std::string evidence;
};
M3u8FilterResult filter_m3u8_playlist(const std::string& body, const std::string& base_url,
                                      const std::string& source_key = std::string());

// 把「采集站给的地址」变成「播放器真能打开的地址」：
//   · .m3u8 / 视频文件 → 探活、可选五重证据切除贴片广告并落盘本地 .m3u8
//   · 网页（share/play 解析页）→ 抓页面，从中抠出 m3u8 再探活
// 会顺手做三件事：
//   1) m3u8 若是 master playlist，挑最高码率的子播放列表；
//   2) 取第一个分片验一次，分片 404/403 的线路直接判死（否则播放器一片黑）；
//   3) 若命中贴片广告且无需强制 Referer，写绝对路径净化版 .m3u8 交给本机播放器。
Stream resolve_stream(const std::string& url, const std::string& referer = std::string(),
                      int timeout_ms = 9000, const std::string& source_key = std::string());

// 解码为 RGBA；max_width > 0 时按宽等比缩小（省内存）。
bool decode_image(const std::vector<uint8_t>& bytes, int max_width, RawImage& out);

// 用系统播放器打开直链；custom 为空时按内置顺序探测。返回实际使用的程序描述，失败返回空。
// referer 非空时会作为 HTTP Referer 传给播放器（VLC / mpv 支持），很多 CDN 靠它防盗链。
std::string launch_player(const std::string& url, const std::string& custom_player,
                          const std::string& referer = std::string());

// 用默认浏览器/关联程序打开链接。
bool open_external(const std::string& url);

// 可写数据目录（配置、收藏、记录）。
std::string data_dir();

std::string url_encode(const std::string& s);

// Android 需要在建窗前拿到 JavaVM/Activity；桌面为空实现。
void platform_init(void* android_app);

// 复制到剪贴板（桌面）。
bool set_clipboard(const std::string& text);

// 无边框窗口与桌面体验辅助（Windows 原生 DWM 无边框；Android/Linux 为无操作桩）。
struct DragExcludeRect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};
bool window_enable_frameless();
bool window_is_frameless();
void window_set_drag_region(float bar_h, float dpi_scale, const std::vector<DragExcludeRect>& excludes);
void window_minimize();
void window_toggle_maximize();
bool window_is_maximized();
void window_close_native();

// 按本机已安装字体择优：serif=false 优先 Noto Sans SC / Microsoft YaHei UI；
// serif=true 优先 Noto Serif SC / STSong / SimSun。
std::string pick_ui_font(bool serif);

// 静默探测当前可用的本机外部播放器名称（如 "PotPlayer" / "VLC" / "mpv"），用于详情页极简状态点。
std::string detect_player_label(const std::string& custom_player);

}  // namespace jy
