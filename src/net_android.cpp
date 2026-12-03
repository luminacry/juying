// Android 平台实现：网络与图片解码走 JNI 桥（Java 侧 HttpURLConnection / BitmapFactory），
// 播放在系统里挑一个能处理 m3u8 的应用。
#include <android/native_activity.h>
#include <jni.h>

#include <string>
#include <vector>

#include "aino.hpp"
#include "platform.h"
#include "text.h"

namespace jy {
namespace {

ANativeActivity* g_activity = nullptr;

// 附加到 JVM 的临时作用域：工作线程用完立刻 detach，别把线程留在虚拟机里。
struct JniScope {
    JNIEnv* env = nullptr;
    bool attached = false;

    JniScope() {
        if (!g_activity || !g_activity->vm) return;
        JavaVM* vm = g_activity->vm;
        if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK) return;
        if (vm->AttachCurrentThread(&env, nullptr) == JNI_OK) attached = true;
    }
    ~JniScope() {
        if (attached && g_activity && g_activity->vm) g_activity->vm->DetachCurrentThread();
    }
    bool ok() const { return env != nullptr; }
};

// 原生线程里 FindClass 用的是系统类加载器，找不到应用自己的类；
// 必须经 Activity 的 ClassLoader 走一遍（和 aino 的 IME 桥同一套做法）。
jclass load_class(JNIEnv* env, const char* name) {
    if (!env || !g_activity || !g_activity->clazz) return nullptr;
    jclass activity_cls = env->GetObjectClass(g_activity->clazz);
    if (!activity_cls) {
        env->ExceptionClear();
        return nullptr;
    }
    jmethodID get_loader = env->GetMethodID(activity_cls, "getClassLoader", "()Ljava/lang/ClassLoader;");
    env->DeleteLocalRef(activity_cls);
    if (!get_loader) {
        env->ExceptionClear();
        return nullptr;
    }
    jobject loader = env->CallObjectMethod(g_activity->clazz, get_loader);
    if (!loader) {
        env->ExceptionClear();
        return nullptr;
    }
    jclass loader_cls = env->GetObjectClass(loader);
    jmethodID load = env->GetMethodID(loader_cls, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    env->DeleteLocalRef(loader_cls);
    jclass result = nullptr;
    if (load) {
        jstring jname = env->NewStringUTF(name);
        result = static_cast<jclass>(env->CallObjectMethod(loader, load, jname));
        if (jname) env->DeleteLocalRef(jname);
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            result = nullptr;
        }
    } else {
        env->ExceptionClear();
    }
    env->DeleteLocalRef(loader);
    return result;
}

jbyteArray call_bytes(JNIEnv* env, jclass cls, const char* method, const std::string& arg) {
    jmethodID mid = env->GetStaticMethodID(cls, method, "(Ljava/lang/String;)[B");
    if (!mid) {
        env->ExceptionClear();
        return nullptr;
    }
    jstring jarg = env->NewStringUTF(arg.c_str());
    auto* result = static_cast<jbyteArray>(env->CallStaticObjectMethod(cls, mid, jarg));
    if (jarg) env->DeleteLocalRef(jarg);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return nullptr;
    }
    return result;
}

std::string from_jbytes(JNIEnv* env, jbyteArray arr) {
    if (!arr) return std::string();
    const jsize n = env->GetArrayLength(arr);
    std::string out(size_t(n), '\0');
    if (n > 0) env->GetByteArrayRegion(arr, 0, n, reinterpret_cast<jbyte*>(out.data()));
    return out;
}

}  // namespace

void platform_init(void* handle) { g_activity = static_cast<ANativeActivity*>(handle); }

Resp http_get_text(const std::string& url, int timeout_ms, const std::string& referer) {
    Resp r;
    JniScope jni;
    if (!jni.ok()) {
        r.err = "JNI 不可用";
        return r;
    }
    jclass cls = load_class(jni.env, "dev.aino.bridge.AinoNet");
    if (!cls) {
        r.err = "缺少网络桥 AinoNet";
        return r;
    }
    JNIEnv* env = jni.env;
    jmethodID get_text = env->GetStaticMethodID(cls, "getText",
        "(Ljava/lang/String;ILjava/lang/String;)Ldev/aino/bridge/AinoNet$TextResponse;");
    if (!get_text) {
        env->ExceptionClear();
        env->DeleteLocalRef(cls);
        r.err = "网络桥 getText 接口不可用";
        return r;
    }
    jstring jurl = env->NewStringUTF(url.c_str());
    jstring jref = env->NewStringUTF(referer.c_str());
    jobject result = env->CallStaticObjectMethod(cls, get_text, jurl, jint(timeout_ms), jref);
    if (jurl) env->DeleteLocalRef(jurl);
    if (jref) env->DeleteLocalRef(jref);
    jni.env->DeleteLocalRef(cls);
    if (env->ExceptionCheck() || !result) {
        env->ExceptionClear();
        if (result) env->DeleteLocalRef(result);
        r.err = "网络桥调用失败";
        return r;
    }
    jclass response_cls = env->GetObjectClass(result);
    jfieldID status = env->GetFieldID(response_cls, "status", "I");
    jfieldID body = env->GetFieldID(response_cls, "body", "[B");
    jfieldID error = env->GetFieldID(response_cls, "error", "Ljava/lang/String;");
    if (env->ExceptionCheck() || !status || !body || !error) {
        env->ExceptionClear();
        r.err = "网络桥响应接口不可用";
    } else {
        r.status = int(env->GetIntField(result, status));
        auto arr = static_cast<jbyteArray>(env->GetObjectField(result, body));
        r.body = from_jbytes(env, arr);
        if (arr) env->DeleteLocalRef(arr);
        auto message = static_cast<jstring>(env->GetObjectField(result, error));
        if (message) {
            const char* text = env->GetStringUTFChars(message, nullptr);
            if (text) {
                r.err = text;
                env->ReleaseStringUTFChars(message, text);
            }
            env->DeleteLocalRef(message);
        }
        if (r.body.empty() && r.err.empty()) r.err = "空响应";
    }
    env->DeleteLocalRef(response_cls);
    env->DeleteLocalRef(result);
    return r;
}

