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
| 浏览 | 分类取自当前站点自报的 `class` 顶层节点（每个站叫法、数量都不一样），分类多时自动用下拉；滚到底自动接下一页 |
| 详情 | 海报、年份/地区/类型/评分、主演、简介（超长可展开）、线路与剧集 |
| 播放 | 解析播放地址（直链，或播放页里的 m3u8；master 列表自动挑码率）→ 验通第一个分片 → 交给本机播放器；本片线路与其它源**同时**开跑，谁先能放用谁 |
| 记录 | 收藏与播放记录本地持久化，详情页出现「继续 第X集」 |
| 榜单 | 热播推荐（实时热门剧集 + Netflix 电影）/ 院线正在上映 / 豆瓣高分；可一直下滑加载，点一部自动跨源找片 |
| 源清单 | **多份**在线清单并行拉取后合并（12 小时缓存），按主机去重、按清单自带的可用率排序；任一份挂掉不影响其它 |
| 源管理 | 开关、分类数量、自定义添加（名称 + 接口地址）；探测完自动把可用源排到前面 |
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
│   ├── feed.h / feed.cpp      在线源清单：结构无关的解析、按主机去重、按健康度排序
│   ├── douban.h / douban.cpp  豆瓣榜单（Netflix / 正在上映 / 豆瓣高分）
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

使用 Visual Studio 多配置生成器时，Release 程序位于 `build/Release/juying.exe`。
渲染回归检查和微基准可单独运行（不需要联网）：

```sh
cmake --build build --config Release --target jyrendercheck
./build/Release/jyrendercheck.exe
cmake --build build --config Release --target jyversioncheck
./build/Release/jyversioncheck.exe
```

检查覆盖不同 DPI、透明边缘、裁剪、位移、缩放、旋转及动画续帧；
图片与标量双线性参考实现逐像素对比，通道舍入误差最多 1/255，半透明行混合要求完全一致。
最后输出静止和亚像素滚动的图片绘制耗时；`--bench` 可只运行微基准。
基准同时覆盖详情背景与页面转场的缩放场景；`jyversioncheck` 检查正式版本号比较。

需要 Visual Studio（MSVC）与 Windows SDK（`rc.exe` 用于编图标资源）。

**Linux（X11）**

```sh
sudo apt install build-essential cmake ninja-build pkg-config \
    libx11-dev libfreetype-dev libfontconfig1-dev libcurl4-openssl-dev libjpeg-dev libpng-dev
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build      # 产物 build/juying
```

打 deb：`bash packaging/linux/make_deb.sh 0.2.0 build/juying dist`（需要 `dpkg-deb`）。

**Android（arm64）**

```sh
set JAVA_HOME=...\jdk-17
set ANDROID_HOME=...\Sdk
python android/build_apk.py            # 产物 android/build/juying.apk
python android/build_apk.py --doctor    # 只查工具链
```

需要 SDK Platform 35、Build-Tools、NDK 26+、CMake、JDK 17。首次构建会下载 FreeType 2.13.3 源码并校验 SHA256。

**三端产物由 CI 出**：推一个 `v*` tag 就会跑 `.github/workflows/release.yml`，
构建 Windows 安装器（exe）、Debian 包（deb）和 APK，并直接发到 Releases。
手动触发（workflow_dispatch）只出构件、不发布。本地打安装器：

```sh
python tools/make_installer.py --exe build/juying.exe --out dist
```

## 用法

- 「发现」页选源与分类浏览，点海报进详情，点剧集交给播放器；滚到底自动加载下一页，首页加载失败会自动换到下一个可用源。
- 「榜单」页三部榜单（热播推荐 / 院线 / 豆瓣高分），下滑连续加载，点条目自动在启用的源里按片名找同一条。
- 「搜索」跨所有启用的源聚合查询，结果按片名合并，卡片下方标注来自几个源。
- 「设置」里可改主题、指定播放器路径、启停源、添加自定义源，配置源清单地址并手动更新；
  「关于」里的「检查更新」会查 GitHub 最新 release，有新版本直接打开发布页。
- 桌面版可用 `JUYING_SIZE=390x760` 按手机比例启动，预览窄屏布局。

播放器：桌面自动探测 PotPlayer / VLC / mpv，都找不到时把链接复制到剪贴板；
Android 走 `ACTION_VIEW` + `video/*` 交给系统播放器。

## 数据

- 桌面：`%LOCALAPPDATA%\JuYing\config.json`（含源清单地址与更新时间）、`favs.json`、`hist.json`
- Android：应用内部数据目录（`ANativeActivity::internalDataPath`）

源清单默认同时拉三份（设置页可见各自状态）：ziyuanzhan 的每日可用性监控、libretv-source-list 的合并订阅、
maccms-source-checker。解析不绑定格式——`{"apis":[…]}`、`{"sources":[{"url":…}]}`、`{"data":[…]}`
甚至 TVBox 的 `{"sites":[…]}` 都能读；只认路径像苹果CMS 接口的地址（`provide/vod`、`api.php`），
跳过 `.js/.py/.jar` 这类爬虫规则。合并时按主机去重、保留手动添加的源与用户关掉的开关状态。

## 已知边界

- **不内嵌解码播放**。aino 是 CPU 光栅化的 UI 库，没有视频解码链路，所以直链交给本机播放器。
- **采集站的直链寿命很短**，经常 404 / 403 或只给播放页。应用会解析播放页里的 m3u8、
  取第一个分片验一次（播放列表能下但分片 403 的线路直接判死），
  并在本片线路全失效时换源；全部失败会明确提示，不会让播放器弹黑屏。
- **Android 版未在真机验证**：已验证编译、打包、`apksigner verify`，Java 桥的运行时行为未在设备上确认。
- Android 无剪贴板接入（aino 的已知限制），手机上「复制链接」会退化成提示。
- 海报在 Android 上用 `BitmapFactory`、Windows 上用 WIC、Linux 上用 libjpeg/libpng 解码，
  按目标像素预缩放后缓存（同一时间最多 5 个下载，避免一屏 20 张一起冲）。

## 说明

采集接口与片源均由第三方站点提供，本项目只做客户端聚合与播放调用，不存储、不分发任何视频内容。
请自行确认所在地区对内容来源的要求，仅作个人学习与自用。
