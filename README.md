# 聚影 · 影视聚合

用 [aino](https://github.com/sudoevolve/aino)（单头文件 C++17 GUI 库）写的影视聚合客户端：
**一套 `src/` 同时编出 Windows 桌面版和 Android 手机版**，界面按窗宽自动切布局（≥760 逻辑像素走侧栏 + 多列网格，否则走底栏 + 三列）。

数据来自社区公开的**苹果CMS v10 采集接口**（`…/api.php/provide/vod`）。应用本身不带内容，
只做聚合搜索、详情、剧集选择，播放交给本机播放器（VLC / PotPlayer / mpv，或手机上的系统播放器）。

![首页](screenshots/home.png)

## 能做什么

| 功能 | 说明 |
|---|---|
| 聚合搜索 | 多源并发查，按片名归组、按年份分桶去重，标注「N 源」，精确匹配优先 |
| 浏览 | 单源浏览最新 / 电影 / 剧集 / 综艺 / 动漫（分类从站点 `class` 树里现算，不写死 type_id） |
| 详情 | 海报、年份/地区/类型/评分、主演、简介（超长可展开）、线路与剧集 |
| 播放 | **解析 → 探活 → 起播**：m3u8 直接探活；播放页则抓 HTML 把里面的 m3u8 抠出来；本片线路全挂就**自动换源**，用别的源播同一条 |
| 记录 | 收藏、播放记录本地持久化，详情页出现「继续 第X集」 |
| 源清单 | **在线获取**：启动时从订阅地址拉最新源清单（12 小时缓存），失败自动退回上次的本地列表；设置页可改地址、手动更新 |
| 源管理 | 开关、可用状态、自定义添加（名称 + 接口地址） |
| 外观 | 浅色 / 深色，即时切换 |

## 为什么「点播放没反应」曾经是常态

不是播放器的问题，是采集站给的地址有三种形态，早先只处理了第一种：

| 采集站给的地址 | 实测占比 | 旧行为 | 现在的处理 |
|---|---|---|---|
| `…/index.m3u8` 直链 | 一部分 | 探活 2KB 认出 `#EXTM3U` | 直接起播 |
| `…/share/xxx`、`…/play/xxx` 播放页 | 很多 | 探活把它当「可播放」，把 HTML 塞给 VLC → 黑屏 | 抓页面 → 从 JS 里抠出 m3u8 → 再探活 → 起播（并把页面地址当 Referer 传给播放器） |
| 已经 404 / 403 的死链 | 相当多 | 直接判死，整部片播不了 | 顺着本片其它线路试 → 全挂则**换源**，拿片名去别的源找同一条再试 |

实测同一批源里：无尽、魔都、金鹰、虎牙能出 `#EXTM3U`；量子、暴风、光速、极速、非凡的直链大量 404/403。
所以「哪个源能播」是会变的，应用里看到的线路状态以当场探测为准，`jyprobe`（见下）可以随时复核。

## 目录

```
juying/
├── aino.hpp                 库（取自 aino 的 Android 分支 v0.5.5-android.1，桌面/安卓共用）
├── src/
│   ├── main.cpp             入口：桌面 main() / 安卓 android_main() 双入口
│   ├── json.h               极简 JSON 解析（无第三方依赖）
│   ├── text.h               UTF-8 校验、HTML 清洗、片名归一化
│   ├── platform.h           平台接口：HTTP、解码、播放器、数据目录
│   ├── stream.cpp           播放地址解析：播放页 → m3u8，探活与分类
│   ├── net_win.cpp          WinHTTP + WIC + ShellExecute
│   ├── net_android.cpp      JNI → Java（HttpURLConnection / BitmapFactory / Intent）
│   ├── api.h / api.cpp      采集接口的 URL 构造与字段解析
│   ├── app.h / app.cpp      状态、异步任务、去重排序、播放解析与换源、持久化
│   ├── ui.h / ui.cpp        全部界面（桌面与移动共用一套绘制代码）
│   └── …
├── tools/diag.cpp           诊断台：直接把「列表 → 详情 → 直链解析」跑一遍
├── res/                     Windows 资源：app.ico（多尺寸）+ app.rc（图标、版本信息）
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

用 `JUYING_SIZE=390x760` 启动可以在桌面上按手机比例预览窄屏布局（同一份代码，同一套断点）。
`JUYING_DEBUG=1` 会把播放解析过程写到 `%LOCALAPPDATA%\JuYing\play.log`（哪条线路、解析出什么、交给谁播放）。

**诊断台**（不依赖 GUI，直接验证线路）

```sh
./build/jyprobe.exe 3      # 每个源取前 3 条，打印每条线路的解析结果
```

**Android（arm64）**

```sh
set JAVA_HOME=...\jdk-17
set ANDROID_HOME=...\Sdk
python android/build_apk.py            # 产物 android/build/juying.apk
python android/build_apk.py --doctor    # 只查工具链
```

需要 SDK Platform 35、Build-Tools、NDK 26+、CMake、JDK 17。首次构建会下载 FreeType 2.13.3 源码并校验 SHA256。

桌面版的图标与版本信息编在 `res/app.rc` 里，图标资源 ID 固定为 **1** —— aino 在 Windows 上按
`MAKEINTRESOURCEW(1)` 取窗口与任务栏图标，所以资源管理器、任务栏、标题栏三处是同一个图标。
`.rc` 里加了 `#pragma code_page(65001)`，否则 rc.exe 按 ANSI 解 UTF-8，中文版本信息会报 RC2133。

## 源清单：不写死

内置的那几个源只是**首次启动的兜底**。正常流程是：

1. 启动时读 `config.json` 里的 `feed`（默认 `https://raw.githubusercontent.com/WDXwang/maccms-source-checker/main/output/libretv_apis.json`，
   社区每天跑一遍可用性检测的结果），超过 12 小时就自动拉一次；
2. 清单格式是 `{"updated": "...", "apis": [{"name": "...", "api": "..."}]}`，也兼容裸数组；
3. 合并规则：**手动添加的源永远排最前并保留**；在线条目按接口地址去重，你之前关掉的源保持关闭
   （否则一刷新就把设置改回去）；最多取 24 个，避免同时探活太多站点；
4. 拉不到就保留原列表并提示原因，不影响使用。设置页 →「源清单（在线更新）」可以改地址、点「立即更新」。

## 滚动性能（实测）

原来滚动一卡一卡的，量出来是**每帧 47ms**（≈20fps），现在 **17–22ms**（≈50fps）。
根因在 aino 的 `draw_image`：每个目标像素都重算一遍逆矩阵，再做 3 次浮点除法
（把预乘累加还原成直通 alpha）。这段已经**在 aino 仓库里修掉并推送**（见下），
聚影这边只剩两处配合：

| 改动 | 位置 | 效果 |
|---|---|---|
| 海报按目标物理像素预缩放（一次，下载线程里） | `app.cpp` `PosterCache` | 绘制时源与目标同尺寸 |
| 海报矩形对齐到整数物理像素 | `ui.cpp` `poster()` | 栅格列宽是 179.2 这类小数，落在半像素上就无法 1:1 贴图 |
| 文字截断不再逐字测量 | `ui.cpp` `elide()` | 原来每字一次字形布局，改前缀二分 + 缓存 |

aino 侧的修复（`perf(render)`，main 332bdee / Android f0c3653）：
逆变换提到循环外按行增量推进；四邻域都不透明时省掉反预乘的 3 次除法；
目标与源 1:1 整数对齐时双线性权重退化为 (1,0,0,0)，跳过滤波直接拷贝。
同机基准：缩放贴图 45.4ms → 21.6ms，1:1 贴图 45.4ms → 6.5ms。

复测方法：`JUYING_TIMING=1 JUYING_STRESS=1 ./build/juying.exe`，结果写到
`%LOCALAPPDATA%\JuYing\timing.log`。

## 交互约定（踩过的坑都在这）

- **点击 = 按下与抬起都在同一块区域、位移 < 8px**。早先按下边沿就触发，手机上滑动列表时按下先到，
  表现是「想滚动，结果打开了电影」；桌面上按住拖动也会误触。`ui.cpp` 里的 `tap()` 统一了这个语义。
- **滚动位置跟着内容走**：换片、换源、换分类、换标签都会把偏移归零，否则新内容会被旧偏移顶掉，屏幕一片空白，像卡死。
- **返回回到来的那一页**：搜索 → 详情 → 返回，回到搜索结果，不再一律跳回首页；详情页也支持 Esc。
- **列表加载可被打断**：网络慢时切换分类/源会立刻发起新请求，不再被 `list_loading` 吞掉（点了没反应）。
- **「继续播放」按钮与整行点击互斥**：按在按钮上的那次点击不会被整行接走，避免同时开播又跳详情。

## 实测结果（本机 Windows 11 / 2026-12）

| 项 | 数值 |
|---|---|
| exe 体积 | 0.87 MB（`/MT` 静态 CRT，无第三方 DLL） |
| 私有内存 | 约 25 MB（含 36 张海报缓存、CJK 字形） |
| 空闲 CPU | **0.00%**（10 秒采样；无事件时阻塞等待） |
| 播放链路 | 金鹰源 `jinyingm3u8` 解析出 m3u8 → VLC 起播；同一地址 VLC 转码 6 秒产出 396 KB TS（确认真的能解码） |
| APK | 1.03 MB，arm64-v8a，debug 签名，`apksigner verify` 通过 |

## 已知边界

- **不内嵌解码播放**。aino 是 CPU 光栅化的 UI 库，没有视频解码链路；硬塞 libmpv 会破坏「单头文件零依赖」。
  所以直链交给本机播放器：桌面探测 PotPlayer / VLC / mpv（VLC 会带 `--http-referrer`），Android 走
  `ACTION_VIEW` + `video/*` 让系统挑应用。找不到播放器时桌面会把链接复制到剪贴板。
- **直链寿命很短**。所以才有「解析 + 探活 + 换源」三层兜底；如果三层都失败会明确说「线路已过期」，不会让播放器弹黑屏。
- **Android 版没在真机/模拟器上跑过**（本机没有可用设备）。已验证「编译 → 打包 → d8 → 签名 → `apksigner verify`」，
  并确认 `libmain.so` 里含新代码；Java 桥（网络、BitmapFactory、Intent）的**运行时行为未验证**。
- Android 无剪贴板接入（aino 的已知限制），所以手机上「复制链接」会退化成提示不可用。
- 海报在 Android 上不是用 `aino::Image::load`（该后端不支持），而是 JNI 调 `BitmapFactory`
  解码后转 RGBA 塞进 `aino::Image`，并在像素里做圆角。

## 数据与配置

- 桌面：`%LOCALAPPDATA%\JuYing\config.json`（含 `feed` / `feed_time`）、`favs.json`、`hist.json`
- Android：应用内部数据目录（`ANativeActivity::internalDataPath`）
- 源清单优先用在线订阅（见上文），内置源仅在首次启动且拉取失败时兜底

## 说明

采集接口与片源均由第三方站点提供，本项目只做客户端聚合与播放调用，不存储、不分发任何视频内容。
请自行确认所在地区对内容来源的要求，仅作个人学习与自用。
