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

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <list>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "titanhub/types.hpp"
#include "titanhub/detector.hpp"
#include "titanhub/ipc_manager.hpp"
#include "titanhub/virtual_disk.hpp"
#include "titanhub/vdisk_session.hpp"
#include "titanhub/formatter.hpp"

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

    ID_STATUS_BAR = 2601,
    ID_TRAY_APP_ICON = 9001
};

#define WM_TRAYICON             (WM_USER + 101)
#define WM_APP_REFRESH_COMPLETE (WM_APP + 10)
#define WM_APP_OP_STATUS        (WM_APP + 11)
#define WM_APP_OP_COMPLETE      (WM_APP + 12)
#define WM_APP_DETECT_COMPLETE  (WM_APP + 13)

struct RefreshPayload {
    std::vector<VolumeInfo>          volumes;
    std::vector<ServiceTelemetry>    services;
    std::vector<SubvolSnapshotEntry> subvolumes;
    bool                             notifyUser{false};
};

struct OpCompletePayload {
    std::wstring              title;
    std::wstring              message;
    std::wstring              statusText;
    bool                      isError{false};
    bool                      isWarning{false};
    bool                      showDialog{true};
    bool                      triggerRefresh{false};
    int                       switchToPage{-1};
    std::vector<std::wstring> extraHealthLines;
};

struct DetectPayload {
    FsFormat    format{FsFormat::Unknown};
    std::string label;
    uint64_t    totalBytes{0};
};

// Tracked background worker manager (zero detached threads, clean join on exit)
class WorkerTracker {
public:
    template <typename Fn>
    void Spawn(Fn&& fn) {
        std::lock_guard<std::mutex> lock(mutex_);
        ReapFinishedLocked();
        auto slot = std::make_shared<Slot>();
        slot->thread = std::thread([slot, func = std::forward<Fn>(fn)]() mutable {
            func();
            slot->done.store(true, std::memory_order_release);
        });
        slots_.push_back(std::move(slot));
    }

    void JoinAll() {
        std::list<std::shared_ptr<Slot>> local;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            local.swap(slots_);
        }
        for (auto& slot : local) {
            if (slot && slot->thread.joinable()) {
                slot->thread.join();
            }
        }
    }

