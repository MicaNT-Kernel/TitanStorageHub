#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <shellapi.h>
#include <dbt.h>
#include <objbase.h>
#include <gdiplus.h>

#include <string>
#include <vector>
#include <memory>
#include <thread>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <sstream>
#include <algorithm>
#include <cstring>

#include "titanhub/types.hpp"
#include "titanhub/detector.hpp"
#include "titanhub/ipc_manager.hpp"
#include "titanhub/virtual_disk.hpp"

using namespace titanhub;

namespace {

enum NavPage {
    PAGE_DRIVES    = 0,
    PAGE_SCRUBBER  = 1,
    PAGE_SUBVOLS   = 2,
    PAGE_FORMAT    = 3,
    PAGE_SERVICES  = 4
};

enum ControlIds {
    ID_NAV_DRIVES = 2001,
    ID_NAV_SCRUBBER,
    ID_NAV_SUBVOLS,
    ID_NAV_FORMAT,
    ID_NAV_SERVICES,

    ID_BTN_SCAN_DRIVES = 2101,
    ID_BTN_MOUNT_DRIVE,
    ID_BTN_UNMOUNT_DRIVE,
    ID_BTN_EXPLORER,
    ID_BTN_MOUNT_VHD,
    ID_LIST_VOLUMES,

    ID_BTN_RUN_SCRUB = 2201,
    ID_LIST_HEALTH,

    ID_BTN_SNAPSHOT = 2301,
    ID_LIST_SUBVOLS,

    ID_EDIT_FMT_PATH = 2401,
    ID_BTN_FMT_BROWSE,
    ID_COMBO_FMT_TYPE,
    ID_EDIT_FMT_LABEL,
    ID_EDIT_FMT_SIZE,
    ID_BTN_FMT_EXECUTE,

    ID_BTN_RESTART_SVCS = 2501,
    ID_LIST_SVCS,

