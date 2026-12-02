# 聚影

用 [aino](https://github.com/sudoevolve/aino)（单头文件 C++17 GUI 库）写的影视聚合客户端。
**一套 `src/` 同时编出 Windows 桌面版和 Android 手机版**，界面按窗宽自动切布局
（≥760 逻辑像素走侧栏 + 多列网格，否则走底栏 + 三列）。

数据来自社区公开的**苹果CMS v10 采集接口**（`…/api.php/provide/vod`）。应用本身不带内容，
只做聚合搜索、详情、剧集选择，播放交给本机播放器。

![首页](screenshots/home.png)

## 功能

| 功能 | 说明 |
|---|---|
| 聚合搜索 | 多源并发查询，按片名归组、按年份分桶去重，标注「N 源」，精确匹配优先 |
| 浏览 | 按电影 / 剧集 / 综艺 / 动漫分类浏览；分类树取自站点的 `class`，不写死 type_id |
| 详情 | 海报、年份/地区/类型/评分、主演、简介（超长可展开）、线路与剧集 |
| 播放 | 解析播放地址（直链，或播放页里的 m3u8）→ 探活 → 交给本机播放器；本片线路失效时自动换源 |
| 记录 | 收藏与播放记录本地持久化，详情页出现「继续 第X集」 |
| 源清单 | 启动时从订阅地址拉最新源清单（12 小时缓存），失败退回上次的本地列表 |
| 源管理 | 开关、可用状态、自定义添加（名称 + 接口地址） |
| 外观 | 浅色 / 深色，即时切换 |

## 目录

```
juying/
├── aino.hpp                 库（aino 的 Android 分支，桌面/安卓共用）
├── src/
│   ├── main.cpp             入口：桌面 main() / 安卓 android_main()
│   ├── json.h               极简 JSON 解析
│   ├── text.h               UTF-8 校验、HTML 清洗、片名归一化
│   ├── platform.h           平台接口：HTTP、解码、播放器、数据目录
│   ├── stream.cpp           播放地址解析（播放页 → m3u8）与探活
│   ├── net_win.cpp          WinHTTP + WIC + ShellExecute
│   ├── net_android.cpp      JNI → HttpURLConnection / BitmapFactory / Intent
│   ├── api.h / api.cpp      采集接口的 URL 构造与字段解析
│   ├── app.h / app.cpp      状态、异步任务、去重排序、播放解析、持久化
│   ├── ui.h / ui.cpp        全部界面（桌面与移动共用一套绘制代码）
│   └── …
├── tools/diag.cpp           线路诊断台
├── res/                     Windows 资源：app.ico、app.rc（图标、版本信息）
├── android/                 NativeActivity 打包工程（无 Gradle，aapt2 + d8 + apksigner）
├── screenshots/
└── CMakeLists.txt           桌面构建
```

## 构建

**桌面（Windows / MSVC + Ninja）**

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/juying.exe
```

需要 Visual Studio（MSVC）与 Windows SDK（`rc.exe` 用于编图标资源）。

**Android（arm64）**

```sh
set JAVA_HOME=...\jdk-17
set ANDROID_HOME=...\Sdk
python android/build_apk.py            # 产物 android/build/juying.apk
python android/build_apk.py --doctor    # 只查工具链
```

需要 SDK Platform 35、Build-Tools、NDK 26+、CMake、JDK 17。首次构建会下载 FreeType 2.13.3 源码并校验 SHA256。

## 用法

- 「发现」页选源与分类浏览，点海报进详情，点剧集交给播放器。
- 「搜索」跨所有启用的源聚合查询，结果按片名合并，卡片下方标注来自几个源。
- 「设置」里可改主题、指定播放器路径、启停源、添加自定义源，以及配置源清单地址并手动更新。
- 桌面版可用 `JUYING_SIZE=390x760` 按手机比例启动，预览窄屏布局。

播放器：桌面自动探测 PotPlayer / VLC / mpv，都找不到时把链接复制到剪贴板；
Android 走 `ACTION_VIEW` + `video/*` 交给系统播放器。

## 数据

- 桌面：`%LOCALAPPDATA%\JuYing\config.json`（含源清单地址与更新时间）、`favs.json`、`hist.json`
- Android：应用内部数据目录（`ANativeActivity::internalDataPath`）

源清单默认地址是社区每日可用性检测的 JSON 输出，格式 `{"updated": "...", "apis": [{"name", "api"}]}`，
也兼容裸数组。合并时保留手动添加的源，以及用户关掉的开关状态。

## 已知边界

- **不内嵌解码播放**。aino 是 CPU 光栅化的 UI 库，没有视频解码链路，所以直链交给本机播放器。
- **采集站的直链寿命很短**，经常 404 / 403 或只给播放页。应用会解析播放页里的 m3u8、逐条探活，
  并在本片线路全失效时换源；全部失败会明确提示，不会让播放器弹黑屏。
- **Android 版未在真机验证**：已验证编译、打包、`apksigner verify`，Java 桥的运行时行为未在设备上确认。
- Android 无剪贴板接入（aino 的已知限制），手机上「复制链接」会退化成提示。
- 海报在 Android 上用 `BitmapFactory`、Windows 上用 WIC 解码，按目标像素预缩放后缓存。

## 说明

采集接口与片源均由第三方站点提供，本项目只做客户端聚合与播放调用，不存储、不分发任何视频内容。
请自行确认所在地区对内容来源的要求，仅作个人学习与自用。