private:
    struct Slot {
        std::atomic<bool> done{false};
        std::thread       thread;
    };

    void ReapFinishedLocked() {
        for (auto it = slots_.begin(); it != slots_.end(); ) {
            if ((*it)->done.load(std::memory_order_acquire)) {
                if ((*it)->thread.joinable()) {
                    (*it)->thread.join();
                }
                it = slots_.erase(it);
            } else {
                ++it;
            }
        }
    }

    std::mutex                       mutex_;
    std::list<std::shared_ptr<Slot>> slots_;
};

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) {
        return std::wstring(s.begin(), s.end());
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

std::string WideToUtf8(const std::wstring& ws) {
    if (ws.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        std::string fallback;
        fallback.reserve(ws.size());
        for (wchar_t ch : ws) fallback.push_back(static_cast<char>(ch & 0xFF));
        return fallback;
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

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

VirtualDiskSessionManager g_VdiskSessions;
WorkerTracker g_Workers;
std::atomic<bool> g_ShuttingDown{false};
std::atomic<bool> g_RefreshInFlight{false};

std::vector<VolumeInfo> g_ActiveVolumes;
std::vector<ServiceTelemetry> g_ActiveServices;
std::vector<SubvolSnapshotEntry> g_ActiveSubvols;
std::vector<std::wstring> g_LastScrubLines;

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
HWND g_hStatusBar{nullptr};

void PostStatusUpdate(HWND hwnd, std::wstring text) {
    if (g_ShuttingDown.load(std::memory_order_acquire) || !hwnd) return;
    auto* msg = new std::wstring(std::move(text));
    if (!PostMessageW(hwnd, WM_APP_OP_STATUS, 0, reinterpret_cast<LPARAM>(msg))) {
        delete msg;
    }
}

void PostOpComplete(HWND hwnd, std::unique_ptr<OpCompletePayload> payload) {
    if (g_ShuttingDown.load(std::memory_order_acquire) || !hwnd) return;
    OpCompletePayload* raw = payload.release();
    if (!PostMessageW(hwnd, WM_APP_OP_COMPLETE, 0, reinterpret_cast<LPARAM>(raw))) {
        delete raw;
    }
}

std::wstring GetModuleDir() {
    wchar_t path[MAX_PATH]{};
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

std::vector<std::string> GetOccupiedDriveLetters() {
    std::vector<std::string> used;
    const DWORD mask = GetLogicalDrives();
    for (int c = 'A'; c <= 'Z'; ++c) {
        if ((mask & (1UL << (c - 'A'))) != 0) {
            used.push_back(std::string(1, static_cast<char>(c)) + ":");
        }
    }
    return used;
}

std::string FindFreeDriveLetter() {
    const DWORD mask = GetLogicalDrives();
    auto vdiskVols = g_VdiskSessions.GetMountedVolumes();
    for (int c = 'Z'; c >= 'D'; --c) {
        const DWORD bit = 1UL << (c - 'A');
        if ((mask & bit) != 0) continue;
        std::string cand(1, static_cast<char>(c));
        cand.push_back(':');
        bool usedByVdisk = false;
        for (const auto& v : vdiskVols) {
            if (v.mountedDriveLetter == cand) { usedByVdisk = true; break; }
        }
        if (!usedByVdisk) return cand;
    }
    return "T:";
}

std::string MakeTimestampSuffix() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf{};
    localtime_s(&tmBuf, &t);
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "snap_%04d%02d%02d_%02d%02d%02d",
                  tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday,
                  tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);
    return std::string(buf);
}

FsFormat FormatFromComboIndex(int idx) noexcept {
    switch (idx) {
        case 0: return FsFormat::Btrfs;
        case 1: return FsFormat::ReFS;
        case 2: return FsFormat::NTFS;
        case 3: return FsFormat::ZFS;
        case 4: return FsFormat::FAT32;
        case 5: return FsFormat::exFAT;
        case 6: return FsFormat::Ext4;
        case 7: return FsFormat::XFS;
        case 8: return FsFormat::F2FS;
        default: return FsFormat::Btrfs;
    }
}

void ApplyRefreshToUi(const RefreshPayload& data) {
    g_ActiveVolumes = data.volumes;
    g_ActiveServices = data.services;
    g_ActiveSubvols = data.subvolumes;

    if (g_hListVolumes && IsWindow(g_hListVolumes)) {
        const int prevSel = static_cast<int>(SendMessageW(g_hListVolumes, LB_GETCURSEL, 0, 0));
        SendMessageW(g_hListVolumes, LB_RESETCONTENT, 0, 0);
        if (g_ActiveVolumes.empty()) {
            SendMessageW(g_hListVolumes, LB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(L"No drives or volumes detected. Click 'Scan Drives' or 'Mount Virtual Disk'."));
        } else {
            for (const auto& v : g_ActiveVolumes) {
                std::wstringstream wss;
                wss << L"[" << FsFormatToWString(v.format) << L"] ";
                if (!v.mountedDriveLetter.empty()) {
                    wss << L"Drive " << Utf8ToWide(v.mountedDriveLetter) << L"\\ ";
                } else if (!v.path.empty()) {
                    wss << Utf8ToWide(v.path) << L" ";
                }
                if (!v.label.empty()) {
                    wss << L"\"" << Utf8ToWide(v.label) << L"\" ";
                }
                if (!v.driveType.empty()) {
                    wss << L"(" << Utf8ToWide(v.driveType) << L") ";
                }
                if (!v.activeSubvolume.empty()) {
                    wss << L"- Subvol: " << Utf8ToWide(v.activeSubvolume) << L" ";
                }
                if (v.totalBytes > 0) {
                    const uint64_t totalMB = v.totalBytes / (1024ULL * 1024ULL);
                    const uint64_t usedMB = v.usedBytes / (1024ULL * 1024ULL);
                    if (totalMB >= 1024) {
                        wss << L"[" << (usedMB / 1024) << L" GB / " << (totalMB / 1024) << L" GB]";
                    } else if (totalMB > 0) {
                        wss << L"[" << usedMB << L" MB / " << totalMB << L" MB]";
                    } else {
                        wss << L"[" << (v.totalBytes / 1024ULL) << L" KB]";
                    }
                }
                if (!v.isMounted) {
                    wss << L" [Unmounted/Raw]";
                }
                SendMessageW(g_hListVolumes, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wss.str().c_str()));
            }
            if (prevSel >= 0 && prevSel < static_cast<int>(g_ActiveVolumes.size())) {
                SendMessageW(g_hListVolumes, LB_SETCURSEL, static_cast<WPARAM>(prevSel), 0);
            }
        }
    }

    if (g_hListSvcs && IsWindow(g_hListSvcs)) {
        SendMessageW(g_hListSvcs, LB_RESETCONTENT, 0, 0);
        for (const auto& s : g_ActiveServices) {
            std::wstringstream wss;
            wss << Utf8ToWide(s.name)
                << L" - Status: " << (s.isRunning ? L"RUNNING (Active)" : (s.isInstalled ? L"STOPPED" : L"NOT INSTALLED"))
                << L" | Mounts: " << s.mountCount
                << L" | Pipe: " << Utf8ToWide(s.pipeName);
            SendMessageW(g_hListSvcs, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wss.str().c_str()));
        }
    }

    if (g_hListHealth && IsWindow(g_hListHealth)) {
        SendMessageW(g_hListHealth, LB_RESETCONTENT, 0, 0);
        for (const auto& line : g_LastScrubLines) {
            SendMessageW(g_hListHealth, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line.c_str()));
        }
        for (const auto& s : g_ActiveServices) {
            std::wstringstream wss;
            wss << Utf8ToWide(s.name)
                << L" Integrity Watchdog: " << (s.isRunning ? L"ACTIVE (Live Daemon)" : L"OFFLINE")
                << L" | Active Mounts: " << s.mountCount;
            SendMessageW(g_hListHealth, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wss.str().c_str()));
        }
        for (const auto& v : g_ActiveVolumes) {
            if (v.format != FsFormat::Unknown) {
                std::wstringstream wss;
                wss << L"Volume " << (!v.mountedDriveLetter.empty() ? Utf8ToWide(v.mountedDriveLetter) : Utf8ToWide(v.path))
                    << L" [" << FsFormatToWString(v.format) << L"]: "
                    << (v.virtualSessionId != 0 ? L"Virtual Disk Session Open" : L"Online & Monitored");
                SendMessageW(g_hListHealth, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wss.str().c_str()));
            }
        }
    }

    if (g_hListSubvols && IsWindow(g_hListSubvols)) {
        const int prevSel = static_cast<int>(SendMessageW(g_hListSubvols, LB_GETCURSEL, 0, 0));
        SendMessageW(g_hListSubvols, LB_RESETCONTENT, 0, 0);
        if (g_ActiveSubvols.empty()) {
            SendMessageW(g_hListSubvols, LB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(L"No live Btrfs/ZFS subvolumes reported. Start TitanBtrfs or TitanZFS service and mount a pool."));
        } else {
            for (const auto& sv : g_ActiveSubvols) {
                std::wstringstream wss;
                wss << L"[" << FsFormatToWString(sv.format) << L"] "
                    << Utf8ToWide(sv.name)
                    << L" (ID " << sv.id << L") "
                    << (sv.isSnapshot ? L"[Snapshot]" : L"[Subvolume/Dataset]");
                if (!sv.driveLetter.empty()) {
                    wss << L" -> " << Utf8ToWide(sv.driveLetter);
                }
                SendMessageW(g_hListSubvols, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wss.str().c_str()));
            }
            if (prevSel >= 0 && prevSel < static_cast<int>(g_ActiveSubvols.size())) {
                SendMessageW(g_hListSubvols, LB_SETCURSEL, static_cast<WPARAM>(prevSel), 0);
            }
        }
    }
}

