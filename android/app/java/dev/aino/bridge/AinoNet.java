package dev.aino.bridge;

import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.net.Uri;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.ByteBuffer;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.Charset;
import java.nio.charset.CharsetDecoder;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;

/**
 * 原生侧的网络与图像桥。
 *
 * 为什么走 Java：Android 的公开 NDK 里没有 HTTPS 栈，也没有图像解码器。
 * HttpURLConnection 与 BitmapFactory 都在系统里，一行 JNI 就能用，比塞一个
 * OpenSSL + libjpeg 进 APK 划算得多。
 */
public final class AinoNet {

    private AinoNet() {}

    /** JNI 一次取回真实状态码、UTF-8 正文和错误，避免把服务端拒绝误报成空目录。 */
    public static final class TextResponse {
        public final int status;
        public final byte[] body;
        public final String error;

        private TextResponse(int status, byte[] body, String error) {
            this.status = status;
            this.body = body;
            this.error = error;
        }
    }

    /** 豆瓣目录等接口要求 Referer；调用方的超时与请求头必须传到连接。 */
    public static TextResponse getText(String url, int timeoutMs, String referer) {
        HttpURLConnection conn = null;
        int status = 0;
        try {
            conn = (HttpURLConnection) new URL(url).openConnection();
            final int timeout = Math.max(1, timeoutMs);
            conn.setConnectTimeout(timeout);
            conn.setReadTimeout(timeout);
            conn.setInstanceFollowRedirects(true);
            conn.setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android 13) "
                    + "AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Mobile Safari/537.36");
            conn.setRequestProperty("Accept", "*/*");
            conn.setRequestProperty("Accept-Language", "zh-CN,zh;q=0.9");
            if (referer != null && !referer.isEmpty()) conn.setRequestProperty("Referer", referer);
            status = conn.getResponseCode();
            if (status < 200 || status >= 300) {
                return new TextResponse(status, null, "HTTP " + status);
            }
            try (InputStream in = conn.getInputStream();
                 ByteArrayOutputStream out = new ByteArrayOutputStream(16384)) {
                byte[] buffer = new byte[16384];
                int count;
                while ((count = in.read(buffer)) != -1) {
                    if (out.size() > 32 * 1024 * 1024 - count) {
                        return new TextResponse(status, null, "Response exceeds 32 MiB");
                    }
                    out.write(buffer, 0, count);
                }
                if (out.size() == 0) return new TextResponse(status, null, "Empty response");
                return new TextResponse(status, decodeSmart(out.toByteArray()).getBytes(StandardCharsets.UTF_8), "");
            }
        } catch (Exception error) {
            return new TextResponse(status, null, error.getClass().getSimpleName() + ": " + error.getMessage());
        } finally {
            if (conn != null) conn.disconnect();
        }
    }

    /** 拉二进制（海报等）；失败返回 null。 */
    public static byte[] getBytes(String url, String referer) {
        HttpURLConnection conn = null;
        try {
            conn = (HttpURLConnection) new URL(url).openConnection();
            conn.setConnectTimeout(15000);
            conn.setReadTimeout(20000);
            conn.setInstanceFollowRedirects(true);
            conn.setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android 13) JuYing/0.1");
            if (referer != null && !referer.isEmpty()) conn.setRequestProperty("Referer", referer);
            final int code = conn.getResponseCode();
            if (code < 200 || code >= 300) return null;
            java.io.ByteArrayOutputStream bos = new java.io.ByteArrayOutputStream();
            InputStream in = conn.getInputStream();
            byte[] buf = new byte[16384];
            int n;
            while ((n = in.read(buf)) > 0) bos.write(buf, 0, n);
            in.close();
            return bos.toByteArray();
        } catch (Throwable t) {
            return null;
        } finally {
            if (conn != null) conn.disconnect();
        }
    }

    public static byte[] getBytes(String url) {
        return raw(url, 24 * 1024 * 1024);
    }

    /**
     * 解码成 {w, h, ARGB...}；maxWidth > 0 时按 2 的幂次降采样，省内存。
     * 失败返回 null。
     */
    public static int[] decodeImage(byte[] data, int maxWidth) {
        if (data == null || data.length == 0) return null;
        try {
            BitmapFactory.Options bounds = new BitmapFactory.Options();
            bounds.inJustDecodeBounds = true;
            BitmapFactory.decodeByteArray(data, 0, data.length, bounds);
            int sample = 1;
            if (maxWidth > 0 && bounds.outWidth > 0) {
                while (bounds.outWidth / (sample * 2) >= maxWidth && sample < 16) sample *= 2;
            }
            BitmapFactory.Options opts = new BitmapFactory.Options();
            opts.inSampleSize = sample;
            opts.inPreferredConfig = Bitmap.Config.ARGB_8888;
            Bitmap bmp = BitmapFactory.decodeByteArray(data, 0, data.length, opts);
            if (bmp == null) return null;
            final int w = bmp.getWidth();
            final int h = bmp.getHeight();
            int[] px = new int[w * h];
            bmp.getPixels(px, 0, w, 0, 0, w, h);
            bmp.recycle();
            int[] out = new int[w * h + 2];
            out[0] = w;
            out[1] = h;
            System.arraycopy(px, 0, out, 2, w * h);
            return out;
        } catch (Throwable t) {
            return null;
        }
    }

    /**
     * 播放前探活：0 不可用 / 1 可播放（m3u8 或视频流）/ 2 返回网页（解析页，播放器放不了）。
     */
    public static int probe(String url) {
        return probe(url, null);
    }

    /** 带 Referer 的探活：不少 CDN 的防盗链只认播放页，不带就 403。 */
    public static int probe(String url, String referer) {
        HttpURLConnection conn = null;
        try {
            conn = (HttpURLConnection) new URL(url).openConnection();
            conn.setConnectTimeout(7000);
            conn.setReadTimeout(7000);
            conn.setInstanceFollowRedirects(true);
            conn.setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android 13) JuYing/0.1");
            conn.setRequestProperty("Range", "bytes=0-2047");
            if (referer != null && !referer.isEmpty()) conn.setRequestProperty("Referer", referer);
            final int code = conn.getResponseCode();
            if (code < 200 || code >= 400) return 0;
            InputStream in = conn.getInputStream();
            byte[] buf = new byte[2048];
            int n = in.read(buf);
            in.close();
            if (n <= 0) return 0;
            String head = new String(buf, 0, Math.min(n, 1024), StandardCharsets.ISO_8859_1);
            String low = head.toLowerCase();
            if (head.contains("#EXTM3U") || low.contains("#extinf")) return 1;
            // 播放页通常以 <head> 开头（不是 <html>），以前被误判成"可播放"，
            // 结果把一个网页丢给播放器 —— 现象就是点了播放毫无反应。
            if (head.startsWith("<") || low.contains("<head") || low.contains("<meta")) return 2;
            if (n > 12 && new String(buf, 4, 4, StandardCharsets.ISO_8859_1).equals("ftyp")) return 1;
            if (head.startsWith("FLV")) return 1;
            return 2;
        } catch (Throwable t) {
            return 0;
        } finally {
            if (conn != null) conn.disconnect();
        }
    }

    /** 只问「这个地址能不能取到字节」：2xx/3xx 且响应非空；用来验 HLS 分片（加密分片是密文）。 */
    public static boolean reachable(String url, String referer) {
        HttpURLConnection conn = null;
        try {
            conn = (HttpURLConnection) new URL(url).openConnection();
            conn.setConnectTimeout(6000);
            conn.setReadTimeout(6000);
            conn.setInstanceFollowRedirects(true);
            conn.setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android 13) JuYing/0.1");
            conn.setRequestProperty("Range", "bytes=0-1023");
            if (referer != null && !referer.isEmpty()) conn.setRequestProperty("Referer", referer);
            final int code = conn.getResponseCode();
            if (code < 200 || code >= 400) return false;
            InputStream in = conn.getInputStream();
            final int n = in.read();
            in.close();
            return n >= 0;
        } catch (Throwable t) {
            return false;
        } finally {
            if (conn != null) conn.disconnect();
        }
    }

    /** 用系统里能处理视频的应用打开直链（m3u8 走 VLC / MX / 系统播放器都行）。 */
    public static boolean openVideo(Context ctx, String url) {
        try {
            Intent intent = new Intent(Intent.ACTION_VIEW);
            intent.setDataAndType(Uri.parse(url), "video/*");
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_GRANT_READ_URI_PERMISSION);
            ctx.startActivity(intent);
            return true;
        } catch (Throwable t) {
            return false;
        }
    }

    /** 用浏览器打开。 */
    public static boolean openUrl(Context ctx, String url) {
        try {
            Intent intent = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            ctx.startActivity(intent);
            return true;
        } catch (Throwable t) {
            return false;
        }
    }

    // ---------------------------------------------------------------- 内部

    private static byte[] raw(String url, int limit) {
        HttpURLConnection conn = null;
        try {
            conn = (HttpURLConnection) new URL(url).openConnection();
            conn.setConnectTimeout(15000);
            conn.setReadTimeout(20000);
            conn.setInstanceFollowRedirects(true);
            conn.setRequestProperty("User-Agent",
                    "Mozilla/5.0 (Linux; Android 13) JuYing/0.1");
            conn.setRequestProperty("Accept", "*/*");
            conn.setRequestProperty("Accept-Language", "zh-CN,zh;q=0.9");
            final int code = conn.getResponseCode();
            if (code < 200 || code >= 300) return null;
            InputStream in = conn.getInputStream();
            ByteArrayOutputStream out = new ByteArrayOutputStream(16384);
            byte[] buf = new byte[16384];
            int n;
            int total = 0;
            while ((n = in.read(buf)) > 0) {
                total += n;
                if (total > limit) break;
                out.write(buf, 0, n);
            }
            in.close();
            return out.toByteArray();
        } catch (Throwable t) {
            return null;
        } finally {
            if (conn != null) conn.disconnect();
        }
    }

    /** 采集站有的用 GBK；严格 UTF-8 解不开就按 GB18030 再来一次。 */
    private static String decodeSmart(byte[] raw) {
        CharsetDecoder strict = StandardCharsets.UTF_8.newDecoder()
                .onMalformedInput(CodingErrorAction.REPORT)
                .onUnmappableCharacter(CodingErrorAction.REPORT);
        try {
            return strict.decode(ByteBuffer.wrap(raw)).toString();
        } catch (CharacterCodingException ignored) {
            // 落到 GB18030
        }
        try {
            return new String(raw, Charset.forName("GB18030"));
        } catch (Throwable t) {
            return new String(raw, StandardCharsets.UTF_8);
        }
    }
}