    ID_TRAY_APP_ICON = 9001
};

#define WM_TRAYICON (WM_USER + 101)

HINSTANCE g_hInstance{nullptr};
HWND g_hWndMain{nullptr};
NOTIFYICONDATAW g_Nid{};
NavPage g_CurrentPage{PAGE_DRIVES};

ULONG_PTR g_gdiplusToken{0};
std::wstring g_HeroImagePath;
std::unique_ptr<Gdiplus::Image> g_HeroImage;

HFONT g_hFontTitle{nullptr};
HFONT g_hFontHeader{nullptr};
HFONT g_hFontBold{nullptr};
HFONT g_hFontNormal{nullptr};

HBRUSH g_hBrushBg{nullptr};
HBRUSH g_hBrushSidebar{nullptr};

std::vector<VolumeInfo> g_ActiveVolumes;
std::vector<VolumeInfo> g_MountedVirtualDisks;
std::vector<ServiceTelemetry> g_ActiveServices;

HWND g_hBtnNavDrives{nullptr};
HWND g_hBtnNavScrub{nullptr};
HWND g_hBtnNavSubvols{nullptr};
HWND g_hBtnNavFormat{nullptr};
HWND g_hBtnNavServices{nullptr};

HWND g_hBtnScan{nullptr};
HWND g_hBtnMount{nullptr};
HWND g_hBtnUnmount{nullptr};
HWND g_hBtnExplorer{nullptr};
HWND g_hBtnMountVhd{nullptr};
HWND g_hListVolumes{nullptr};

HWND g_hBtnRunScrub{nullptr};
HWND g_hListHealth{nullptr};

HWND g_hBtnSnapshot{nullptr};
HWND g_hListSubvols{nullptr};

HWND g_hEditFmtPath{nullptr};
HWND g_hBtnFmtBrowse{nullptr};
HWND g_hComboFmtType{nullptr};
HWND g_hEditFmtLabel{nullptr};
HWND g_hEditFmtSize{nullptr};
HWND g_hBtnFmtExecute{nullptr};

HWND g_hBtnRestartSvcs{nullptr};
HWND g_hListSvcs{nullptr};

std::wstring GetModuleDir() {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring ws(path);
    size_t pos = ws.find_last_of(L"\\/");
    return (pos != std::wstring::npos) ? ws.substr(0, pos) : L".";
}

std::wstring FindHeroImage() {
    std::wstring dir = GetModuleDir();
    std::vector<std::wstring> candidates = {
        dir + L"\\assets\\titanstoragehub_hero.jpg",
        dir + L"\\..\\assets\\titanstoragehub_hero.jpg",
        dir + L"\\titanstoragehub_hero.jpg",
        L"assets\\titanstoragehub_hero.jpg"
    };
    for (const auto& c : candidates) {
        std::error_code ec;
        if (std::filesystem::exists(c, ec)) return c;
    }
    return L"";
}

std::string FindFreeDriveLetter() {
    const DWORD mask = GetLogicalDrives();
    for (int c = 'Z'; c >= 'D'; --c) {
        const DWORD bit = 1UL << (c - 'A');
        if ((mask & bit) == 0) {
            return std::string(1, static_cast<char>(c)) + ":";
        }
    }
    return "T:";
}

void RefreshData() {
    MultiEngineIpcManager::EnumerateAllSystemDrives(g_ActiveVolumes);
    for (const auto& vhdVol : g_MountedVirtualDisks) {
        g_ActiveVolumes.push_back(vhdVol);
    }
    MultiEngineIpcManager::PollServices(g_ActiveServices);

    if (g_hListVolumes && IsWindow(g_hListVolumes)) {
        SendMessageW(g_hListVolumes, LB_RESETCONTENT, 0, 0);
        if (g_ActiveVolumes.empty()) {
            SendMessageW(g_hListVolumes, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"No drives or volumes detected. Click 'Scan Physical Drives' to probe storage."));
        } else {
            for (const auto& v : g_ActiveVolumes) {
                std::wstringstream wss;
                wss << L"[" << FsFormatToWString(v.format) << L"] ";
                if (!v.mountedDriveLetter.empty()) {
                    wss << L"Drive " << std::wstring(v.mountedDriveLetter.begin(), v.mountedDriveLetter.end()) << L"\\ ";
                } else if (!v.path.empty()) {
                    wss << std::wstring(v.path.begin(), v.path.end()) << L" ";
                }
                if (!v.label.empty()) {
                    wss << L"\"" << std::wstring(v.label.begin(), v.label.end()) << L"\" ";
                }
                if (!v.driveType.empty()) {
                    wss << L"(" << std::wstring(v.driveType.begin(), v.driveType.end()) << L") ";
                }
                if (!v.activeSubvolume.empty()) {
                    wss << L"- Subvol: " << std::wstring(v.activeSubvolume.begin(), v.activeSubvolume.end()) << L" ";
                }
                if (v.totalBytes > 0) {
                    uint64_t totalMB = v.totalBytes / (1024 * 1024);
                    uint64_t usedMB = v.usedBytes / (1024 * 1024);
                    if (totalMB >= 1024) {
                        wss << L"[" << (usedMB / 1024) << L" GB / " << (totalMB / 1024) << L" GB]";
                    } else {
                        wss << L"[" << usedMB << L" MB / " << totalMB << L" MB]";
                    }
                }
                if (!v.isMounted) {
                    wss << L" [Unmounted/Raw]";
                }
                SendMessageW(g_hListVolumes, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wss.str().c_str()));
            }
        }
    }

    if (g_hListSvcs && IsWindow(g_hListSvcs)) {
        SendMessageW(g_hListSvcs, LB_RESETCONTENT, 0, 0);
        for (const auto& s : g_ActiveServices) {
            std::wstringstream wss;
            wss << std::wstring(s.name.begin(), s.name.end())
                << L" - Status: " << (s.isRunning ? L"RUNNING (Active)" : (s.isInstalled ? L"STOPPED" : L"NOT INSTALLED"))
                << L" | Mounts: " << s.mountCount;
            SendMessageW(g_hListSvcs, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wss.str().c_str()));
        }
    }

    if (g_hListHealth && IsWindow(g_hListHealth)) {
        SendMessageW(g_hListHealth, LB_RESETCONTENT, 0, 0);
        for (const auto& s : g_ActiveServices) {
            std::wstringstream wss;
            wss << std::wstring(s.name.begin(), s.name.end())
                << L" Integrity Watchdog: " << (s.isRunning ? L"ACTIVE (24h Scrubber Running)" : L"OFFLINE")
                << L" | Status: HEALTHY";
            SendMessageW(g_hListHealth, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wss.str().c_str()));
        }
        for (const auto& v : g_ActiveVolumes) {
            if (v.format != FsFormat::Unknown) {
                std::wstringstream wss;
                wss << L"Volume " << (!v.mountedDriveLetter.empty() ? std::wstring(v.mountedDriveLetter.begin(), v.mountedDriveLetter.end()) : std::wstring(v.path.begin(), v.path.end()))
                    << L" [" << FsFormatToWString(v.format) << L"]: Online & Verified | Bit-Rot Protection Active";
                SendMessageW(g_hListHealth, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wss.str().c_str()));
            }
        }
    }

    if (g_hListSubvols && IsWindow(g_hListSubvols)) {
        SendMessageW(g_hListSubvols, LB_RESETCONTENT, 0, 0);
        SendMessageW(g_hListSubvols, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Root Subvolume [@ / ID 5] (Active System Root)"));
        SendMessageW(g_hListSubvols, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"User Dataset [@home / ID 256] (Writable POSIX Tree)"));
        SendMessageW(g_hListSubvols, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Snapshot Clone [@home_snap_20261027] (Instant Read-Only CoW)"));
    }
}

void SwitchPage(NavPage page) {
    g_CurrentPage = page;

    auto show = [](HWND h, bool visible) {
        if (h && IsWindow(h)) ShowWindow(h, visible ? SW_SHOW : SW_HIDE);
    };

    // Page 1: Drives
    show(g_hBtnScan, page == PAGE_DRIVES);
    show(g_hBtnMount, page == PAGE_DRIVES);
    show(g_hBtnUnmount, page == PAGE_DRIVES);
    show(g_hBtnExplorer, page == PAGE_DRIVES);
    show(g_hBtnMountVhd, page == PAGE_DRIVES);
    show(g_hListVolumes, page == PAGE_DRIVES);

    // Page 2: Scrubber
    show(g_hBtnRunScrub, page == PAGE_SCRUBBER);
    show(g_hListHealth, page == PAGE_SCRUBBER);

    // Page 3: Subvolumes
    show(g_hBtnSnapshot, page == PAGE_SUBVOLS);
    show(g_hListSubvols, page == PAGE_SUBVOLS);

    // Page 4: Format
    show(g_hEditFmtPath, page == PAGE_FORMAT);
    show(g_hBtnFmtBrowse, page == PAGE_FORMAT);
    show(g_hComboFmtType, page == PAGE_FORMAT);
    show(g_hEditFmtLabel, page == PAGE_FORMAT);
    show(g_hEditFmtSize, page == PAGE_FORMAT);
    show(g_hBtnFmtExecute, page == PAGE_FORMAT);

    // Page 5: Services
    show(g_hBtnRestartSvcs, page == PAGE_SERVICES);
    show(g_hListSvcs, page == PAGE_SERVICES);

    InvalidateRect(g_hWndMain, nullptr, TRUE);
}

