# 聚影 · 影视聚合

用 [aino](https://github.com/sudoevolve/aino)（单头文件 C++17 GUI 库）写的影视聚合客户端：
**一套 `src/` 同时编出 Windows 桌面版和 Android 手机版**，界面按窗宽自动切布局（≥760 逻辑像素走侧栏 + 多列网格，否则走底栏 + 三列）。

数据来自社区公开的**苹果CMS v10 采集接口**（`…/api.php/provide/vod`）。应用本身不带内容，
只做聚合搜索、详情、剧集选择，播放交给本机播放器。

![首页](screenshots/home.png)

## 能做什么

| 功能 | 说明 |
|---|---|
| 聚合搜索 | 8 个源并发查，按片名归组、按年份分桶去重，标注「N 源」，精确匹配优先 |
| 浏览 | 单源浏览最新 / 电影 / 剧集 / 综艺 / 动漫（分类从站点 `class` 树里现算，不写死 type_id） |
| 详情 | 海报、年份/地区/类型/评分、主演、简介（超长可展开）、线路与剧集 |
| 播放 | **播放前探活**：先 Range 请求拿头 2KB，认出 `#EXTM3U` 才交给播放器；本线路不通自动顺着其它线路试，全挂才报错 |
| 记录 | 收藏、播放记录本地持久化，详情页出现「继续 第X集」 |
| 源管理 | 开关、可用状态、自定义添加（名称 + 接口地址） |
| 外观 | 浅色 / 深色，即时切换 |

## 目录

```
juying/
├── aino.hpp                 库（取自 aino 的 Android 分支 v0.5.5-android.1，桌面/安卓共用）
├── src/
│   ├── main.cpp             入口：桌面 main() / 安卓 android_main() 双入口
│   ├── json.h               极简 JSON 解析（无第三方依赖）
│   ├── text.h               UTF-8 校验、HTML 清洗、片名归一化
│   ├── platform.h           平台接口：HTTP、解码、播放器、数据目录
│   ├── net_win.cpp          WinHTTP + WIC + ShellExecute
│   ├── net_android.cpp      JNI → Java（HttpURLConnection / BitmapFactory / Intent）
│   ├── api.h / api.cpp      采集接口的 URL 构造与字段解析
│   ├── app.h / app.cpp      状态、异步任务、去重排序、持久化、海报缓存
│   ├── ui.h / ui.cpp        全部界面（桌面与移动共用一套绘制代码）
│   └── …
├── android/                 NativeActivity 打包工程（无 Gradle，aapt2 + d8 + apksigner）
├── screenshots/
└── CMakeLists.txt           桌面构建
```

## 构建

**桌面（Windows / MSVC）**

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/juying.exe
```

用 `JUYING_SIZE=390x760` 启动可以在桌面上按手机比例预览窄屏布局（同一份代码，同一套断点）。

**Android（arm64）**

```sh
set JAVA_HOME=...\jdk-17
set ANDROID_HOME=...\Sdk
python android/build_apk.py            # 产物 android/build/juying.apk
python android/build_apk.py --doctor    # 只查工具链
```

需要 SDK Platform 35、Build-Tools、NDK 26+、CMake、JDK 17。首次构建会下载 FreeType 2.13.3 源码并校验 SHA256。

## 实测结果（本机 Windows 11 / 2026-12）

| 项 | 数值 |
|---|---|
| exe 体积 | 0.87 MB（`/MT` 静态 CRT，无第三方 DLL） |
| 私有内存 | 24.6 MB（含 36 张海报缓存、CJK 字形） |
| 空闲 CPU | **0.00%**（10 秒采样；无事件时阻塞等待） |
| 采集接口 | 8/8 可用，单次列表 1.5–4.3 秒，20 条/页 |
| APK | 1.01 MB，arm64-v8a，`libmain.so` 2.1 MB，debug 签名 |

## 已知边界（都实测过，不是推测）

- **不内嵌解码播放**。aino 是 CPU 光栅化的 UI 库，没有视频解码链路；硬塞 libmpv 会破坏「单头文件零依赖」。
  所以 m3u8 直链交给本机播放器：桌面探测 PotPlayer / VLC / mpv（实测 VLC 起播成功），Android 走
  `ACTION_VIEW` + `video/*` 让系统挑应用。找不到播放器时桌面会把链接复制到剪贴板。
- **直链寿命很短**。采集站的播放地址经常 404 或返回解析网页，所以加了播放前探活与自动换线；
  探测失败会明确提示，不会让播放器弹黑屏。
- **Android 版没有在真机/模拟器上跑过**。本机无 AVD、无 system image，只验证到「编译 → 打包 → 签名 → `apksigner verify` 通过」。
  涉及 Java 桥（网络、解码、Intent）的运行行为尚未在设备上验证。
- Android 无剪贴板接入（aino 的已知限制），所以手机上「复制链接」会退化成提示不可用。
- 海报在 Android 上不是用 `aino::Image::load`（该后端不支持），而是 JNI 调 `BitmapFactory`
  解码后转 RGBA 塞进 `aino::Image`，并在像素里做圆角。

## 数据与配置

- 桌面：`%LOCALAPPDATA%\JuYing\config.json`、`favs.json`、`hist.json`
- Android：应用内部数据目录（`ANativeActivity::internalDataPath`）
- 内置源（2026-12 实测可用）：
  量子、暴风、无尽、光速、金鹰、非凡、魔都、极速

## 说明

采集接口与片源均由第三方站点提供，本项目只做客户端聚合与播放调用，不存储、不分发任何视频内容。
请自行确认所在地区对内容来源的要求，仅作个人学习与自用。
