cmake_minimum_required(VERSION 3.20)
project(juying CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    # 静态链接 CRT：目标机不用装 VC 运行库
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_executable(juying WIN32
    src/main.cpp
    src/app.cpp
    src/api.cpp
    src/ui.cpp
    src/feed.cpp
    src/douban.cpp
    src/stream.cpp
    src/net_win.cpp
)

target_include_directories(juying PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

if(MSVC)
    # 图标 + 版本信息（rc.exe 由构建脚本补齐 SDK 路径）
    target_sources(juying PRIVATE res/app.rc)
    target_compile_options(juying PRIVATE /utf-8 /EHsc /W3 /permissive-)
    # WIN32 子系统默认要 WinMain；这里仍用标准 main()，显式指定入口
    target_link_options(juying PRIVATE /ENTRY:mainCRTStartup)
else()
    target_compile_options(juying PRIVATE -O2 -Wall)
endif()

target_link_libraries(juying PRIVATE
    user32 gdi32 ole32 oleaut32 windowscodecs winhttp shell32 advapi32 uuid
)

# 开发期诊断台：不走 GUI，直接跑「列表 → 详情 → 直链探活」
add_executable(jyprobe
    tools/diag.cpp
    src/api.cpp
    src/stream.cpp
    src/douban.cpp
    src/net_win.cpp
)
target_include_directories(jyprobe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(MSVC)
    target_compile_options(jyprobe PRIVATE /utf-8 /EHsc /W3)
endif()
target_link_libraries(jyprobe PRIVATE ole32 oleaut32 windowscodecs winhttp shell32)