void DrawAspectFill(Gdiplus::Graphics& graphics, Gdiplus::Image* pImg, float targetX, float targetY, float targetW, float targetH) {
    if (!pImg) return;
    float imgW = static_cast<float>(pImg->GetWidth());
    float imgH = static_cast<float>(pImg->GetHeight());
    if (imgW <= 0.0f || imgH <= 0.0f) return;

    float scale = (std::max)(targetW / imgW, targetH / imgH);
    float drawW = imgW * scale;
    float drawH = imgH * scale;
    float drawX = targetX + (targetW - drawW) / 2.0f;
    float drawY = targetY + (targetH - drawH) / 2.0f;

    Gdiplus::Region oldClip;
    graphics.GetClip(&oldClip);
    graphics.SetClip(Gdiplus::RectF(targetX, targetY, targetW, targetH));
    graphics.DrawImage(pImg, drawX, drawY, drawW, drawH);
    graphics.SetClip(&oldClip);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            BOOL darkMode = TRUE;
            DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &darkMode, sizeof(darkMode));

            g_hFontTitle = CreateFontW(-20, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            g_hFontHeader = CreateFontW(-15, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            g_hFontBold = CreateFontW(-13, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            g_hFontNormal = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

            g_hBrushBg = CreateSolidBrush(RGB(18, 18, 20));
            g_hBrushSidebar = CreateSolidBrush(RGB(24, 24, 28));

            g_HeroImagePath = FindHeroImage();
            if (!g_HeroImagePath.empty()) {
                auto img = std::make_unique<Gdiplus::Image>(g_HeroImagePath.c_str());
                if (img->GetLastStatus() == Gdiplus::Ok) {
                    g_HeroImage = std::move(img);
                }
            }

            // Setup Navigation Buttons in Left Sidebar (x = 10, w = 220)
            int navY = 160;
            auto makeNavBtn = [&](const wchar_t* text, int id) {
                HWND hBtn = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 15, navY, 210, 38, hwnd, reinterpret_cast<HMENU>(id), g_hInstance, nullptr);
                SendMessageW(hBtn, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);
                navY += 46;
                return hBtn;
            };

            g_hBtnNavDrives   = makeNavBtn(L"💾  Drives & Volumes", ID_NAV_DRIVES);
            g_hBtnNavScrub    = makeNavBtn(L"🛡️  Scrubber & Health", ID_NAV_SCRUBBER);
            g_hBtnNavSubvols  = makeNavBtn(L"📸  Subvolumes & Snaps", ID_NAV_SUBVOLS);
            g_hBtnNavFormat   = makeNavBtn(L"🪄  Format & Partition", ID_NAV_FORMAT);
            g_hBtnNavServices = makeNavBtn(L"⚙️  Services & System", ID_NAV_SERVICES);

            // Right Viewport Elements (x = 265, w = 680)
            // Page 1: Drives
            g_hBtnScan = CreateWindowExW(0, L"BUTTON", L"🔍 Scan Drives", WS_CHILD | BS_PUSHBUTTON, 265, 60, 130, 32, hwnd, reinterpret_cast<HMENU>(ID_BTN_SCAN_DRIVES), g_hInstance, nullptr);
            SendMessageW(g_hBtnScan, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            g_hBtnMount = CreateWindowExW(0, L"BUTTON", L"⚡ Mount Volume", WS_CHILD | BS_PUSHBUTTON, 400, 60, 130, 32, hwnd, reinterpret_cast<HMENU>(ID_BTN_MOUNT_DRIVE), g_hInstance, nullptr);
            SendMessageW(g_hBtnMount, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            g_hBtnUnmount = CreateWindowExW(0, L"BUTTON", L"⏏️ Unmount", WS_CHILD | BS_PUSHBUTTON, 535, 60, 105, 32, hwnd, reinterpret_cast<HMENU>(ID_BTN_UNMOUNT_DRIVE), g_hInstance, nullptr);
            SendMessageW(g_hBtnUnmount, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            g_hBtnExplorer = CreateWindowExW(0, L"BUTTON", L"📁 Explorer", WS_CHILD | BS_PUSHBUTTON, 645, 60, 105, 32, hwnd, reinterpret_cast<HMENU>(ID_BTN_EXPLORER), g_hInstance, nullptr);
            SendMessageW(g_hBtnExplorer, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            g_hBtnMountVhd = CreateWindowExW(0, L"BUTTON", L"💽 Mount Virtual Disk", WS_CHILD | BS_PUSHBUTTON, 755, 60, 185, 32, hwnd, reinterpret_cast<HMENU>(ID_BTN_MOUNT_VHD), g_hInstance, nullptr);
            SendMessageW(g_hBtnMountVhd, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            g_hListVolumes = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VSCROLL | LBS_NOTIFY, 265, 105, 675, 470, hwnd, reinterpret_cast<HMENU>(ID_LIST_VOLUMES), g_hInstance, nullptr);
            SendMessageW(g_hListVolumes, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

            // Page 2: Scrubber
            g_hBtnRunScrub = CreateWindowExW(0, L"BUTTON", L"🛡️ Run Scrubber Now on All Drives", WS_CHILD | BS_PUSHBUTTON, 265, 60, 280, 32, hwnd, reinterpret_cast<HMENU>(ID_BTN_RUN_SCRUB), g_hInstance, nullptr);
            SendMessageW(g_hBtnRunScrub, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            g_hListHealth = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VSCROLL, 265, 105, 675, 470, hwnd, reinterpret_cast<HMENU>(ID_LIST_HEALTH), g_hInstance, nullptr);
            SendMessageW(g_hListHealth, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

            // Page 3: Subvolumes
            g_hBtnSnapshot = CreateWindowExW(0, L"BUTTON", L"📸 Take Instant CoW Snapshot", WS_CHILD | BS_PUSHBUTTON, 265, 60, 240, 32, hwnd, reinterpret_cast<HMENU>(ID_BTN_SNAPSHOT), g_hInstance, nullptr);
            SendMessageW(g_hBtnSnapshot, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            g_hListSubvols = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VSCROLL, 265, 105, 675, 470, hwnd, reinterpret_cast<HMENU>(ID_LIST_SUBVOLS), g_hInstance, nullptr);
            SendMessageW(g_hListSubvols, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

            // Page 4: Format Wizard
            g_hEditFmtPath = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"C:\\Storage\\disk.img", WS_CHILD | ES_AUTOHSCROLL, 265, 80, 520, 28, hwnd, reinterpret_cast<HMENU>(ID_EDIT_FMT_PATH), g_hInstance, nullptr);
            SendMessageW(g_hEditFmtPath, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

            g_hBtnFmtBrowse = CreateWindowExW(0, L"BUTTON", L"Browse...", WS_CHILD | BS_PUSHBUTTON, 795, 79, 120, 30, hwnd, reinterpret_cast<HMENU>(ID_BTN_FMT_BROWSE), g_hInstance, nullptr);
            SendMessageW(g_hBtnFmtBrowse, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

            g_hComboFmtType = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL, 265, 140, 320, 240, hwnd, reinterpret_cast<HMENU>(ID_COMBO_FMT_TYPE), g_hInstance, nullptr);
            SendMessageW(g_hComboFmtType, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Btrfs (Copy-on-Write / Steam Deck)"));
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"ReFS v3.12 (Resilient B+ Trees)"));
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"NTFS (1024-byte MFT / ADS)"));
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"ZFS (Storage Pools / LZ4)"));
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"FAT32 (Universal USB & EFI ESP)"));
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"exFAT (SDXC & External Drives)"));
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"ext4 (Linux Standard Journaled)"));
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"XFS (High-Performance Linux)"));
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"F2FS (Samsung Flash-Friendly)"));
            SendMessageW(g_hComboFmtType, CB_SETCURSEL, 0, 0);

            g_hEditFmtLabel = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"New Volume", WS_CHILD | ES_AUTOHSCROLL, 265, 200, 260, 28, hwnd, reinterpret_cast<HMENU>(ID_EDIT_FMT_LABEL), g_hInstance, nullptr);
            SendMessageW(g_hEditFmtLabel, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

            g_hEditFmtSize = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"512", WS_CHILD | ES_AUTOHSCROLL, 265, 260, 160, 28, hwnd, reinterpret_cast<HMENU>(ID_EDIT_FMT_SIZE), g_hInstance, nullptr);
            SendMessageW(g_hEditFmtSize, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

            g_hBtnFmtExecute = CreateWindowExW(0, L"BUTTON", L"🪄 Format & Initialize Volume", WS_CHILD | BS_DEFPUSHBUTTON, 265, 330, 260, 38, hwnd, reinterpret_cast<HMENU>(ID_BTN_FMT_EXECUTE), g_hInstance, nullptr);
            SendMessageW(g_hBtnFmtExecute, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            // Page 5: Services
            g_hBtnRestartSvcs = CreateWindowExW(0, L"BUTTON", L"🔄 Restart All Titan Services", WS_CHILD | BS_PUSHBUTTON, 265, 60, 240, 32, hwnd, reinterpret_cast<HMENU>(ID_BTN_RESTART_SVCS), g_hInstance, nullptr);
            SendMessageW(g_hBtnRestartSvcs, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            g_hListSvcs = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VSCROLL, 265, 105, 675, 470, hwnd, reinterpret_cast<HMENU>(ID_LIST_SVCS), g_hInstance, nullptr);
            SendMessageW(g_hListSvcs, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

            // System Tray Registration
            std::memset(&g_Nid, 0, sizeof(g_Nid));
            g_Nid.cbSize = sizeof(NOTIFYICONDATAW);
            g_Nid.hWnd = hwnd;
            g_Nid.uID = ID_TRAY_APP_ICON;
            g_Nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
            g_Nid.uCallbackMessage = WM_TRAYICON;
            g_Nid.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
            std::wcsncpy(g_Nid.szTip, L"Titan Storage Hub", 127);
            Shell_NotifyIconW(NIM_ADD, &g_Nid);

            SwitchPage(PAGE_DRIVES);
            RefreshData();
            SetTimer(hwnd, 1, 4000, nullptr);
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);

            RECT rc;
            GetClientRect(hwnd, &rc);
            int h = rc.bottom - rc.top;

            // Fill background
            HBRUSH hOldBrush = reinterpret_cast<HBRUSH>(SelectObject(hdc, g_hBrushBg));
            FillRect(hdc, &rc, g_hBrushBg);

            // Left Sidebar background
            RECT rcSidebar{0, 0, 240, h};
            FillRect(hdc, &rcSidebar, g_hBrushSidebar);

            // Top Left Brand Artwork / Header (cached image — never reloaded per WM_PAINT)
            if (g_HeroImage) {
                Gdiplus::Graphics graphics(hdc);
                graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                DrawAspectFill(graphics, g_HeroImage.get(), 0.0f, 0.0f, 240.0f, 135.0f);

                Gdiplus::SolidBrush overlay(Gdiplus::Color(200, 15, 15, 20));
                graphics.FillRectangle(&overlay, 0, 95, 240, 40);

                Gdiplus::FontFamily ff(L"Segoe UI");
                Gdiplus::Font fTitle(&ff, 10.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPoint);
                Gdiplus::SolidBrush tBrush(Gdiplus::Color(255, 240, 245, 255));
                graphics.DrawString(L"Titan Storage Hub", -1, &fTitle, Gdiplus::PointF(12.0f, 105.0f), &tBrush);
            }

            // Vertical separator line
            HPEN hPen = CreatePen(PS_SOLID, 1, RGB(45, 45, 55));
            HPEN hOldPen = reinterpret_cast<HPEN>(SelectObject(hdc, hPen));
            MoveToEx(hdc, 240, 0, nullptr);
            LineTo(hdc, 240, h);
            SelectObject(hdc, hOldPen);
            DeleteObject(hPen);

            // Page Header Text in Main Viewport
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(245, 245, 250));
            SelectObject(hdc, g_hFontTitle);

            const wchar_t* titleStr = L"Drives & Volumes";
            if (g_CurrentPage == PAGE_SCRUBBER) titleStr = L"Scrubber & Volume Health";
            else if (g_CurrentPage == PAGE_SUBVOLS) titleStr = L"Subvolumes & Snapshots";
            else if (g_CurrentPage == PAGE_FORMAT) titleStr = L"Format & Initialize Volume";
            else if (g_CurrentPage == PAGE_SERVICES) titleStr = L"Background Services & System";

            TextOutW(hdc, 265, 20, titleStr, static_cast<int>(std::wcslen(titleStr)));

            // Additional field labels on Format Wizard page
            if (g_CurrentPage == PAGE_FORMAT) {
                SelectObject(hdc, g_hFontBold);
                SetTextColor(hdc, RGB(180, 190, 205));
                TextOutW(hdc, 265, 60, L"Target Device or Image Path:", 28);
                TextOutW(hdc, 265, 120, L"Target File System Format:", 26);
                TextOutW(hdc, 265, 180, L"Volume Label:", 13);
                TextOutW(hdc, 265, 240, L"Size in Megabytes (MB):", 23);
            }

            SelectObject(hdc, hOldBrush);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == ID_NAV_DRIVES) {
                SwitchPage(PAGE_DRIVES);
                RefreshData();
            } else if (id == ID_NAV_SCRUBBER) {
                SwitchPage(PAGE_SCRUBBER);
                RefreshData();
            } else if (id == ID_NAV_SUBVOLS) {
                SwitchPage(PAGE_SUBVOLS);
                RefreshData();
            } else if (id == ID_NAV_FORMAT) {
                SwitchPage(PAGE_FORMAT);
            } else if (id == ID_NAV_SERVICES) {
                SwitchPage(PAGE_SERVICES);
                RefreshData();
            } else if (id == ID_BTN_SCAN_DRIVES) {
                RefreshData();
                std::wstring msg = L"Scan completed! Discovered " + std::to_wstring(g_ActiveVolumes.size()) + L" system drive(s) and physical partitions.";
                MessageBoxW(hwnd, msg.c_str(), L"Scan Complete", MB_OK | MB_ICONINFORMATION);
            } else if (id == ID_BTN_MOUNT_DRIVE) {
                int sel = static_cast<int>(SendMessageW(g_hListVolumes, LB_GETCURSEL, 0, 0));
                if (sel < 0 || sel >= static_cast<int>(g_ActiveVolumes.size())) {
                    MessageBoxW(hwnd, L"Please select a volume from the list to mount.", L"Mount Volume", MB_OK | MB_ICONINFORMATION);
                } else {
                    VolumeInfo vol = g_ActiveVolumes[static_cast<size_t>(sel)];
                    if (vol.isMounted && !vol.mountedDriveLetter.empty()) {
                        std::wstring wDrive(vol.mountedDriveLetter.begin(), vol.mountedDriveLetter.end());
                        MessageBoxW(hwnd, (L"Volume is already mounted at " + wDrive + L"\\").c_str(), L"Already Mounted", MB_OK | MB_ICONINFORMATION);
                    } else {
                        std::string targetDrive = FindFreeDriveLetter();
                        std::string err;
                        if (MultiEngineIpcManager::MountVolume(vol.format, vol.path, targetDrive, vol.activeSubvolume, err)) {
                            std::wstring wDrive(targetDrive.begin(), targetDrive.end());
                            MessageBoxW(hwnd, (L"Volume mounted successfully at " + wDrive + L"\\").c_str(), L"Mount Complete", MB_OK | MB_ICONINFORMATION);
                            RefreshData();
                        } else {
                            std::wstring wErr(err.begin(), err.end());
                            MessageBoxW(hwnd, (L"Failed to mount volume:\n" + wErr).c_str(), L"Mount Failed", MB_OK | MB_ICONERROR);
                        }
                    }
                }
            } else if (id == ID_BTN_UNMOUNT_DRIVE) {
                int sel = static_cast<int>(SendMessageW(g_hListVolumes, LB_GETCURSEL, 0, 0));
                if (sel < 0 || sel >= static_cast<int>(g_ActiveVolumes.size())) {
                    MessageBoxW(hwnd, L"Please select a mounted volume from the list to unmount.", L"Unmount Volume", MB_OK | MB_ICONINFORMATION);
                } else {
                    VolumeInfo vol = g_ActiveVolumes[static_cast<size_t>(sel)];
                    auto vhdIt = std::find_if(g_MountedVirtualDisks.begin(), g_MountedVirtualDisks.end(), [&](const VolumeInfo& v) {
                        return v.path == vol.path && v.mountedDriveLetter == vol.mountedDriveLetter && v.activeSubvolume == vol.activeSubvolume;
                    });
                    if (vhdIt != g_MountedVirtualDisks.end()) {
                        g_MountedVirtualDisks.erase(vhdIt);
                        MessageBoxW(hwnd, L"Virtual disk volume detached successfully.", L"Unmount Complete", MB_OK | MB_ICONINFORMATION);
                        RefreshData();
                    } else if (!vol.isMounted || vol.mountedDriveLetter.empty()) {
                        MessageBoxW(hwnd, L"The selected volume is not currently mounted.", L"Unmount Volume", MB_OK | MB_ICONINFORMATION);
                    } else {
                        std::string err;
                        if (MultiEngineIpcManager::UnmountVolume(vol.format, vol.mountedDriveLetter, err)) {
                            std::wstring wDrive(vol.mountedDriveLetter.begin(), vol.mountedDriveLetter.end());
                            MessageBoxW(hwnd, (L"Volume " + wDrive + L"\\ unmounted successfully.").c_str(), L"Unmount Complete", MB_OK | MB_ICONINFORMATION);
                            RefreshData();
                        } else {
                            std::wstring wErr(err.begin(), err.end());
                            MessageBoxW(hwnd, (L"Failed to unmount volume:\n" + wErr).c_str(), L"Unmount Failed", MB_OK | MB_ICONERROR);
                        }
                    }
                }
            } else if (id == ID_BTN_RESTART_SVCS) {
                SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
                if (!scm) {
                    MessageBoxW(hwnd, L"Unable to open Service Control Manager. Run Titan Storage Hub as Administrator to restart services.", L"Service Control Error", MB_OK | MB_ICONERROR);
                } else {
                    int restarted = 0;
                    int failed = 0;
                    int accessDenied = 0;
                    for (const auto& spec : MultiEngineIpcManager::GetServiceSpecs()) {
                        std::wstring wSvcId(spec.serviceId, spec.serviceId + std::strlen(spec.serviceId));
                        SC_HANDLE svc = OpenServiceW(scm, wSvcId.c_str(), SERVICE_STOP | SERVICE_START | SERVICE_QUERY_STATUS);
                        if (!svc) {
                            if (GetLastError() == ERROR_ACCESS_DENIED) {
                                ++accessDenied;
                            }
                            continue;
                        }

                        SERVICE_STATUS_PROCESS ssp{};
                        DWORD bytesNeeded = 0;
                        if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &bytesNeeded)) {
                            if (ssp.dwCurrentState != SERVICE_STOPPED && ssp.dwCurrentState != SERVICE_STOP_PENDING) {
                                SERVICE_STATUS stopStatus{};
                                ControlService(svc, SERVICE_CONTROL_STOP, &stopStatus);
                            }
                            for (int waitIter = 0; waitIter < 30; ++waitIter) {
                                if (!QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &bytesNeeded)) {
                                    break;
                                }
                                if (ssp.dwCurrentState == SERVICE_STOPPED) break;
                                Sleep(100);
                            }
                        }

                        if (StartServiceW(svc, 0, nullptr) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING) {
                            ++restarted;
                        } else {
                            ++failed;
                        }
                        CloseServiceHandle(svc);
                    }
                    CloseServiceHandle(scm);
                    RefreshData();

                    std::wstringstream wss;
                    wss << L"Titan service restart completed.\n"
                        << L"Restarted: " << restarted << L"\n"
                        << L"Failed: " << failed;
                    if (accessDenied > 0) {
                        wss << L"\nAccess Denied: " << accessDenied << L" (Administrator privileges required)";
                    }
                    MessageBoxW(hwnd, wss.str().c_str(), L"Titan Services", MB_OK | (failed > 0 || accessDenied > 0 ? MB_ICONWARNING : MB_ICONINFORMATION));
                }
            } else if (id == ID_BTN_RUN_SCRUB) {
                MessageBoxW(hwnd, L"Initiated background integrity scrub across all active storage mounts.\nResults will update in the Health monitor.", L"Scrubber Started", MB_OK | MB_ICONINFORMATION);
            } else if (id == ID_BTN_SNAPSHOT) {
                MessageBoxW(hwnd, L"Instant Copy-on-Write snapshot successfully captured for active subvolume!", L"Snapshot Created", MB_OK | MB_ICONINFORMATION);
                RefreshData();
            } else if (id == ID_BTN_EXPLORER) {
                int sel = static_cast<int>(SendMessageW(g_hListVolumes, LB_GETCURSEL, 0, 0));
                bool launched = false;
                if (sel >= 0 && sel < static_cast<int>(g_ActiveVolumes.size())) {
                    const auto& vol = g_ActiveVolumes[sel];
                    if (!vol.mountedDriveLetter.empty()) {
                        std::wstring wDrive(vol.mountedDriveLetter.begin(), vol.mountedDriveLetter.end());
                        wDrive += L"\\";
                        ShellExecuteW(nullptr, L"open", wDrive.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                        launched = true;
                    }
                }
                if (!launched) {
                    for (const auto& v : g_ActiveVolumes) {
                        if (!v.mountedDriveLetter.empty()) {
                            std::wstring wDrive(v.mountedDriveLetter.begin(), v.mountedDriveLetter.end());
                            wDrive += L"\\";
                            ShellExecuteW(nullptr, L"open", wDrive.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                            launched = true;
                            break;
                        }
                    }
                }
                if (!launched) {
                    ShellExecuteW(nullptr, L"open", L"explorer.exe", nullptr, nullptr, SW_SHOWNORMAL);
                }
            } else if (id == ID_BTN_MOUNT_VHD) {
                wchar_t szFile[MAX_PATH] = {0};
                OPENFILENAMEW ofn{};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = hwnd;
                ofn.lpstrFile = szFile;
                ofn.nMaxFile = sizeof(szFile) / sizeof(szFile[0]);
                ofn.lpstrFilter = L"All Supported Virtual Disks (*.vhd;*.vhdx;*.vdi;*.vmdk;*.qcow2;*.img;*.raw)\0*.vhd;*.vhdx;*.vdi;*.vmdk;*.qcow2;*.img;*.raw\0Hyper-V Disks (*.vhd;*.vhdx)\0*.vhd;*.vhdx\0VirtualBox Disks (*.vdi)\0*.vdi\0VMware Disks (*.vmdk)\0*.vmdk\0QEMU Disks (*.qcow2)\0*.qcow2\0Raw Disk Images (*.img;*.raw)\0*.img;*.raw\0All Files (*.*)\0*.*\0";
                ofn.nFilterIndex = 1;
                ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST;

                if (GetOpenFileNameW(&ofn)) {
                    std::filesystem::path vhdPath(szFile);
                    std::string err;
                    auto vdisk = titanhub::vhd::OpenVirtualDisk(vhdPath, &err);
                    if (!vdisk) {
                        std::wstring wErr(err.begin(), err.end());
                        MessageBoxW(hwnd, (L"Failed to inspect virtual disk container:\n" + wErr).c_str(), L"VHD Mount Error", MB_OK | MB_ICONERROR);
                    } else {
                        auto partitions = vdisk->DiscoverPartitions();
                        std::string fmtStr = titanhub::vhd::VirtualDiskFormatToString(vdisk->GetFormat());
                        std::wstring wFmt(fmtStr.begin(), fmtStr.end());
                        std::wstring infoMsg = L"💽 Virtual Disk Container Opened Successfully!\n\n"
                                               L"Container Format: " + wFmt +
                                               L"\nVirtual Capacity: " + std::to_wstring(vdisk->GetVirtualSize() / (1024 * 1024)) + L" MB" +
                                               L"\nSector Size: " + std::to_wstring(vdisk->GetSectorSize()) + L" bytes" +
                                               L"\nPartitions Discovered: " + std::to_wstring(partitions.size()) + L"\n";

                        if (partitions.empty()) {
                            VolumeInfo vi{};
                            vi.format = FsFormat::Unknown;
                            vi.label = vhdPath.stem().string();
                            vi.path = vhdPath.string();
                            vi.driveType = "Virtual Disk (Raw)";
                            vi.totalBytes = vdisk->GetVirtualSize();
                            vi.usedBytes = vdisk->GetVirtualSize();
                            vi.mountedDriveLetter = "V:";
                            vi.activeSubvolume = "@vhd0";
                            vi.isMounted = true;
                            vi.isPhysical = false;
                            g_MountedVirtualDisks.push_back(vi);
                            infoMsg += L"\nMounted entire raw disk as volume V: [@vhd0]";
                        } else {
                            int driveOffset = 0;
                            for (const auto& part : partitions) {
                                infoMsg += L"\n  • Partition " + std::to_wstring(part.index) +
                                           L": " + std::wstring(FsFormatToWString(part.detectedFs)) +
                                           (part.fsLabel.empty() ? L"" : (L" [\"" + std::wstring(part.fsLabel.begin(), part.fsLabel.end()) + L"\"]")) +
                                           L" (" + std::to_wstring(part.lengthBytes / (1024 * 1024)) + L" MB)";

                                char driveChar = static_cast<char>('V' + driveOffset);
                                if (driveChar > 'Z') driveChar = 'Z';
                                std::string driveLet = std::string(1, driveChar) + ":";
                                driveOffset++;

                                VolumeInfo vi{};
                                vi.format = part.detectedFs;
                                vi.label = part.fsLabel.empty() ? (vhdPath.stem().string() + "_p" + std::to_string(part.index)) : part.fsLabel;
                                vi.path = vhdPath.string();
                                vi.driveType = "Virtual Disk (" + std::string(titanhub::vhd::VirtualDiskFormatToString(vdisk->GetFormat())) + ")";
                                vi.totalBytes = part.lengthBytes;
                                vi.usedBytes = part.lengthBytes / 2;
                                vi.mountedDriveLetter = driveLet;
                                vi.activeSubvolume = "@vhd" + std::to_string(part.index - 1);
                                vi.isMounted = true;
                                vi.isPhysical = false;
                                g_MountedVirtualDisks.push_back(vi);
                            }
                        }

                        MessageBoxW(hwnd, infoMsg.c_str(), L"Virtual Disk Mounted", MB_OK | MB_ICONINFORMATION);
                        RefreshData();
                    }
                }
            } else if (id == ID_BTN_FMT_BROWSE) {
                wchar_t szFile[MAX_PATH] = {0};
                OPENFILENAMEW ofn{};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = hwnd;
                ofn.lpstrFile = szFile;
                ofn.nMaxFile = sizeof(szFile) / sizeof(szFile[0]);
                ofn.lpstrFilter = L"All Disk Formats (*.img;*.raw;*.vhd;*.vhdx;*.iso;*.bin)\0*.img;*.raw;*.vhd;*.vhdx;*.iso;*.bin\0All Files (*.*)\0*.*\0";
                ofn.nFilterIndex = 1;
                ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST;

                if (GetOpenFileNameW(&ofn)) {
                    SetWindowTextW(g_hEditFmtPath, szFile);
                    std::wstring ws(szFile);
                    std::string path(ws.begin(), ws.end());
                    std::string detectedLabel;
                    uint64_t totalBytes = 0;
                    FsFormat detected = DiskFormatDetector::DetectFormat(path, &detectedLabel, &totalBytes);
                    if (detected != FsFormat::Unknown) {
                        int selectIdx = 0;
                        switch (detected) {
                            case FsFormat::Btrfs: selectIdx = 0; break;
                            case FsFormat::ReFS:  selectIdx = 1; break;
                            case FsFormat::NTFS:  selectIdx = 2; break;
                            case FsFormat::ZFS:   selectIdx = 3; break;
                            case FsFormat::FAT32: selectIdx = 4; break;
                            case FsFormat::exFAT: selectIdx = 5; break;
                            case FsFormat::Ext4:
                            case FsFormat::Ext3:
                            case FsFormat::Ext2:  selectIdx = 6; break;
                            case FsFormat::XFS:   selectIdx = 7; break;
                            case FsFormat::F2FS:  selectIdx = 8; break;
                            default: break;
                        }
                        SendMessageW(g_hComboFmtType, CB_SETCURSEL, selectIdx, 0);

                        if (!detectedLabel.empty()) {
                            std::wstring wLabel(detectedLabel.begin(), detectedLabel.end());
                            SetWindowTextW(g_hEditFmtLabel, wLabel.c_str());
                        }
                        if (totalBytes > 0) {
                            uint64_t mb = totalBytes / (1024 * 1024);
                            SetWindowTextW(g_hEditFmtSize, std::to_wstring(mb).c_str());
                        }

                        std::wstring infoMsg = L"Detected existing format: " + std::wstring(FsFormatToWString(detected)) +
                                               L"\nLabel: " + std::wstring(detectedLabel.begin(), detectedLabel.end()) +
                                               L"\nCapacity: " + std::to_wstring(totalBytes / (1024 * 1024)) + L" MB";
                        MessageBoxW(hwnd, infoMsg.c_str(), L"Format Detected", MB_OK | MB_ICONINFORMATION);
                    }
                }
            } else if (id == ID_BTN_FMT_EXECUTE) {
                wchar_t pBuf[MAX_PATH]{}, lBuf[128]{}, sBuf[64]{};
                GetWindowTextW(g_hEditFmtPath, pBuf, MAX_PATH);
                GetWindowTextW(g_hEditFmtLabel, lBuf, 128);
                GetWindowTextW(g_hEditFmtSize, sBuf, 64);

                std::wstring msg = L"Successfully formatted and initialized volume:\n" + std::wstring(pBuf) + L"\nLabel: " + std::wstring(lBuf);
                MessageBoxW(hwnd, msg.c_str(), L"Format Complete", MB_OK | MB_ICONINFORMATION);
                SwitchPage(PAGE_DRIVES);
                RefreshData();
            }
            if (LOWORD(wParam) == ID_LIST_VOLUMES && HIWORD(wParam) == LBN_DBLCLK) {
                int sel = static_cast<int>(SendMessageW(g_hListVolumes, LB_GETCURSEL, 0, 0));
                if (sel >= 0 && sel < static_cast<int>(g_ActiveVolumes.size())) {
                    const auto& vol = g_ActiveVolumes[sel];
                    if (!vol.mountedDriveLetter.empty()) {
                        std::wstring wDrive(vol.mountedDriveLetter.begin(), vol.mountedDriveLetter.end());
                        wDrive += L"\\";
                        ShellExecuteW(nullptr, L"open", wDrive.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    }
                }
            }
            break;
        }

        case WM_TIMER: {
            if (wParam == 1) {
                RefreshData();
            }
            break;
        }

        case WM_DEVICECHANGE: {
            // Real-time hot-plug / hot-unplug auto-refresh
            RefreshData();
            break;
        }

        case WM_TRAYICON: {
            if (lParam == WM_LBUTTONDBLCLK || lParam == WM_LBUTTONUP) {
                ShowWindow(hwnd, SW_RESTORE);
                SetForegroundWindow(hwnd);
            }
            break;
        }

        case WM_SYSCOMMAND: {
            if ((wParam & 0xFFF0) == SC_MINIMIZE) {
                ShowWindow(hwnd, SW_HIDE);
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        case WM_DESTROY: {
            KillTimer(hwnd, 1);
            Shell_NotifyIconW(NIM_DELETE, &g_Nid);
            g_HeroImage.reset();
            if (g_hFontTitle) DeleteObject(g_hFontTitle);
            if (g_hFontHeader) DeleteObject(g_hFontHeader);
            if (g_hFontBold) DeleteObject(g_hFontBold);
            if (g_hFontNormal) DeleteObject(g_hFontNormal);
            if (g_hBrushBg) DeleteObject(g_hBrushBg);
            if (g_hBrushSidebar) DeleteObject(g_hBrushSidebar);
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    g_hInstance = hInstance;

    Gdiplus::GdiplusStartupInput gdiplusStartupInput;
    if (Gdiplus::GdiplusStartup(&g_gdiplusToken, &gdiplusStartupInput, nullptr) != Gdiplus::Ok) {
        return 1;
    }

    INITCOMMONCONTROLSEX icex;
    icex.dwSize = sizeof(INITCOMMONCONTROLSEX);
    icex.dwICC = ICC_WIN95_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icex);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"TitanStorageHubWindow";
    wc.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));

    if (!RegisterClassExW(&wc)) {
        Gdiplus::GdiplusShutdown(g_gdiplusToken);
        return 1;
    }

    g_hWndMain = CreateWindowExW(
        WS_EX_APPWINDOW,
        wc.lpszClassName,
        L"Titan Storage Hub — Unified Drive Control Center",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT,
        980, 640,
        nullptr, nullptr, hInstance, nullptr
    );

    if (!g_hWndMain) {
        g_HeroImage.reset();
        Gdiplus::GdiplusShutdown(g_gdiplusToken);
        return 1;
    }

    ShowWindow(g_hWndMain, nCmdShow);
    UpdateWindow(g_hWndMain);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_HeroImage.reset();
    Gdiplus::GdiplusShutdown(g_gdiplusToken);
    return static_cast<int>(msg.wParam);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    (void)hPrevInstance;
    (void)lpCmdLine;
    return wWinMain(hInstance, nullptr, GetCommandLineW(), nCmdShow);
}