void TriggerAsyncRefresh(HWND hwnd, bool notifyUser) {
    if (g_ShuttingDown.load(std::memory_order_acquire)) return;
    if (g_RefreshInFlight.exchange(true, std::memory_order_acq_rel)) {
        return;
    }

    if (notifyUser) {
        PostStatusUpdate(hwnd, L"Scanning physical drives, Titan daemons, and virtual disk sessions...");
    }

    g_Workers.Spawn([hwnd, notifyUser]() {
        auto payload = std::make_unique<RefreshPayload>();
        payload->notifyUser = notifyUser;

        MultiEngineIpcManager::EnumerateAllSystemDrives(payload->volumes);
        auto vdiskVols = g_VdiskSessions.GetMountedVolumes();
        for (auto& vv : vdiskVols) {
            payload->volumes.push_back(std::move(vv));
        }

        MultiEngineIpcManager::PollServices(payload->services, 100);
        MultiEngineIpcManager::ListSubvolumes(payload->subvolumes, 150);

        g_RefreshInFlight.store(false, std::memory_order_release);

        if (!g_ShuttingDown.load(std::memory_order_acquire) && hwnd) {
            RefreshPayload* raw = payload.release();
            if (!PostMessageW(hwnd, WM_APP_REFRESH_COMPLETE, 0, reinterpret_cast<LPARAM>(raw))) {
                delete raw;
            }
        }
    });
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

            // Left Navigation Sidebar Buttons (x = 15, w = 210)
            int navY = 160;
            auto makeNavBtn = [&](const wchar_t* text, int id) {
                HWND hBtn = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 15, navY, 210, 38, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(id)), g_hInstance, nullptr);
                SendMessageW(hBtn, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);
                navY += 46;
                return hBtn;
            };

            g_hBtnNavDrives   = makeNavBtn(L"Drives & Volumes", ID_NAV_DRIVES);
            g_hBtnNavScrub    = makeNavBtn(L"Scrubber & Health", ID_NAV_SCRUBBER);
            g_hBtnNavSubvols  = makeNavBtn(L"Subvolumes & Snaps", ID_NAV_SUBVOLS);
            g_hBtnNavFormat   = makeNavBtn(L"Format & Partition", ID_NAV_FORMAT);
            g_hBtnNavServices = makeNavBtn(L"Services & System", ID_NAV_SERVICES);

            // Page 1: Drives
            g_hBtnScan = CreateWindowExW(0, L"BUTTON", L"Scan Drives", WS_CHILD | BS_PUSHBUTTON, 265, 60, 120, 32, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_BTN_SCAN_DRIVES)), g_hInstance, nullptr);
            SendMessageW(g_hBtnScan, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            g_hBtnMount = CreateWindowExW(0, L"BUTTON", L"Mount Volume", WS_CHILD | BS_PUSHBUTTON, 392, 60, 125, 32, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_BTN_MOUNT_DRIVE)), g_hInstance, nullptr);
            SendMessageW(g_hBtnMount, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            g_hBtnUnmount = CreateWindowExW(0, L"BUTTON", L"Unmount", WS_CHILD | BS_PUSHBUTTON, 524, 60, 95, 32, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_BTN_UNMOUNT_DRIVE)), g_hInstance, nullptr);
            SendMessageW(g_hBtnUnmount, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            g_hBtnExplorer = CreateWindowExW(0, L"BUTTON", L"Explorer", WS_CHILD | BS_PUSHBUTTON, 626, 60, 95, 32, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_BTN_EXPLORER)), g_hInstance, nullptr);
            SendMessageW(g_hBtnExplorer, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            g_hBtnMountVhd = CreateWindowExW(0, L"BUTTON", L"Mount Virtual Disk", WS_CHILD | BS_PUSHBUTTON, 728, 60, 212, 32, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_BTN_MOUNT_VHD)), g_hInstance, nullptr);
            SendMessageW(g_hBtnMountVhd, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            g_hListVolumes = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VSCROLL | LBS_NOTIFY, 265, 105, 675, 455, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_LIST_VOLUMES)), g_hInstance, nullptr);
            SendMessageW(g_hListVolumes, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

            // Page 2: Scrubber
            g_hBtnRunScrub = CreateWindowExW(0, L"BUTTON", L"Run Scrubber Now on All Daemons & VDisks", WS_CHILD | BS_PUSHBUTTON, 265, 60, 320, 32, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_BTN_RUN_SCRUB)), g_hInstance, nullptr);
            SendMessageW(g_hBtnRunScrub, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            g_hListHealth = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VSCROLL, 265, 105, 675, 455, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_LIST_HEALTH)), g_hInstance, nullptr);
            SendMessageW(g_hListHealth, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

            // Page 3: Subvolumes
            g_hBtnSnapshot = CreateWindowExW(0, L"BUTTON", L"Take Instant CoW Snapshot", WS_CHILD | BS_PUSHBUTTON, 265, 60, 240, 32, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_BTN_SNAPSHOT)), g_hInstance, nullptr);
            SendMessageW(g_hBtnSnapshot, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            g_hListSubvols = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VSCROLL, 265, 105, 675, 455, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_LIST_SUBVOLS)), g_hInstance, nullptr);
            SendMessageW(g_hListSubvols, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

            // Page 4: Format Wizard
            g_hEditFmtPath = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"C:\\Storage\\disk.img", WS_CHILD | ES_AUTOHSCROLL, 265, 80, 520, 28, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_EDIT_FMT_PATH)), g_hInstance, nullptr);
            SendMessageW(g_hEditFmtPath, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

            g_hBtnFmtBrowse = CreateWindowExW(0, L"BUTTON", L"Browse...", WS_CHILD | BS_PUSHBUTTON, 795, 79, 120, 30, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_BTN_FMT_BROWSE)), g_hInstance, nullptr);
            SendMessageW(g_hBtnFmtBrowse, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

            g_hComboFmtType = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST | WS_VSCROLL, 265, 140, 340, 240, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_COMBO_FMT_TYPE)), g_hInstance, nullptr);
            SendMessageW(g_hComboFmtType, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Btrfs (Copy-on-Write / Steam Deck)"));
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"ReFS v3.12 (Resilient B+ Trees)"));
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"NTFS (1024-byte MFT / ADS)"));
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"ZFS (Storage Pools / LZ4)"));
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"FAT32 (Universal USB & EFI ESP)"));
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"exFAT (SDXC & External Drives)"));
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"ext4 (Linux Standard Journaled)"));
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"XFS (High-Performance Linux)"));
            SendMessageW(g_hComboFmtType, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"F2FS (Flash-Friendly Filesystem)"));
            SendMessageW(g_hComboFmtType, CB_SETCURSEL, 0, 0);

            g_hEditFmtLabel = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"TITAN_VOL", WS_CHILD | ES_AUTOHSCROLL, 265, 200, 260, 28, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_EDIT_FMT_LABEL)), g_hInstance, nullptr);
            SendMessageW(g_hEditFmtLabel, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

            g_hEditFmtSize = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"64", WS_CHILD | ES_AUTOHSCROLL, 265, 260, 160, 28, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_EDIT_FMT_SIZE)), g_hInstance, nullptr);
            SendMessageW(g_hEditFmtSize, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

            g_hBtnFmtExecute = CreateWindowExW(0, L"BUTTON", L"Format & Initialize Image", WS_CHILD | BS_DEFPUSHBUTTON, 265, 330, 260, 38, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_BTN_FMT_EXECUTE)), g_hInstance, nullptr);
            SendMessageW(g_hBtnFmtExecute, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            // Page 5: Services
            g_hBtnRestartSvcs = CreateWindowExW(0, L"BUTTON", L"Restart All 7 Titan Services", WS_CHILD | BS_PUSHBUTTON, 265, 60, 240, 32, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_BTN_RESTART_SVCS)), g_hInstance, nullptr);
            SendMessageW(g_hBtnRestartSvcs, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontBold), TRUE);

            g_hListSvcs = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"", WS_CHILD | WS_VSCROLL, 265, 105, 675, 455, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_LIST_SVCS)), g_hInstance, nullptr);
            SendMessageW(g_hListSvcs, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

            // Non-blocking Live Status Banner at bottom of viewport
            g_hStatusBar = CreateWindowExW(0, L"STATIC", L"Ready — Initializing multi-daemon telemetry...", WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP, 265, 570, 675, 22, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(ID_STATUS_BAR)), g_hInstance, nullptr);
            SendMessageW(g_hStatusBar, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFontNormal), TRUE);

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
            TriggerAsyncRefresh(hwnd, false);
            SetTimer(hwnd, 1, 5000, nullptr);
            return 0;
        }

        case WM_CTLCOLORSTATIC: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            SetBkColor(hdc, RGB(18, 18, 20));
            SetTextColor(hdc, RGB(150, 200, 240));
            return reinterpret_cast<LRESULT>(g_hBrushBg);
        }

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);

            RECT rc;
            GetClientRect(hwnd, &rc);
            int h = rc.bottom - rc.top;

            HBRUSH hOldBrush = reinterpret_cast<HBRUSH>(SelectObject(hdc, g_hBrushBg));
            FillRect(hdc, &rc, g_hBrushBg);

            RECT rcSidebar{0, 0, 240, h};
            FillRect(hdc, &rcSidebar, g_hBrushSidebar);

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

            HPEN hPen = CreatePen(PS_SOLID, 1, RGB(45, 45, 55));
            HPEN hOldPen = reinterpret_cast<HPEN>(SelectObject(hdc, hPen));
            MoveToEx(hdc, 240, 0, nullptr);
            LineTo(hdc, 240, h);
            SelectObject(hdc, hOldPen);
            DeleteObject(hPen);

            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(245, 245, 250));
            SelectObject(hdc, g_hFontTitle);

            const wchar_t* titleStr = L"Drives & Volumes";
            if (g_CurrentPage == PAGE_SCRUBBER) titleStr = L"Scrubber & Volume Health";
            else if (g_CurrentPage == PAGE_SUBVOLS) titleStr = L"Subvolumes & Snapshots";
            else if (g_CurrentPage == PAGE_FORMAT) titleStr = L"Format & Initialize Image";
            else if (g_CurrentPage == PAGE_SERVICES) titleStr = L"Background Services & System";

            TextOutW(hdc, 265, 20, titleStr, static_cast<int>(std::wcslen(titleStr)));

            if (g_CurrentPage == PAGE_FORMAT) {
                SelectObject(hdc, g_hFontBold);
                SetTextColor(hdc, RGB(180, 190, 205));
                TextOutW(hdc, 265, 60, L"Target Disk Image Path (.img / .raw):", 37);
                TextOutW(hdc, 265, 120, L"Target File System Format:", 26);
                TextOutW(hdc, 265, 180, L"Volume Label:", 13);
                TextOutW(hdc, 265, 240, L"Size in Megabytes (MB):", 23);
            }

            SelectObject(hdc, hOldBrush);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_APP_OP_STATUS: {
            std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lParam));
            if (text && g_hStatusBar && IsWindow(g_hStatusBar)) {
                SetWindowTextW(g_hStatusBar, text->c_str());
            }
            return 0;
        }

        case WM_APP_REFRESH_COMPLETE: {
            std::unique_ptr<RefreshPayload> data(reinterpret_cast<RefreshPayload*>(lParam));
            if (data) {
                ApplyRefreshToUi(*data);
                size_t runningSvcs = 0;
                for (const auto& s : data->services) {
                    if (s.isRunning) ++runningSvcs;
                }
                std::wstring st = L"Ready — " + std::to_wstring(data->volumes.size()) + L" volume(s), " +
                                  std::to_wstring(g_VdiskSessions.SessionCount()) + L" virtual disk session(s), " +
                                  std::to_wstring(runningSvcs) + L"/" + std::to_wstring(data->services.size()) + L" daemons online.";
                if (g_hStatusBar && IsWindow(g_hStatusBar)) {
                    SetWindowTextW(g_hStatusBar, st.c_str());
                }
                if (data->notifyUser) {
                    std::wstring msgText = L"Scan completed! Discovered " + std::to_wstring(data->volumes.size()) +
                                           L" volume(s) and " + std::to_wstring(runningSvcs) + L" active Titan daemon(s).";
                    MessageBoxW(hwnd, msgText.c_str(), L"Scan Complete", MB_OK | MB_ICONINFORMATION);
                }
            }
            return 0;
        }

        case WM_APP_OP_COMPLETE: {
            std::unique_ptr<OpCompletePayload> res(reinterpret_cast<OpCompletePayload*>(lParam));
            if (res) {
                if (!res->statusText.empty() && g_hStatusBar && IsWindow(g_hStatusBar)) {
                    SetWindowTextW(g_hStatusBar, res->statusText.c_str());
                }
                if (!res->extraHealthLines.empty()) {
                    g_LastScrubLines = res->extraHealthLines;
                }
                if (res->switchToPage >= 0 && res->switchToPage <= PAGE_SERVICES) {
                    SwitchPage(static_cast<NavPage>(res->switchToPage));
                }
                if (res->triggerRefresh) {
                    TriggerAsyncRefresh(hwnd, false);
                }
                if (res->showDialog) {
                    UINT icon = MB_ICONINFORMATION;
                    if (res->isError) icon = MB_ICONERROR;
                    else if (res->isWarning) icon = MB_ICONWARNING;
                    MessageBoxW(hwnd, res->message.c_str(), res->title.c_str(), MB_OK | icon);
                }
            }
            return 0;
        }

        case WM_APP_DETECT_COMPLETE: {
            std::unique_ptr<DetectPayload> det(reinterpret_cast<DetectPayload*>(lParam));
            if (det && det->format != FsFormat::Unknown) {
                int selectIdx = 0;
                switch (det->format) {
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
                SendMessageW(g_hComboFmtType, CB_SETCURSEL, static_cast<WPARAM>(selectIdx), 0);
                if (!det->label.empty()) {
                    SetWindowTextW(g_hEditFmtLabel, Utf8ToWide(det->label).c_str());
                }
                if (det->totalBytes >= 1024ULL * 1024ULL) {
                    const uint64_t mb = det->totalBytes / (1024ULL * 1024ULL);
                    SetWindowTextW(g_hEditFmtSize, std::to_wstring(mb).c_str());
                }
                std::wstring st = L"Detected existing format: " + std::wstring(FsFormatToWString(det->format));
                if (g_hStatusBar && IsWindow(g_hStatusBar)) {
                    SetWindowTextW(g_hStatusBar, st.c_str());
                }
            }
            return 0;
        }

        case WM_COMMAND: {
            const int id = LOWORD(wParam);
            if (id == ID_NAV_DRIVES) {
                SwitchPage(PAGE_DRIVES);
                TriggerAsyncRefresh(hwnd, false);
            } else if (id == ID_NAV_SCRUBBER) {
                SwitchPage(PAGE_SCRUBBER);
                TriggerAsyncRefresh(hwnd, false);
            } else if (id == ID_NAV_SUBVOLS) {
                SwitchPage(PAGE_SUBVOLS);
                TriggerAsyncRefresh(hwnd, false);
            } else if (id == ID_NAV_FORMAT) {
                SwitchPage(PAGE_FORMAT);
            } else if (id == ID_NAV_SERVICES) {
                SwitchPage(PAGE_SERVICES);
                TriggerAsyncRefresh(hwnd, false);
            } else if (id == ID_BTN_SCAN_DRIVES) {
                TriggerAsyncRefresh(hwnd, true);
            } else if (id == ID_BTN_MOUNT_DRIVE) {
                const int sel = static_cast<int>(SendMessageW(g_hListVolumes, LB_GETCURSEL, 0, 0));
                if (sel < 0 || sel >= static_cast<int>(g_ActiveVolumes.size())) {
                    MessageBoxW(hwnd, L"Please select an unmounted volume from the list to mount.", L"Mount Volume", MB_OK | MB_ICONINFORMATION);
                } else {
                    VolumeInfo vol = g_ActiveVolumes[static_cast<size_t>(sel)];
                    if (vol.isMounted && !vol.mountedDriveLetter.empty()) {
                        MessageBoxW(hwnd, (L"Volume is already mounted at " + Utf8ToWide(vol.mountedDriveLetter) + L"\\").c_str(),
                                    L"Already Mounted", MB_OK | MB_ICONINFORMATION);
                    } else {
                        std::string targetDrive = FindFreeDriveLetter();
                        PostStatusUpdate(hwnd, L"Mounting " + Utf8ToWide(vol.path) + L" to " + Utf8ToWide(targetDrive) + L"...");
                        g_Workers.Spawn([hwnd, vol = std::move(vol), targetDrive = std::move(targetDrive)]() {
                            auto res = std::make_unique<OpCompletePayload>();
                            std::string err;
                            if (MultiEngineIpcManager::MountVolume(vol.format, vol.path, targetDrive, vol.activeSubvolume, err)) {
                                res->title = L"Mount Complete";
                                res->message = L"Volume mounted successfully at " + Utf8ToWide(targetDrive) + L"\\";
                                res->statusText = L"Mounted " + Utf8ToWide(vol.path) + L" at " + Utf8ToWide(targetDrive) + L"\\";
                                res->triggerRefresh = true;
                            } else {
                                res->title = L"Mount Failed";
                                res->message = L"Failed to mount volume:\n" + Utf8ToWide(err);
                                res->statusText = L"Mount failed: " + Utf8ToWide(err);
                                res->isError = true;
                            }
                            PostOpComplete(hwnd, std::move(res));
                        });
                    }
                }
            } else if (id == ID_BTN_UNMOUNT_DRIVE) {
                const int sel = static_cast<int>(SendMessageW(g_hListVolumes, LB_GETCURSEL, 0, 0));
                if (sel < 0 || sel >= static_cast<int>(g_ActiveVolumes.size())) {
                    MessageBoxW(hwnd, L"Please select a mounted volume from the list to unmount.", L"Unmount Volume", MB_OK | MB_ICONINFORMATION);
                } else {
                    VolumeInfo vol = g_ActiveVolumes[static_cast<size_t>(sel)];
                    if (vol.virtualSessionId != 0) {
                        PostStatusUpdate(hwnd, L"Detaching virtual disk session " + Utf8ToWide(vol.mountedDriveLetter) + L"...");
                        g_Workers.Spawn([hwnd, vol = std::move(vol)]() {
                            auto res = std::make_unique<OpCompletePayload>();
                            if (g_VdiskSessions.DetachVolume(vol.virtualSessionId, vol.mountedDriveLetter, vol.activeSubvolume)) {
                                res->title = L"Virtual Disk Detached";
                                res->message = L"Virtual disk volume " + Utf8ToWide(vol.mountedDriveLetter) + L" detached and container handle closed cleanly.";
                                res->statusText = L"Detached virtual disk " + Utf8ToWide(vol.mountedDriveLetter);
                                res->triggerRefresh = true;
                            } else {
                                res->title = L"Detach Failed";
                                res->message = L"Virtual disk session was already detached.";
                                res->statusText = L"Virtual disk session not found.";
                                res->isWarning = true;
                                res->triggerRefresh = true;
                            }
                            PostOpComplete(hwnd, std::move(res));
                        });
                    } else if (!vol.isMounted || vol.mountedDriveLetter.empty()) {
                        MessageBoxW(hwnd, L"The selected volume is not currently mounted.", L"Unmount Volume", MB_OK | MB_ICONINFORMATION);
                    } else {
                        // TitanZFS keys active mounts by dataset name (vol.activeSubvolume / vol.path); other daemons key by drive letter
                        const std::string targetKey = (vol.format == FsFormat::ZFS && !vol.activeSubvolume.empty())
                            ? vol.activeSubvolume
                            : vol.mountedDriveLetter;
                        PostStatusUpdate(hwnd, L"Unmounting " + Utf8ToWide(vol.mountedDriveLetter) + L"...");
                        g_Workers.Spawn([hwnd, vol = std::move(vol), targetKey]() {
                            auto res = std::make_unique<OpCompletePayload>();
                            std::string err;
                            if (MultiEngineIpcManager::UnmountVolume(vol.format, targetKey, err)) {
                                res->title = L"Unmount Complete";
                                res->message = L"Volume " + Utf8ToWide(vol.mountedDriveLetter) + L"\\ unmounted successfully.";
                                res->statusText = L"Unmounted " + Utf8ToWide(vol.mountedDriveLetter) + L"\\";
                                res->triggerRefresh = true;
                            } else {
                                res->title = L"Unmount Failed";
                                res->message = L"Failed to unmount volume:\n" + Utf8ToWide(err);
                                res->statusText = L"Unmount failed: " + Utf8ToWide(err);
                                res->isError = true;
                            }
                            PostOpComplete(hwnd, std::move(res));
                        });
                    }
                }
            } else if (id == ID_BTN_MOUNT_VHD) {
                wchar_t szFile[MAX_PATH]{};
                OPENFILENAMEW ofn{};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = hwnd;
                ofn.lpstrFile = szFile;
                ofn.nMaxFile = MAX_PATH;
                ofn.lpstrFilter =
                    L"All Supported Virtual Disks (*.vhd;*.vhdx;*.vdi;*.vmdk;*.qcow2;*.img;*.raw)\0*.vhd;*.vhdx;*.vdi;*.vmdk;*.qcow2;*.img;*.raw\0"
                    L"Hyper-V Disks (*.vhd;*.vhdx)\0*.vhd;*.vhdx\0"
                    L"VirtualBox Disks (*.vdi)\0*.vdi\0"
                    L"VMware Disks (*.vmdk)\0*.vmdk\0"
                    L"QEMU Disks (*.qcow2)\0*.qcow2\0"
                    L"Raw Disk Images (*.img;*.raw)\0*.img;*.raw\0"
                    L"All Files (*.*)\0*.*\0";
                ofn.nFilterIndex = 1;
                ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST;

                if (GetOpenFileNameW(&ofn)) {
                    std::filesystem::path vhdPath(szFile);
                    std::vector<std::string> occupied = GetOccupiedDriveLetters();
                    PostStatusUpdate(hwnd, L"Opening virtual disk container " + vhdPath.filename().wstring() + L"...");
                    g_Workers.Spawn([hwnd, vhdPath = std::move(vhdPath), occupied = std::move(occupied)]() {
                        auto res = std::make_unique<OpCompletePayload>();
                        VirtualDiskSessionSummary summary{};
                        std::string err;
                        if (!g_VdiskSessions.AttachDisk(vhdPath, occupied, summary, err)) {
                            res->title = L"Virtual Disk Open Error";
                            res->message = L"Failed to open virtual disk container:\n" + Utf8ToWide(err);
                            res->statusText = L"Failed to attach virtual disk.";
                            res->isError = true;
                        } else {
                            std::wstringstream wss;
                            wss << L"Virtual Disk Container Attached (Session #" << summary.sessionId << L")\n\n"
                                << L"Container Format: " << Utf8ToWide(vhd::VirtualDiskFormatToString(summary.containerFormat)) << L"\n"
                                << L"Virtual Capacity: " << (summary.virtualSizeBytes / (1024ULL * 1024ULL)) << L" MB\n"
                                << L"Sector Size: " << summary.sectorSize << L" bytes\n"
                                << L"Partition Scheme: " << (summary.partitionTable.isGpt ? L"GPT" : (summary.partitionTable.hasMbrSignature ? L"MBR" : L"Raw/Unpartitioned")) << L"\n"
                                << L"Volumes Attached: " << summary.volumes.size() << L"\n";
                            for (const auto& v : summary.volumes) {
                                wss << L"\n  - " << Utf8ToWide(v.mountedDriveLetter)
                                    << L" [" << FsFormatToWString(v.format) << L"] \""
                                    << Utf8ToWide(v.label) << L"\" ("
                                    << (v.totalBytes / (1024ULL * 1024ULL)) << L" MB)";
                            }
                            res->title = L"Virtual Disk Attached";
                            res->message = wss.str();
                            res->statusText = L"Attached " + vhdPath.filename().wstring() + L" (Session #" + std::to_wstring(summary.sessionId) + L")";
                            res->triggerRefresh = true;
                        }
                        PostOpComplete(hwnd, std::move(res));
                    });
                }
            } else if (id == ID_BTN_RUN_SCRUB) {
                PostStatusUpdate(hwnd, L"Running live integrity scrub across active Titan daemons and open virtual disks...");
                g_Workers.Spawn([hwnd]() {
                    std::vector<std::pair<std::string, std::string>> daemonReports;
                    MultiEngineIpcManager::RunScrubAll(daemonReports);
                    auto vdiskReports = g_VdiskSessions.VerifyAllSessions();

                    auto res = std::make_unique<OpCompletePayload>();
                    std::wstringstream msg;
                    res->extraHealthLines.push_back(L"=== Latest On-Demand Scrub & Integrity Audit ===");

                    if (daemonReports.empty() && vdiskReports.empty()) {
                        msg << L"No Titan daemons are currently running and no virtual disk sessions are attached.\n"
                            << L"Start a Titan daemon service or attach a virtual disk image to scrub.";
                        res->extraHealthLines.push_back(L"[Scrub] No active daemons or open virtual disk sessions.");
                        res->isWarning = true;
                        res->statusText = L"Scrub finished: 0 active daemons/sessions reachable.";
                    } else {
                        for (const auto& [svcName, report] : daemonReports) {
                            std::string compact = report;
                            std::replace(compact.begin(), compact.end(), '\n', ' ');
                            std::replace(compact.begin(), compact.end(), '\r', ' ');
                            std::wstring line = L"[" + Utf8ToWide(svcName) + L" Scrub] " + Utf8ToWide(compact);
                            res->extraHealthLines.push_back(line);
                            msg << line << L"\n";
                        }
                        for (const auto& [imgName, vrep] : vdiskReports) {
                            std::wstring line = L"[VDisk Verify] " + Utf8ToWide(imgName) + L": " +
                                                (vrep.overallValid ? L"PASS" : L"FAIL") +
                                                L" (" + std::to_wstring(vrep.partitionTable.partitions.size()) + L" partition(s))";
                            if (!vrep.errors.empty()) {
                                line += L" - " + Utf8ToWide(vrep.errors.front());
                                res->isWarning = true;
                            }
                            res->extraHealthLines.push_back(line);
                            msg << line << L"\n";
                        }
                        res->statusText = L"Scrub completed across " + std::to_wstring(daemonReports.size()) +
                                          L" daemon(s) and " + std::to_wstring(vdiskReports.size()) + L" virtual disk(s).";
                    }

                    res->title = L"Scrubber & Integrity Report";
                    res->message = msg.str();
                    res->triggerRefresh = true;
                    PostOpComplete(hwnd, std::move(res));
                });
            } else if (id == ID_BTN_SNAPSHOT) {
                FsFormat targetFmt = FsFormat::Unknown;
                std::string targetName;

                const int sel = static_cast<int>(SendMessageW(g_hListSubvols, LB_GETCURSEL, 0, 0));
                if (sel >= 0 && sel < static_cast<int>(g_ActiveSubvols.size())) {
                    const auto& sv = g_ActiveSubvols[static_cast<size_t>(sel)];
                    if (!sv.isSnapshot) {
                        targetFmt = sv.format;
                        targetName = sv.name;
                    }
                }
                if (targetName.empty()) {
                    for (const auto& v : g_ActiveVolumes) {
                        if (v.isMounted && (v.format == FsFormat::ZFS || v.format == FsFormat::Btrfs)) {
                            targetFmt = v.format;
                            targetName = !v.activeSubvolume.empty() ? v.activeSubvolume : v.path;
                            break;
                        }
                    }
                }

                if (targetName.empty()) {
                    MessageBoxW(hwnd,
                                L"No active ZFS dataset or Btrfs subvolume found.\nMount a ZFS or Btrfs volume via its Titan daemon first.",
                                L"Snapshot Unavailable", MB_OK | MB_ICONWARNING);
                } else {
                    const std::string snapName = MakeTimestampSuffix();
                    PostStatusUpdate(hwnd, L"Capturing snapshot '" + Utf8ToWide(snapName) + L"' for " + Utf8ToWide(targetName) + L"...");
                    g_Workers.Spawn([hwnd, targetFmt, targetName = std::move(targetName), snapName = std::move(snapName)]() {
                        auto res = std::make_unique<OpCompletePayload>();
                        std::string outMsg, err;
                        if (MultiEngineIpcManager::CreateSnapshot(targetFmt, targetName, snapName, outMsg, err)) {
                            res->title = L"Snapshot Created";
                            res->message = L"Snapshot created successfully!\n\n" + Utf8ToWide(outMsg.empty() ? (targetName + "@" + snapName) : outMsg);
                            res->statusText = L"Snapshot created: " + Utf8ToWide(snapName);
                            res->triggerRefresh = true;
                        } else {
                            res->title = L"Snapshot Failed";
                            res->message = L"Unable to capture snapshot for '" + Utf8ToWide(targetName) + L"':\n" + Utf8ToWide(err);
                            res->statusText = L"Snapshot failed: " + Utf8ToWide(err);
                            res->isError = true;
                        }
                        PostOpComplete(hwnd, std::move(res));
                    });
                }
            } else if (id == ID_BTN_RESTART_SVCS) {
                PostStatusUpdate(hwnd, L"Restarting installed Titan background services...");
                g_Workers.Spawn([hwnd]() {
                    auto res = std::make_unique<OpCompletePayload>();
                    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
                    if (!scm) {
                        res->title = L"Service Control Error";
                        res->message = L"Unable to open Service Control Manager. Run Titan Storage Hub as Administrator to restart services.";
                        res->statusText = L"SCM access denied (Administrator required).";
                        res->isError = true;
                        PostOpComplete(hwnd, std::move(res));
                        return;
                    }

                    int restarted = 0;
                    int failed = 0;
                    int accessDenied = 0;
                    int notInstalled = 0;
                    for (const auto& spec : MultiEngineIpcManager::GetServiceSpecs()) {
                        if (g_ShuttingDown.load(std::memory_order_acquire)) break;
                        PostStatusUpdate(hwnd, L"Restarting service " + Utf8ToWide(spec.name) + L"...");
                        std::wstring wSvcId(spec.serviceId, spec.serviceId + std::strlen(spec.serviceId));
                        SC_HANDLE svc = OpenServiceW(scm, wSvcId.c_str(), SERVICE_STOP | SERVICE_START | SERVICE_QUERY_STATUS);
                        if (!svc) {
                            const DWORD err = GetLastError();
                            if (err == ERROR_ACCESS_DENIED) ++accessDenied;
                            else ++notInstalled;
                            continue;
                        }

                        SERVICE_STATUS_PROCESS ssp{};
                        DWORD bytesNeeded = 0;
                        if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &bytesNeeded)) {
                            if (ssp.dwCurrentState != SERVICE_STOPPED && ssp.dwCurrentState != SERVICE_STOP_PENDING) {
                                SERVICE_STATUS stopStatus{};
                                ControlService(svc, SERVICE_CONTROL_STOP, &stopStatus);
                            }
                            for (int waitIter = 0; waitIter < 30 && !g_ShuttingDown.load(std::memory_order_acquire); ++waitIter) {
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

                    std::wstringstream wss;
                    wss << L"Titan service restart completed.\n"
                        << L"Restarted: " << restarted << L"\n"
                        << L"Not Installed: " << notInstalled << L"\n"
                        << L"Failed: " << failed;
                    if (accessDenied > 0) {
                        wss << L"\nAccess Denied: " << accessDenied << L" (Administrator privileges required)";
                    }

                    res->title = L"Titan Services";
                    res->message = wss.str();
                    res->statusText = L"Services restarted: " + std::to_wstring(restarted) + L", failed: " + std::to_wstring(failed);
                    res->isWarning = (failed > 0 || accessDenied > 0);
                    res->triggerRefresh = true;
                    PostOpComplete(hwnd, std::move(res));
                });
            } else if (id == ID_BTN_EXPLORER) {
                const int sel = static_cast<int>(SendMessageW(g_hListVolumes, LB_GETCURSEL, 0, 0));
                bool launched = false;
                if (sel >= 0 && sel < static_cast<int>(g_ActiveVolumes.size())) {
                    const auto& vol = g_ActiveVolumes[static_cast<size_t>(sel)];
                    if (vol.virtualSessionId != 0 && !vol.path.empty()) {
                        std::filesystem::path imgPath(vol.path);
                        std::wstring dir = imgPath.has_parent_path() ? imgPath.parent_path().wstring() : L".";
                        ShellExecuteW(hwnd, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                        launched = true;
                    } else if (!vol.mountedDriveLetter.empty()) {
                        std::wstring wDrive = Utf8ToWide(vol.mountedDriveLetter) + L"\\";
                        ShellExecuteW(hwnd, L"open", wDrive.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                        launched = true;
                    }
                }
                if (!launched) {
                    ShellExecuteW(hwnd, L"open", L"explorer.exe", nullptr, nullptr, SW_SHOWNORMAL);
                }
            } else if (id == ID_BTN_FMT_BROWSE) {
                wchar_t szFile[MAX_PATH]{};
                GetWindowTextW(g_hEditFmtPath, szFile, MAX_PATH);
                OPENFILENAMEW ofn{};
                ofn.lStructSize = sizeof(ofn);
                ofn.hwndOwner = hwnd;
                ofn.lpstrFile = szFile;
                ofn.nMaxFile = MAX_PATH;
                ofn.lpstrFilter = L"Raw Disk Images (*.img;*.raw)\0*.img;*.raw\0All Files (*.*)\0*.*\0";
                ofn.lpstrDefExt = L"img";
                ofn.nFilterIndex = 1;
                ofn.Flags = OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;

                if (GetSaveFileNameW(&ofn)) {
                    SetWindowTextW(g_hEditFmtPath, szFile);
                    std::filesystem::path chosen(szFile);
                    std::error_code ec;
                    if (std::filesystem::exists(chosen, ec)) {
                        PostStatusUpdate(hwnd, L"Inspecting existing image signature...");
                        g_Workers.Spawn([hwnd, chosen = std::move(chosen)]() {
                            auto det = std::make_unique<DetectPayload>();
                            det->format = DiskFormatDetector::DetectFormat(chosen.string(), &det->label, &det->totalBytes);
                            if (!g_ShuttingDown.load(std::memory_order_acquire) && hwnd) {
                                DetectPayload* raw = det.release();
                                if (!PostMessageW(hwnd, WM_APP_DETECT_COMPLETE, 0, reinterpret_cast<LPARAM>(raw))) {
                                    delete raw;
                                }
                            }
                        });
                    }
                }
            } else if (id == ID_BTN_FMT_EXECUTE) {
                wchar_t pBuf[MAX_PATH]{}, lBuf[128]{}, sBuf[64]{};
                GetWindowTextW(g_hEditFmtPath, pBuf, MAX_PATH);
                GetWindowTextW(g_hEditFmtLabel, lBuf, 128);
                GetWindowTextW(g_hEditFmtSize, sBuf, 64);

                const std::filesystem::path targetPath(pBuf);
                const std::string label = WideToUtf8(lBuf);
                const int fmtIdx = static_cast<int>(SendMessageW(g_hComboFmtType, CB_GETCURSEL, 0, 0));
                const FsFormat fmt = FormatFromComboIndex(fmtIdx);

                uint64_t sizeMB = 0;
                try {
                    sizeMB = std::stoull(std::wstring(sBuf));
                } catch (...) {
                    sizeMB = 0;
                }

                if (targetPath.empty() || sizeMB < VolumeFormatter::MIN_IMAGE_SIZE_MB || sizeMB > VolumeFormatter::MAX_IMAGE_SIZE_MB) {
                    MessageBoxW(hwnd, L"Please provide a valid disk image path and a size between 1 MB and 16384 MB.",
                                L"Invalid Format Settings", MB_OK | MB_ICONWARNING);
                } else {
                    std::error_code ec;
                    bool proceed = true;
                    if (std::filesystem::exists(targetPath, ec)) {
                        std::wstring confirm = L"Overwrite existing disk image?\n\n" + targetPath.wstring() +
                                               L"\nFormat: " + std::wstring(FsFormatToWString(fmt)) +
                                               L"\nSize: " + std::to_wstring(sizeMB) + L" MB";
                        proceed = (MessageBoxW(hwnd, confirm.c_str(), L"Confirm Image Format", MB_YESNO | MB_ICONWARNING) == IDYES);
                    }
                    if (proceed) {
                        PostStatusUpdate(hwnd, L"Formatting " + targetPath.filename().wstring() + L" as " + std::wstring(FsFormatToWString(fmt)) + L"...");
                        g_Workers.Spawn([hwnd, targetPath, fmt, label, sizeMB]() {
                            auto res = std::make_unique<OpCompletePayload>();
                            std::string err;
                            if (VolumeFormatter::FormatImage(targetPath, fmt, label, sizeMB, err)) {
                                res->title = L"Format Complete";
                                res->message = L"Successfully formatted and verified disk image:\n" + targetPath.wstring() +
                                               L"\nFormat: " + std::wstring(FsFormatToWString(fmt)) +
                                               L"\nLabel: " + Utf8ToWide(label) +
                                               L"\nCapacity: " + std::to_wstring(sizeMB) + L" MB";
                                res->statusText = L"Formatted " + targetPath.filename().wstring() + L" (" + std::wstring(FsFormatToWString(fmt)) + L")";
                                res->switchToPage = PAGE_DRIVES;
                                res->triggerRefresh = true;
                            } else {
                                res->title = L"Format Failed";
                                res->message = L"Failed to format disk image:\n" + Utf8ToWide(err);
                                res->statusText = L"Format failed: " + Utf8ToWide(err);
                                res->isError = true;
                            }
                            PostOpComplete(hwnd, std::move(res));
                        });
                    }
                }
            }

            if (LOWORD(wParam) == ID_LIST_VOLUMES && HIWORD(wParam) == LBN_DBLCLK) {
                const int sel = static_cast<int>(SendMessageW(g_hListVolumes, LB_GETCURSEL, 0, 0));
                if (sel >= 0 && sel < static_cast<int>(g_ActiveVolumes.size())) {
                    const auto& vol = g_ActiveVolumes[static_cast<size_t>(sel)];
                    if (vol.virtualSessionId != 0 && !vol.path.empty()) {
                        std::filesystem::path imgPath(vol.path);
                        std::wstring dir = imgPath.has_parent_path() ? imgPath.parent_path().wstring() : L".";
                        ShellExecuteW(hwnd, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    } else if (!vol.mountedDriveLetter.empty()) {
                        std::wstring wDrive = Utf8ToWide(vol.mountedDriveLetter) + L"\\";
                        ShellExecuteW(hwnd, L"open", wDrive.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    }
                }
            }
            break;
        }

        case WM_TIMER: {
            if (wParam == 1) {
                TriggerAsyncRefresh(hwnd, false);
            }
            break;
        }

        case WM_DEVICECHANGE: {
            TriggerAsyncRefresh(hwnd, false);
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
            g_ShuttingDown.store(true, std::memory_order_release);
            KillTimer(hwnd, 1);
            g_Workers.JoinAll();
            g_VdiskSessions.DetachAll();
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

    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool shouldUninitCom = (coHr == S_OK || coHr == S_FALSE);

    Gdiplus::GdiplusStartupInput gdiplusStartupInput;
    if (Gdiplus::GdiplusStartup(&g_gdiplusToken, &gdiplusStartupInput, nullptr) != Gdiplus::Ok) {
        if (shouldUninitCom) CoUninitialize();
        return 1;
    }

    INITCOMMONCONTROLSEX icex{};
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
        if (shouldUninitCom) CoUninitialize();
        return 1;
    }

    g_hWndMain = CreateWindowExW(
        WS_EX_APPWINDOW,
        wc.lpszClassName,
        L"Titan Storage Hub — Universal Storage Control Center",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT,
        980, 640,
        nullptr, nullptr, hInstance, nullptr
    );

    if (!g_hWndMain) {
        g_HeroImage.reset();
        Gdiplus::GdiplusShutdown(g_gdiplusToken);
        if (shouldUninitCom) CoUninitialize();
        return 1;
    }

    ShowWindow(g_hWndMain, nCmdShow);
    UpdateWindow(g_hWndMain);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_ShuttingDown.store(true, std::memory_order_release);
    g_Workers.JoinAll();
    g_VdiskSessions.DetachAll();
    g_HeroImage.reset();
    Gdiplus::GdiplusShutdown(g_gdiplusToken);
    if (shouldUninitCom) CoUninitialize();
    return static_cast<int>(msg.wParam);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    (void)hPrevInstance;
    (void)lpCmdLine;
    return wWinMain(hInstance, nullptr, GetCommandLineW(), nCmdShow);
}