// 两参数版本：下载海报时带 Referer（豆瓣图片没有 Referer 直接 403）
jbyteArray call_bytes2(JNIEnv* env, jclass cls, const char* method, const std::string& a,
                       const std::string& b) {
    jmethodID mid = env->GetStaticMethodID(cls, method, "(Ljava/lang/String;Ljava/lang/String;)[B");
    if (!mid) {
        env->ExceptionClear();
        return nullptr;
    }
    jstring ja = env->NewStringUTF(a.c_str());
    jstring jb = env->NewStringUTF(b.c_str());
    auto* result = static_cast<jbyteArray>(env->CallStaticObjectMethod(cls, mid, ja, jb));
    if (ja) env->DeleteLocalRef(ja);
    if (jb) env->DeleteLocalRef(jb);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return nullptr;
    }
    return result;
}

bool http_get_bytes(const std::string& url, std::vector<uint8_t>& out, int,
                    const std::string& referer) {
    out.clear();
    JniScope jni;
    if (!jni.ok()) return false;
    jclass cls = load_class(jni.env, "dev.aino.bridge.AinoNet");
    if (!cls) return false;
    jbyteArray arr = referer.empty() ? call_bytes(jni.env, cls, "getBytes", url)
                                     : call_bytes2(jni.env, cls, "getBytes", url, referer);
    jni.env->DeleteLocalRef(cls);
    if (!arr) return false;
    const jsize n = jni.env->GetArrayLength(arr);
    out.resize(size_t(n));
    if (n > 0) jni.env->GetByteArrayRegion(arr, 0, n, reinterpret_cast<jbyte*>(out.data()));
    jni.env->DeleteLocalRef(arr);
    return !out.empty();
}

int probe_url(const std::string& url, int, const std::string& referer) {
    JniScope jni;
    if (!jni.ok()) return 0;
    jclass cls = load_class(jni.env, "dev.aino.bridge.AinoNet");
    if (!cls) return 0;
    // 优先两参版（带 Referer）；老 APK 里没有就退回一参版
    jmethodID mid = jni.env->GetStaticMethodID(cls, "probe", "(Ljava/lang/String;Ljava/lang/String;)I");
    jstring jurl = nullptr;
    jstring jref = nullptr;
    jint r = 0;
    if (mid) {
        jurl = jni.env->NewStringUTF(url.c_str());
        jref = jni.env->NewStringUTF(referer.c_str());
        r = jni.env->CallStaticIntMethod(cls, mid, jurl, jref);
        if (jref) jni.env->DeleteLocalRef(jref);
        if (jurl) jni.env->DeleteLocalRef(jurl);
    } else {
        jni.env->ExceptionClear();
        mid = jni.env->GetStaticMethodID(cls, "probe", "(Ljava/lang/String;)I");
        if (!mid) {
            jni.env->ExceptionClear();
            jni.env->DeleteLocalRef(cls);
            return 0;
        }
        jurl = jni.env->NewStringUTF(url.c_str());
        r = jni.env->CallStaticIntMethod(cls, mid, jurl);
        if (jurl) jni.env->DeleteLocalRef(jurl);
    }
    jni.env->DeleteLocalRef(cls);
    if (jni.env->ExceptionCheck()) {
        jni.env->ExceptionClear();
        return 0;
    }
    return int(r);
}

