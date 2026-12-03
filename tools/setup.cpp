// 聚影 Windows 安装器：把内嵌的 JuYing.exe 释放到 %LOCALAPPDATA%\Programs\JuYing，
// 建桌面/开始菜单快捷方式，并登记到「应用和功能」。
//
//   JuYing-Setup.exe              交互安装
//   JuYing-Setup.exe /S           静默安装
//   JuYing-Setup.exe /uninstall   卸载（注册表里记的就是这个参数）
//
// 不写 Program Files、不要管理员权限：装到用户目录，双击即用。
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <string>

#include "version.h"

#ifndef JY_APP_EXE_NAME
#define JY_APP_EXE_NAME L"JuYing.exe"
#endif

namespace {

const wchar_t* kAppName = L"聚影";
const wchar_t* kUninstallKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\JuYing";

std::wstring join(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    if (a.back() == L'\\') return a + b;
    return a + L"\\" + b;
}

bool ensure_dir(const std::wstring& dir) {
    if (dir.empty()) return false;
    const int r = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    return r == ERROR_SUCCESS || r == ERROR_ALREADY_EXISTS || r == ERROR_FILE_EXISTS;
}

std::wstring local_appdata() {
    wchar_t buf[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, buf))) return buf;
    return std::wstring();
}

std::wstring desktop_dir() {
    wchar_t buf[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, buf))) return buf;
    return std::wstring();
}

std::wstring programs_dir() {
    wchar_t buf[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROGRAMS, nullptr, 0, buf))) return buf;
    return std::wstring();
}

bool write_file(const std::wstring& path, const void* data, DWORD size) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(f, data, size, &written, nullptr) != 0 && written == size;
    CloseHandle(f);
    return ok;
}

// 资源 2 = 内嵌的 JuYing.exe
bool extract_app(const std::wstring& dest) {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(2), RT_RCDATA);
    if (!res) return false;
    HGLOBAL g = LoadResource(nullptr, res);
    if (!g) return false;
    void* data = LockResource(g);
    const DWORD size = SizeofResource(nullptr, res);
    if (!data || !size) return false;
    return write_file(dest, data, size);
}

bool make_shortcut(const std::wstring& lnk, const std::wstring& target, const std::wstring& workdir) {
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))))
        return false;
    link->SetPath(target.c_str());
    link->SetWorkingDirectory(workdir.c_str());
    link->SetIconLocation(target.c_str(), 0);
    link->SetDescription(L"聚影 · 影视聚合播放器");
    IPersistFile* file = nullptr;
    bool ok = false;
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file)))) {
        ok = SUCCEEDED(file->Save(lnk.c_str(), TRUE));
        file->Release();
    }
    link->Release();
    return ok;
}

void register_uninstall(const std::wstring& uninstall_exe, const std::wstring& install_dir) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kUninstallKey, 0, nullptr, 0, KEY_WRITE, nullptr, &key,
                        nullptr) != ERROR_SUCCESS)
        return;
    auto set_sz = [&](const wchar_t* name, const std::wstring& value) {
        RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                       DWORD((value.size() + 1) * sizeof(wchar_t)));
    };
    set_sz(L"DisplayName", L"聚影");
    set_sz(L"DisplayVersion", L"" JY_VERSION);
    set_sz(L"Publisher", L"sudoevolve");
    set_sz(L"DisplayIcon", join(install_dir, JY_APP_EXE_NAME));
    set_sz(L"InstallLocation", install_dir);
    set_sz(L"UninstallString", L"\"" + uninstall_exe + L"\" /uninstall");
    set_sz(L"QuietUninstallString", L"\"" + uninstall_exe + L"\" /uninstall /S");
    set_sz(L"HelpLink", L"https://github.com/sudoevolve/juying");
    set_sz(L"URLInfoAbout", L"https://github.com/sudoevolve/juying");
    DWORD one = 1;
    RegSetValueExW(key, L"NoModify", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof one);
    RegSetValueExW(key, L"NoRepair", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof one);
    RegCloseKey(key);
}

void unregister_uninstall() {
    RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallKey);
}

int install(bool silent) {
    const std::wstring base = local_appdata();
    if (base.empty()) {
        if (!silent) MessageBoxW(nullptr, L"找不到用户数据目录，安装中止。", L"聚影", MB_ICONERROR);
        return 1;
    }
    const std::wstring dir = join(base, L"Programs\\JuYing");
    const std::wstring app = join(dir, JY_APP_EXE_NAME);
    const std::wstring uninstaller = join(dir, L"Uninstall.exe");

    if (!silent) {
        const std::wstring msg = std::wstring(L"将安装聚影 v" JY_VERSION L" 到：\n") + dir +
                                 L"\n\n同时创建桌面与开始菜单快捷方式。\n不需要管理员权限。";
        if (MessageBoxW(nullptr, msg.c_str(), L"聚影 安装程序", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK)
            return 2;
    }
    if (!ensure_dir(dir)) {
        if (!silent) MessageBoxW(nullptr, L"创建安装目录失败。", L"聚影", MB_ICONERROR);
        return 1;
    }
    if (!extract_app(app)) {
        if (!silent) MessageBoxW(nullptr, L"释放程序文件失败（安装包可能损坏）。", L"聚影", MB_ICONERROR);
        return 1;
    }

    // 卸载器 = 安装器自己的一份拷贝
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    CopyFileW(self, uninstaller.c_str(), FALSE);

    const std::wstring desktop = join(desktop_dir(), L"聚影.lnk");
    const std::wstring start = join(programs_dir(), L"聚影.lnk");
    make_shortcut(desktop, app, dir);
    make_shortcut(start, app, dir);
    register_uninstall(uninstaller, dir);

    if (silent) return 0;
    if (MessageBoxW(nullptr, L"安装完成。要现在启动聚影吗？", L"聚影",
                    MB_YESNO | MB_ICONINFORMATION) == IDYES) {
        ShellExecuteW(nullptr, L"open", app.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
    }
    return 0;
}

int uninstall(bool silent) {
    if (!silent) {
        if (MessageBoxW(nullptr, L"确定卸载聚影？\n收藏和播放记录会保留在数据目录里。", L"聚影 卸载",
                        MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
            return 2;
    }
    const std::wstring base = local_appdata();
    const std::wstring dir = join(base, L"Programs\\JuYing");
    const std::wstring app = join(dir, JY_APP_EXE_NAME);

    DeleteFileW(join(desktop_dir(), L"聚影.lnk").c_str());
    DeleteFileW(join(programs_dir(), L"聚影.lnk").c_str());
    unregister_uninstall();

    // 先删程序本体，再把自己标记成重启后删除（正在运行的 exe 删不掉）
    DeleteFileW(app.c_str());
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (!DeleteFileW(self)) MoveFileExW(self, nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    RemoveDirectoryW(dir.c_str());
    if (!silent) MessageBoxW(nullptr, L"已卸载。", L"聚影", MB_ICONINFORMATION);
    return 0;
}

}  // namespace

int APIENTRY wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool silent = false;
    bool remove = false;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"/S" || a == L"-s" || a == L"/silent") silent = true;
        else if (a == L"/uninstall" || a == L"--uninstall") remove = true;
    }
    if (argv) LocalFree(argv);

    const int rc = remove ? uninstall(silent) : install(silent);
    CoUninitialize();
    return rc;
}