bool url_reachable(const std::string& url, int, const std::string& referer) {
    JniScope jni;
    if (!jni.ok()) return false;
    jclass cls = load_class(jni.env, "dev.aino.bridge.AinoNet");
    if (!cls) return false;
    jmethodID mid = jni.env->GetStaticMethodID(cls, "reachable", "(Ljava/lang/String;Ljava/lang/String;)Z");
    if (!mid) {
        jni.env->ExceptionClear();
        jni.env->DeleteLocalRef(cls);
        return false;
    }
    jstring ja = jni.env->NewStringUTF(url.c_str());
    jstring jb = jni.env->NewStringUTF(referer.c_str());
    const jboolean ok = jni.env->CallStaticBooleanMethod(cls, mid, ja, jb);
    if (ja) jni.env->DeleteLocalRef(ja);
    if (jb) jni.env->DeleteLocalRef(jb);
    jni.env->DeleteLocalRef(cls);
    if (jni.env->ExceptionCheck()) {
        jni.env->ExceptionClear();
        return false;
    }
    return ok == JNI_TRUE;
}

bool decode_image(const std::vector<uint8_t>& bytes, int max_width, RawImage& out) {
    if (bytes.empty()) return false;
    JniScope jni;
    if (!jni.ok()) return false;
    jclass cls = load_class(jni.env, "dev.aino.bridge.AinoNet");
    if (!cls) return false;
    jmethodID mid = jni.env->GetStaticMethodID(cls, "decodeImage", "([BI)[I");
    if (!mid) {
        jni.env->ExceptionClear();
        jni.env->DeleteLocalRef(cls);
        return false;
    }
    jbyteArray in = jni.env->NewByteArray(jsize(bytes.size()));
    if (!in) {
        jni.env->DeleteLocalRef(cls);
        return false;
    }
    jni.env->SetByteArrayRegion(in, 0, jsize(bytes.size()), reinterpret_cast<const jbyte*>(bytes.data()));
    auto* pixels = static_cast<jintArray>(
        jni.env->CallStaticObjectMethod(cls, mid, in, jint(max_width > 0 ? max_width : 0)));
    jni.env->DeleteLocalRef(in);
    jni.env->DeleteLocalRef(cls);
    if (jni.env->ExceptionCheck()) {
        jni.env->ExceptionClear();
        return false;
    }
    if (!pixels) return false;
    const jsize n = jni.env->GetArrayLength(pixels);
    if (n < 3) {
        jni.env->DeleteLocalRef(pixels);
        return false;
    }
    std::vector<jint> buf(static_cast<size_t>(n));
    jni.env->GetIntArrayRegion(pixels, 0, n, buf.data());
    jni.env->DeleteLocalRef(pixels);

    const int w = int(buf[0]);
    const int h = int(buf[1]);
    if (w <= 0 || h <= 0 || size_t(w) * size_t(h) + 2u > buf.size()) return false;
    out.w = w;
    out.h = h;
    out.rgba.resize(size_t(w) * size_t(h) * 4u);
    for (size_t i = 0; i < size_t(w) * size_t(h); ++i) {
        const jint argb = buf[i + 2];
        out.rgba[i * 4 + 0] = uint8_t((argb >> 16) & 0xFF);
        out.rgba[i * 4 + 1] = uint8_t((argb >> 8) & 0xFF);
        out.rgba[i * 4 + 2] = uint8_t(argb & 0xFF);
        out.rgba[i * 4 + 3] = uint8_t((argb >> 24) & 0xFF);
    }
    return out.ok();
}

namespace {

bool call_context_action(const char* method, const std::string& url) {
    JniScope jni;
    if (!jni.ok()) return false;
    jclass cls = load_class(jni.env, "dev.aino.bridge.AinoNet");
    if (!cls) return false;
    jmethodID mid = jni.env->GetStaticMethodID(
        cls, method, "(Landroid/content/Context;Ljava/lang/String;)Z");
    if (!mid) {
        jni.env->ExceptionClear();
        jni.env->DeleteLocalRef(cls);
        return false;
    }
    jstring jurl = jni.env->NewStringUTF(url.c_str());
    const jboolean ok = jni.env->CallStaticBooleanMethod(cls, mid, g_activity->clazz, jurl);
    if (jurl) jni.env->DeleteLocalRef(jurl);
    jni.env->DeleteLocalRef(cls);
    if (jni.env->ExceptionCheck()) {
        jni.env->ExceptionClear();
        return false;
    }
    return ok == JNI_TRUE;
}

}  // namespace

std::string launch_player(const std::string& url, const std::string&, const std::string&) {
    return call_context_action("openVideo", url) ? "系统播放器" : std::string();
}

bool open_external(const std::string& url) { return call_context_action("openUrl", url); }

std::string data_dir() {
    if (g_activity && g_activity->internalDataPath) return std::string(g_activity->internalDataPath);
    return "/data/local/tmp";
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

bool set_clipboard(const std::string&) { return false; }

bool window_enable_frameless() { return false; }
bool window_is_frameless() { return false; }
void window_set_drag_region(float, float, const std::vector<DragExcludeRect>&) {}
void window_minimize() {}
void window_toggle_maximize() {}
bool window_is_maximized() { return false; }
void window_close_native() {}
std::string pick_ui_font(bool) { return std::string(); }
std::string detect_player_label(const std::string&) { return "系统播放器"; }

}  // namespace jy
