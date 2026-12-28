#pragma once

#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cwchar>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "idle_trim.hpp"
#include "resource.h"
#include "settings.hpp"
#include "theme.hpp"
#include "timer.hpp"

namespace restcue {

struct LiveSnapshot {
    Phase phase = Phase::Stopped;
    std::uint64_t remainingMs = 0;
    std::uint64_t workDurationMs = 30 * 60 * 1000;
    std::uint64_t restDurationMs = 10 * 1000;
    std::uint64_t capturedTickMs = 0;
    Settings settings;
    bool settingsOpen = false;

    std::uint64_t liveRemaining(std::uint64_t nowMs) const {
        if (phase == Phase::Paused) return remainingMs;
        if (phase == Phase::Stopped) return 0;
        if (nowMs <= capturedTickMs) return remainingMs;
        const std::uint64_t elapsed = nowMs - capturedTickMs;
        return elapsed >= remainingMs ? 0 : (remainingMs - elapsed);
    }
};

class UiEngine {
public:
    struct Callbacks {
        std::function<void(const Settings&)> onSettingsCommitted;
        std::function<void(const LiveSnapshot&)> onStatusChanged;
    };

    explicit UiEngine(Callbacks callbacks, IdleTrimmer* trimmer = nullptr)
        : callbacks_(std::move(callbacks)), trimmer_(trimmer) {}

    ~UiEngine() { stop(); }

    UiEngine(const UiEngine&) = delete;
    UiEngine& operator=(const UiEngine&) = delete;

    void start(const Settings& initial, bool zh) {
        {
            std::lock_guard lock(stateMutex_);
            if (started_) return;
            started_ = true;
            pendingSettings_ = initial;
            hasPendingSettings_ = true;
            zh_.store(zh, std::memory_order_relaxed);
            ready_ = false;
        }
        uiThread_ = std::thread([this] { runThread(); });
        std::unique_lock lock(stateMutex_);
        readyCv_.wait(lock, [this] { return ready_; });
    }

    void stop() {
        HWND host = nullptr;
        {
            std::lock_guard lock(stateMutex_);
            if (!started_) return;
            host = hostWindow_;
        }
        if (host) {
            PostMessageW(host, MsgShutdown, 0, 0);
        }
        if (uiThread_.joinable()) {
            uiThread_.join();
        }
        std::lock_guard lock(stateMutex_);
        started_ = false;
        hostWindow_ = nullptr;
    }

    void applyHostSettings(const Settings& next) {
        HWND host = nullptr;
        {
            std::lock_guard lock(stateMutex_);
            pendingSettings_ = next;
            hasPendingSettings_ = true;
            host = hostWindow_;
        }
        if (host) PostMessageW(host, MsgApplyHostSettings, 0, 0);
    }

    void setChinese(bool zh) {
        zh_.store(zh, std::memory_order_relaxed);
        HWND host = hostWindow();
        if (host) PostMessageW(host, MsgLocaleChanged, 0, 0);
    }

    void openSettings() { post(MsgOpenSettings); }
    void restNow() { post(MsgRestNow); }
    void togglePause() { post(MsgTogglePause); }
    void skipRest() { post(MsgSkipRest); }
    void restartWork() { post(MsgRestartWork); }

    LiveSnapshot snapshot() const {
        std::lock_guard lock(snapshotMutex_);
        return snapshot_;
    }

    static std::wstring clockText(std::uint64_t milliseconds) {
        const auto seconds = (milliseconds + 999) / 1000;
        wchar_t buffer[40]{};
        swprintf_s(buffer, ARRAYSIZE(buffer), L"%02llu:%02llu",
                   static_cast<unsigned long long>(seconds / 60),
                   static_cast<unsigned long long>(seconds % 60));
        return buffer;
    }

    static std::string clockTextUtf8(std::uint64_t milliseconds) {
        const auto seconds = (milliseconds + 999) / 1000;
        char buffer[40]{};
        std::snprintf(buffer, sizeof(buffer), "%02llu:%02llu",
                      static_cast<unsigned long long>(seconds / 60),
                      static_cast<unsigned long long>(seconds % 60));
        return buffer;
    }

private:
    static constexpr wchar_t HostClass[] = L"RestCuePlugin.HostWindow";
    static constexpr wchar_t MainClass[] = L"RestCuePlugin.SettingsWindow";
    static constexpr wchar_t OverlayClass[] = L"RestCuePlugin.Overlay";
    static constexpr wchar_t RestCardClass[] = L"RestCuePlugin.RestCard";
    static constexpr wchar_t SliderClass[] = L"RestCuePlugin.OpacitySlider";

    static constexpr UINT MsgApplyHostSettings = WM_APP + 10;
    static constexpr UINT MsgOpenSettings = WM_APP + 11;
    static constexpr UINT MsgRestNow = WM_APP + 12;
    static constexpr UINT MsgTogglePause = WM_APP + 13;
    static constexpr UINT MsgSkipRest = WM_APP + 14;
    static constexpr UINT MsgRestartWork = WM_APP + 15;
    static constexpr UINT MsgLocaleChanged = WM_APP + 16;
    static constexpr UINT MsgShutdown = WM_APP + 17;
    static constexpr UINT MsgOverlaySkip = WM_APP + 18;

    static constexpr UINT_PTR TickTimerId = 1;
    static constexpr DWORD MainStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    static constexpr DWORD MainExStyle = WS_EX_CONTROLPARENT;
    static constexpr DWORD DwmUseImmersiveDarkMode = 20;
    static constexpr DWORD DwmCaptionColor = 35;
    static constexpr DWORD DwmTextColor = 36;

    struct Control { HWND hwnd; int x, y, width, height; bool heading; };

    struct RestWindow {
        explicit RestWindow(UiEngine* owner, bool isCard) : engine(owner), card(isCard) {}
        UiEngine* engine;
        bool card;
        bool rightPressed = false;
        BYTE alpha = 0;
        theme::OverlayScene scene;
    };

    struct MainPanelCache {
        theme::Surface surface;
        std::wstring phase, countdown;
        int focus = -1, width = 0, height = 0;
        bool active = false;
        bool zh = true;
    };

    HWND hostWindow() const {
        std::lock_guard lock(stateMutex_);
        return hostWindow_;
    }

    void post(UINT msg) {
        HWND host = hostWindow();
        if (host) PostMessageW(host, msg, 0, 0);
    }

    bool isZh() const { return zh_.load(std::memory_order_relaxed); }

    const wchar_t* settingsTitle() const {
        return isZh() ? L"RestCue · 休息提醒" : L"RestCue · Eye Break";
    }

    static UINT dpiFor(HWND hwnd) {
        using GetDpi = UINT(WINAPI*)(HWND);
        static auto getDpi = reinterpret_cast<GetDpi>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
        if (getDpi && hwnd) {
            const UINT dpi = getDpi(hwnd);
            if (dpi) return dpi;
        }
        HDC dc = GetDC(hwnd);
        const UINT dpi = dc ? static_cast<UINT>(GetDeviceCaps(dc, LOGPIXELSY)) : 96;
        if (dc) ReleaseDC(hwnd, dc);
        return dpi ? dpi : 96;
    }

    static int scaled(int value, UINT dpi) {
        return MulDiv(value, static_cast<int>(dpi) * theme::SettingsScalePercent, 9600);
    }

    static void adjustWindowForDpi(RECT& rect, UINT dpi) {
        using Adjust = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
        static auto adjust = reinterpret_cast<Adjust>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi"));
        if (!adjust || !adjust(&rect, MainStyle, FALSE, MainExStyle, dpi)) {
            AdjustWindowRectEx(&rect, MainStyle, FALSE, MainExStyle);
        }
    }

    static int contentSpan(HWND hwnd) {
        RECT client{};
        GetClientRect(hwnd, &client);
        return std::max(1, static_cast<int>(client.right));
    }

    static int place(int value, int span) {
        return MulDiv(value, span, static_cast<int>(theme::MainWidth));
    }

    HICON loadAppIcon(int width, int height) const {
        HICON icon = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(IDI_RESTCUE),
                                                   IMAGE_ICON, width, height, LR_SHARED));
        return icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
    }

    static HFONT makeFont(int points, int span, int weight = FW_NORMAL) {
        const int design = static_cast<int>(theme::MainWidth);
        return CreateFontW(-MulDiv(points, span * 96, design * 72), 0, 0, 0, weight,
                           FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
    }

    bool ensureGdiplus() {
        if (!gdiplus_.ok()) {
            if (!gdiplus_.startup()) return false;
        }
        return true;
    }

    void releaseVisualsIfIdle() {
        if (!mainWindow_ && overlays_.empty() && restCards_.empty()) {
            mainCache_.surface.clear();
            if (trimmer_) trimmer_->touch();
        }
    }

    void setVisualBusy(bool busy) {
        if (visualBusy_ == busy) return;
        visualBusy_ = busy;
        if (trimmer_) trimmer_->setBusy(busy);
    }

    void updateAdaptiveTimer() {
        if (!hostWindow_) return;
        const auto phase = timer_.phase();
        UINT wantMs = 0;
        if (phase == Phase::Resting) {
            wantMs = 50;
        } else if (mainWindow_ && IsWindowVisible(mainWindow_) && phase == Phase::Working) {
            wantMs = 250;
        } else if (phase == Phase::Working) {
            const auto rem = timer_.remaining(GetTickCount64());
            wantMs = (rem <= 1500) ? 50 : 1000;
        } else {
            wantMs = 0; // Paused or Stopped with no active rest animation
        }

        if (wantMs == currentTimerMs_) return;
        if (currentTimerMs_ != 0) KillTimer(hostWindow_, TickTimerId);
        currentTimerMs_ = 0;
        if (wantMs != 0) {
            if (SetTimer(hostWindow_, TickTimerId, wantMs, nullptr)) {
                currentTimerMs_ = wantMs;
            }
        }
    }

    void publishSnapshot(bool forceStatusNotify = false) {
        const auto now = GetTickCount64();
        LiveSnapshot snap;
        snap.phase = timer_.phase();
        snap.remainingMs = timer_.remaining(now);
        snap.workDurationMs = timer_.workDuration();
        snap.restDurationMs = timer_.restDuration();
        snap.capturedTickMs = now;
        snap.settings = settings_;
        snap.settingsOpen = mainWindow_ != nullptr && IsWindowVisible(mainWindow_);

        {
            std::lock_guard lock(snapshotMutex_);
            snapshot_ = snap;
        }

        const auto minuteBucket = (snap.remainingMs + 59999) / 60000;
        const bool shouldNotify = forceStatusNotify ||
            snap.phase != lastNotifiedPhase_ ||
            (snap.phase == Phase::Working && minuteBucket != lastNotifiedMinute_) ||
            (snap.phase == Phase::Resting && (now - lastNotifiedTick_) >= 1000);
        if (shouldNotify) {
            lastNotifiedPhase_ = snap.phase;
            lastNotifiedMinute_ = minuteBucket;
            lastNotifiedTick_ = now;
            if (callbacks_.onStatusChanged) callbacks_.onStatusChanged(snap);
        }
    }

    // --- Settings Window Lifecycle (Created On-Demand, Destroyed On Close) ---

    void layoutControls() {
        if (!mainWindow_) return;
        const int span = contentSpan(mainWindow_);
        HFONT oldUi = uiFont_, oldHeading = headingFont_;
        uiFont_ = makeFont(16, span);
        headingFont_ = makeFont(18, span, FW_SEMIBOLD);
        for (const auto& c : controls_) {
            MoveWindow(c.hwnd, place(c.x, span), place(c.y, span),
                       place(c.width, span), place(c.height, span), TRUE);
            SendMessageW(c.hwnd, WM_SETFONT,
                         reinterpret_cast<WPARAM>(c.heading ? headingFont_ : uiFont_), TRUE);
            InvalidateRect(c.hwnd, nullptr, FALSE);
        }
        if (oldUi) DeleteObject(oldUi);
        if (oldHeading) DeleteObject(oldHeading);
    }

    void fitMainWindow(HWND hwnd, UINT dpi, const RECT* suggested) {
        if (!hwnd || !dpi || fittingWindow_) return;
        fittingWindow_ = true;
        UINT target = dpi;
        bool move = suggested != nullptr;
        const int x = suggested ? suggested->left : 0;
        const int y = suggested ? suggested->top : 0;
        bool changed = move;
        for (int pass = 0; pass < 2; ++pass) {
            const int wantW = scaled(static_cast<int>(theme::MainWidth), target);
            const int wantH = scaled(static_cast<int>(theme::MainHeight), target);
            RECT client{};
            GetClientRect(hwnd, &client);
            if (move) {
                RECT rect{0, 0, wantW, wantH};
                adjustWindowForDpi(rect, target);
                SetWindowPos(hwnd, nullptr, x, y, rect.right - rect.left, rect.bottom - rect.top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                move = false;
                GetClientRect(hwnd, &client);
            }
            if (client.right != wantW || client.bottom != wantH) {
                RECT wr{};
                GetWindowRect(hwnd, &wr);
                SetWindowPos(hwnd, nullptr, 0, 0,
                             (wr.right - wr.left) + (wantW - client.right),
                             (wr.bottom - wr.top) + (wantH - client.bottom),
                             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                changed = true;
            }
            const UINT actual = dpiFor(hwnd);
            if (!actual || actual == target) break;
            target = actual;
        }
        if (changed) layoutControls();
        fittingWindow_ = false;
        if (changed) {
            RedrawWindow(hwnd, nullptr, nullptr,
                         RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME | RDW_UPDATENOW);
        }
    }

    static void centerWindow(HWND hwnd) {
        if (!hwnd) return;
        RECT windowRect{};
        if (!GetWindowRect(hwnd, &windowRect)) return;
        const int width = windowRect.right - windowRect.left;
        const int height = windowRect.bottom - windowRect.top;
        HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!monitor || !GetMonitorInfoW(monitor, &info)) return;
        const RECT& work = info.rcWork;
        const int x = std::max<int>(work.left, work.left + ((work.right - work.left) - width) / 2);
        const int y = std::max<int>(work.top, work.top + ((work.bottom - work.top) - height) / 2);
        SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    static LRESULT CALLBACK childDpiProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                         UINT_PTR id, DWORD_PTR) {
        if (message == WM_DPICHANGED || message == WM_DPICHANGED_BEFOREPARENT) return 0;
        if (message == WM_GETDPISCALEDSIZE) {
            RECT rect{};
            GetWindowRect(hwnd, &rect);
            if (auto* size = reinterpret_cast<SIZE*>(lParam)) {
                size->cx = rect.right - rect.left;
                size->cy = rect.bottom - rect.top;
            }
            return TRUE;
        }
        if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, childDpiProc, id);
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }

    HWND addControl(const wchar_t* cls, const wchar_t* text, int id,
                    int x, int y, int w, int h, DWORD style = 0, bool heading = false) {
        HWND hwnd = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
            0, 0, 0, 0, mainWindow_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            instance_, this);
        controls_.push_back({hwnd, x, y, w, h, heading});
        SetWindowSubclass(hwnd, childDpiProc, 2, 0);
        if (wcscmp(cls, L"BUTTON") == 0) {
            SetWindowSubclass(hwnd, buttonProc, 1, reinterpret_cast<DWORD_PTR>(this));
        }
        return hwnd;
    }

    void setNumber(int id, unsigned value) {
        if (!mainWindow_) return;
        SetDlgItemTextW(mainWindow_, id, std::to_wstring(value).c_str());
    }

    bool readNumber(int id, unsigned& value) const {
        if (!mainWindow_) return false;
        wchar_t text[32]{};
        const int length = GetWindowTextLengthW(GetDlgItem(mainWindow_, id));
        if (length < 1 || length > 6) return false;
        GetDlgItemTextW(mainWindow_, id, text, 32);
        value = 0;
        for (int i = 0; i < length; ++i) {
            if (text[i] < L'0' || text[i] > L'9') return false;
            value = value * 10 + static_cast<unsigned>(text[i] - L'0');
        }
        return true;
    }

    bool forceRestActive() const {
        if (mainWindow_) {
            return SendMessageW(GetDlgItem(mainWindow_, theme::controlId::ForceRest),
                                BM_GETCHECK, 0, 0) == BST_CHECKED;
        }
        return settings_.forceRest;
    }

    void syncControlsFromSettings() {
        if (!mainWindow_) return;
        using namespace theme::controlId;
        setNumber(WorkEdit, settings_.workMinutes);
        setNumber(RestMinEdit, settings_.restSeconds / 60);
        setNumber(RestSecEdit, settings_.restSeconds % 60);
        setNumber(OpacityEdit, settings_.opacity);
        SendDlgItemMessageW(mainWindow_, ForceRest, BM_SETCHECK,
                            settings_.forceRest ? BST_CHECKED : BST_UNCHECKED, 0);
        InvalidateRect(GetDlgItem(mainWindow_, OpacitySlider), nullptr, FALSE);
        InvalidateRect(GetDlgItem(mainWindow_, ForceRest), nullptr, FALSE);
    }

    void updateControlLabelsForLocale() {
        if (!mainWindow_) return;
        using namespace theme::controlId;
        const bool zh = isZh();
        SetWindowTextW(mainWindow_, settingsTitle());
        SetDlgItemTextW(mainWindow_, ForceRest, zh ? L"强制休息" : L"Force rest");
        SetDlgItemTextW(mainWindow_, Apply, zh ? L"保存" : L"Save");
        SetDlgItemTextW(mainWindow_, RestNow, zh ? L"立即休息" : L"Rest now");
        SetDlgItemTextW(mainWindow_, Skip, zh ? L"跳过休息" : L"Skip rest");
        updateDynamicControlState();
        mainCache_.width = 0;
        InvalidateRect(mainWindow_, nullptr, FALSE);
        for (const auto& c : controls_) InvalidateRect(c.hwnd, nullptr, FALSE);
    }

    void createControls() {
        using namespace theme::controlId;
        namespace layout = theme::settingsLayout;
        const bool zh = isZh();
        const DWORD editStyle = WS_TABSTOP | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL;
        const DWORD buttonStyle = WS_TABSTOP | BS_OWNERDRAW;
        auto add = [&](const wchar_t* cls, const wchar_t* label, int id, layout::Placement p, DWORD style) {
            return addControl(cls, label, id, p.x, p.y, p.width, p.height, style);
        };
        add(L"EDIT", L"", WorkEdit, layout::Work, editStyle);
        add(L"BUTTON", zh ? L"增加专注分钟" : L"Increase work minutes", IncreaseWork, layout::WorkUp, BS_OWNERDRAW);
        add(L"BUTTON", zh ? L"减少专注分钟" : L"Decrease work minutes", DecreaseWork, layout::WorkDown, BS_OWNERDRAW);
        add(L"EDIT", L"", RestMinEdit, layout::RestMinutes, editStyle);
        add(L"EDIT", L"", RestSecEdit, layout::RestSeconds, editStyle);
        add(SliderClass, zh ? L"遮罩浓度" : L"Overlay opacity", OpacitySlider, layout::OpacityTrack, WS_TABSTOP);
        add(L"EDIT", L"", OpacityEdit, layout::OpacityValue, editStyle);
        addControl(L"STATIC", L"", Status, 0, 0, 0, 0);
        add(L"BUTTON", zh ? L"强制休息" : L"Force rest", ForceRest, layout::ForceRest, WS_TABSTOP | BS_AUTOCHECKBOX);
        add(L"BUTTON", zh ? L"保存" : L"Save", Apply, layout::Apply, buttonStyle);
        add(L"BUTTON", zh ? L"暂停" : L"Pause", Toggle, layout::Pause, buttonStyle);
        add(L"BUTTON", zh ? L"立即休息" : L"Rest now", RestNow, layout::Rest, buttonStyle);
        add(L"BUTTON", zh ? L"跳过休息" : L"Skip rest", Skip, layout::Skip, buttonStyle);
        for (int id : {WorkEdit, RestMinEdit, RestSecEdit, OpacityEdit}) {
            SendDlgItemMessageW(mainWindow_, id, EM_SETLIMITTEXT, 6, 0);
        }
        syncControlsFromSettings();
        layoutControls();
    }

    void openSettingsWindow() {
        if (!ensureGdiplus()) return;
        setVisualBusy(true);
        if (mainWindow_ && IsWindow(mainWindow_)) {
            ShowWindow(mainWindow_, SW_RESTORE);
            fitMainWindow(mainWindow_, dpiFor(mainWindow_), nullptr);
            SetForegroundWindow(mainWindow_);
            updateAdaptiveTimer();
            publishSnapshot();
            return;
        }

        if (!commonControlsReady_) {
            INITCOMMONCONTROLSEX common{sizeof(INITCOMMONCONTROLSEX), ICC_STANDARD_CLASSES};
            InitCommonControlsEx(&common);
            commonControlsReady_ = true;
        }

        UINT dpi = 96;
        POINT cursor{};
        HMONITOR startMonitor = GetCursorPos(&cursor)
            ? MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY)
            : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        HDC screen = GetDC(nullptr);
        if (screen) {
            dpi = static_cast<UINT>(GetDeviceCaps(screen, LOGPIXELSY));
            ReleaseDC(nullptr, screen);
        }
        if (!dpi) dpi = 96;

        RECT rect{0, 0, scaled(static_cast<int>(theme::MainWidth), dpi),
                        scaled(static_cast<int>(theme::MainHeight), dpi)};
        adjustWindowForDpi(rect, dpi);
        const int initialWidth = rect.right - rect.left;
        const int initialHeight = rect.bottom - rect.top;
        int initialX = CW_USEDEFAULT, initialY = CW_USEDEFAULT;
        MONITORINFO monitorInfo{};
        monitorInfo.cbSize = sizeof(monitorInfo);
        if (startMonitor && GetMonitorInfoW(startMonitor, &monitorInfo)) {
            const RECT& work = monitorInfo.rcWork;
            initialX = std::max<int>(work.left, work.left + ((work.right - work.left) - initialWidth) / 2);
            initialY = std::max<int>(work.top, work.top + ((work.bottom - work.top) - initialHeight) / 2);
        }

        HWND hwnd = CreateWindowExW(MainExStyle, MainClass, settingsTitle(), MainStyle,
            initialX, initialY, initialWidth, initialHeight,
            nullptr, nullptr, instance_, this);
        if (!hwnd) {
            setVisualBusy(!overlays_.empty());
            releaseVisualsIfIdle();
            return;
        }
        fitMainWindow(hwnd, dpiFor(hwnd), nullptr);
        centerWindow(hwnd);
        ShowWindow(hwnd, SW_SHOWNORMAL);
        UpdateWindow(hwnd);
        SetForegroundWindow(hwnd);
        updateDynamicControlState();
        updateAdaptiveTimer();
        publishSnapshot();
    }

    bool applySettingsFromWindow() {
        using namespace theme::controlId;
        unsigned work = 0, minutes = 0, seconds = 0, opacity = 0;
        const bool numbersOk = readNumber(WorkEdit, work) && readNumber(RestMinEdit, minutes) &&
            readNumber(RestSecEdit, seconds) && readNumber(OpacityEdit, opacity) &&
            minutes <= Settings::MaxRestMinutes && seconds <= Settings::MaxRestSecondsPart;
        const Settings updated{work, minutes * 60 + seconds, opacity, forceRestActive()};
        if (!numbersOk || !updated.valid()) {
            const wchar_t* msg = isZh()
                ? L"请输入有效设置：\n\n工作间隔：1～1440 分钟\n休息时长：1 秒～120 分钟（秒数填 0～59）\n遮罩浓度：10～95%"
                : L"Please enter valid values:\n\nWork interval: 1–1440 min\nRest duration: 1 s–120 min (seconds 0–59)\nOverlay opacity: 10–95%";
            MessageBoxW(mainWindow_, msg, settingsTitle(), MB_OK | MB_ICONWARNING);
            return false;
        }
        settings_ = updated;
        timer_.start(GetTickCount64(), static_cast<std::uint64_t>(settings_.workMinutes) * 60000,
                     static_cast<std::uint64_t>(settings_.restSeconds) * 1000);
        if (callbacks_.onSettingsCommitted) callbacks_.onSettingsCommitted(settings_);
        return true;
    }

    // --- Multi-Monitor Rest Overlays ---

    bool ownsOverlay(HWND hwnd) const {
        return std::find(overlays_.begin(), overlays_.end(), hwnd) != overlays_.end() ||
               std::find(restCards_.begin(), restCards_.end(), hwnd) != restCards_.end();
    }

    void hideOverlays() {
        const bool restoreFocus = ownsOverlay(GetForegroundWindow());
        const bool restoreSettings = restoreSettingsAfterRest_;
        restoreSettingsAfterRest_ = false;
        for (HWND hwnd : restCards_) DestroyWindow(hwnd);
        restCards_.clear();
        for (HWND hwnd : overlays_) DestroyWindow(hwnd);
        overlays_.clear();
        if (restoreSettings && mainWindow_ && IsWindow(mainWindow_)) {
            ShowWindow(mainWindow_, SW_SHOWNOACTIVATE);
        }
        if (restoreFocus && previousForeground_ && IsWindow(previousForeground_)) {
            SetForegroundWindow(previousForeground_);
        }
        previousForeground_ = nullptr;
        setVisualBusy(mainWindow_ != nullptr);
        releaseVisualsIfIdle();
    }

    static BOOL CALLBACK enumMonitorOverlayProc(HMONITOR monitor, HDC, LPRECT fallbackRect, LPARAM lParam) {
        auto* self = reinterpret_cast<UiEngine*>(lParam);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        RECT bounds{};
        if (monitor && GetMonitorInfoW(monitor, &info)) {
            bounds = info.rcMonitor;
        } else if (fallbackRect) {
            bounds = *fallbackRect;
        } else {
            return TRUE;
        }
        if (bounds.right <= bounds.left || bounds.bottom <= bounds.top) return TRUE;
        return self->createMonitorOverlay(&bounds);
    }

    BOOL createMonitorOverlay(const RECT* rect) {
        const DWORD exStyle = WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
        const int w = rect->right - rect->left;
        const int h = rect->bottom - rect->top;
        // Keep shade unowned (nullptr): owning a popup to a hidden or minimized
        // window causes Windows to suppress or demote the overlay on some setups.
        HWND shade = CreateWindowExW(exStyle,
            OverlayClass, L"RestCue 休息遮罩", WS_POPUP,
            rect->left, rect->top, w, h,
            nullptr, nullptr, instance_, new RestWindow(this, false));
        if (!shade) {
            winshun::debug("RestCue: CreateWindowExW(Overlay) failed, err=" + std::to_string(GetLastError()));
            return TRUE;
        }
        SetLayeredWindowAttributes(shade, 0, 0, LWA_ALPHA);
        SetWindowPos(shade, HWND_TOPMOST, rect->left, rect->top, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        UpdateWindow(shade);
        overlays_.push_back(shade);

        const auto bounds = theme::restCardBounds(*rect, dpiFor(shade));
        const int cw = bounds.right - bounds.left;
        const int ch = bounds.bottom - bounds.top;
        HWND card = CreateWindowExW(exStyle,
            RestCardClass, L"RestCue 休息倒计时", WS_POPUP,
            bounds.left, bounds.top, cw, ch,
            shade, nullptr, instance_, new RestWindow(this, true));
        if (card) {
            updateRestCue(card, 0);
            SetWindowPos(card, HWND_TOPMOST, bounds.left, bounds.top, cw, ch, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            restCards_.push_back(card);
        } else {
            winshun::debug("RestCue: CreateWindowExW(RestCard) failed, err=" + std::to_string(GetLastError()));
        }
        return TRUE;
    }

    void raiseOverlaysTopmost() {
        for (HWND hwnd : overlays_) {
            if (IsWindow(hwnd)) {
                SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
        }
        for (HWND hwnd : restCards_) {
            if (IsWindow(hwnd)) {
                SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
        }
    }

    bool overlaysAlive() const {
        if (overlays_.empty()) return false;
        for (HWND hwnd : overlays_) {
            if (!IsWindow(hwnd)) return false;
        }
        return true;
    }

    void showOverlays() {
        if (!ensureGdiplus()) {
            winshun::debug("RestCue: GdiplusStartup failed");
            return;
        }
        setVisualBusy(true);
        previousForeground_ = GetForegroundWindow();
        overlayStarted_ = GetTickCount64();
        lastTopmostRaise_ = overlayStarted_;
        lastOverlayFrame_ = 0;
        restoreSettingsAfterRest_ = mainWindow_ && IsWindowVisible(mainWindow_) && !IsIconic(mainWindow_);
        if (restoreSettingsAfterRest_) ShowWindow(mainWindow_, SW_HIDE);
        EnumDisplayMonitors(nullptr, nullptr, enumMonitorOverlayProc, reinterpret_cast<LPARAM>(this));
        if (overlays_.empty()) {
            winshun::debug("RestCue: showOverlays created 0 monitor overlays");
            if (restoreSettingsAfterRest_) {
                ShowWindow(mainWindow_, SW_SHOWNOACTIVATE);
                restoreSettingsAfterRest_ = false;
            }
            setVisualBusy(mainWindow_ != nullptr);
            releaseVisualsIfIdle();
            return;
        }
        raiseOverlaysTopmost();
    }

    void updateRestCue(HWND hwnd, BYTE alpha) {
        auto* state = reinterpret_cast<RestWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!state || !state->card) return;
        RECT rect{};
        GetWindowRect(hwnd, &rect);
        const int width = rect.right - rect.left, height = rect.bottom - rect.top;
        HDC screen = GetDC(nullptr);
        const auto remaining = timer_.remaining(GetTickCount64());
        const auto duration = std::max<std::uint64_t>(1, timer_.restDuration());
        const auto* surface = state->scene.renderCard(screen, width, height, clockText(remaining),
            static_cast<float>(remaining) / static_cast<float>(duration),
            remaining, forceRestActive(), duration, isZh());
        if (surface) {
            POINT destination{rect.left, rect.top}, source{0, 0};
            SIZE size{width, height};
            BLENDFUNCTION blend{AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA};
            if (UpdateLayeredWindow(hwnd, screen, &destination, &size, surface->dc(), &source, 0, &blend, ULW_ALPHA)) {
                state->alpha = alpha;
            }
        }
        if (screen) ReleaseDC(nullptr, screen);
    }

    void drawRestSurface(HWND hwnd, HDC dc) {
        RECT client{};
        GetClientRect(hwnd, &client);
        auto* state = reinterpret_cast<RestWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!state) return;
        if (state->card) {
            const auto remaining = timer_.remaining(GetTickCount64());
            const auto duration = std::max<std::uint64_t>(1, timer_.restDuration());
            const auto* surface = state->scene.renderCard(dc, client.right, client.bottom, clockText(remaining),
                static_cast<float>(remaining) / static_cast<float>(duration),
                remaining, forceRestActive(), duration, isZh());
            if (surface) BitBlt(dc, 0, 0, client.right, client.bottom, surface->dc(), 0, 0, SRCCOPY);
        } else {
            state->scene.paintShade(dc, client.right, client.bottom);
        }
    }

    void updateDynamicControlState() {
        if (!mainWindow_) return;
        using namespace theme::controlId;
        const auto now = GetTickCount64();
        const auto phase = timer_.phase();
        const bool zh = isZh();

        std::wstring text;
        switch (phase) {
        case Phase::Working: text = (zh ? L"工作中 · 距离下次休息 " : L"Working · next rest in ") + clockText(timer_.remaining(now)); break;
        case Phase::Resting: text = (zh ? L"休息中 · 剩余 " : L"Resting · left ") + clockText(timer_.remaining(now)); break;
        case Phase::Paused: text = (zh ? L"已暂停 · 剩余 " : L"Paused · left ") + clockText(timer_.remaining(now)); break;
        default: text = zh ? L"已停止 · 点击“保存”启用提醒" : L"Stopped · click Save to start"; break;
        }
        if (text != lastStatus_) {
            SetDlgItemTextW(mainWindow_, Status, text.c_str());
            lastStatus_ = text;
            const int span = contentSpan(mainWindow_);
            RECT badge{place(555, span), place(25, span), place(785, span), place(135, span)};
            InvalidateRect(mainWindow_, &badge, FALSE);
        }

        const wchar_t* label = phase == Phase::Paused
            ? (zh ? L"继续" : L"Resume")
            : (zh ? L"暂停" : L"Pause");
        wchar_t current[24]{};
        GetDlgItemTextW(mainWindow_, Toggle, current, ARRAYSIZE(current));
        if (wcscmp(label, current) != 0) SetDlgItemTextW(mainWindow_, Toggle, label);

        const bool forced = forceRestActive();
        const bool canPause = phase != Phase::Stopped && !(forced && phase == Phase::Resting);
        const bool canSkip = phase == Phase::Resting && !forced;
        if ((IsWindowEnabled(GetDlgItem(mainWindow_, Toggle)) != FALSE) != canPause) {
            EnableWindow(GetDlgItem(mainWindow_, Toggle), canPause);
        }
        if ((IsWindowEnabled(GetDlgItem(mainWindow_, Skip)) != FALSE) != canSkip) {
            EnableWindow(GetDlgItem(mainWindow_, Skip), canSkip);
        }
    }

    void refresh(bool forceStatusNotify = false) {
        auto now = GetTickCount64();
        timer_.tick(now);
        const auto phase = timer_.phase();
        if (phase == Phase::Resting) {
            if (!overlaysAlive()) {
                if (!overlays_.empty() || !restCards_.empty()) hideOverlays();
                showOverlays();
                now = GetTickCount64();
            }
            if (!overlays_.empty()) {
                if (now >= lastTopmostRaise_ && (now - lastTopmostRaise_) >= 1000) {
                    raiseOverlaysTopmost();
                    lastTopmostRaise_ = now;
                }
                const auto remaining = timer_.remaining(now);
                const auto elapsed = now >= overlayStarted_ ? now - overlayStarted_ : 0;
                const auto alpha = fadeAlpha(elapsed, remaining, timer_.restDuration(), settings_.opacity);
                const auto frame = now / 100;
                for (HWND hwnd : overlays_) SetLayeredWindowAttributes(hwnd, 0, static_cast<BYTE>(alpha), LWA_ALPHA);
                const auto cardAlpha = fadeAlpha(elapsed, remaining, timer_.restDuration(), 100);
                for (HWND hwnd : restCards_) {
                    const auto* state = reinterpret_cast<RestWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
                    if (frame != lastOverlayFrame_ || (state && state->alpha != cardAlpha)) {
                        updateRestCue(hwnd, static_cast<BYTE>(cardAlpha));
                    }
                }
                lastOverlayFrame_ = frame;
            }
        } else if (!overlays_.empty() || !restCards_.empty()) {
            hideOverlays();
        }

        updateDynamicControlState();
        updateAdaptiveTimer();
        publishSnapshot(forceStatusNotify);
    }

    void handleHostSettings() {
        Settings incoming;
        {
            std::lock_guard lock(stateMutex_);
            if (!hasPendingSettings_) return;
            incoming = pendingSettings_;
            hasPendingSettings_ = false;
        }
        if (!incoming.valid()) return;

        const bool firstStart = (timer_.phase() == Phase::Stopped);
        const bool durationChanged = (incoming.workMinutes != settings_.workMinutes) ||
                                     (incoming.restSeconds != settings_.restSeconds);
        const bool visualsChanged = (incoming.opacity != settings_.opacity) ||
                                    (incoming.forceRest != settings_.forceRest);
        settings_ = incoming;
        if (mainWindow_) syncControlsFromSettings();

        if (firstStart || durationChanged) {
            if (!overlays_.empty()) hideOverlays();
            timer_.start(GetTickCount64(),
                         static_cast<std::uint64_t>(settings_.workMinutes) * 60000,
                         static_cast<std::uint64_t>(settings_.restSeconds) * 1000);
            refresh(true);
        } else if (visualsChanged) {
            for (HWND card : restCards_) {
                auto* state = reinterpret_cast<RestWindow*>(GetWindowLongPtrW(card, GWLP_USERDATA));
                if (state) updateRestCue(card, state->alpha);
            }
            refresh(true);
        }
    }

    void handleCommand(int id) {
        using namespace theme::controlId;
        const auto now = GetTickCount64();
        switch (id) {
        case Apply:
            if (!applySettingsFromWindow()) return;
            break;
        case Toggle:
            if (forceRestActive() && timer_.phase() == Phase::Resting) break;
            if (timer_.phase() == Phase::Paused) timer_.resume(now);
            else timer_.pause(now);
            break;
        case RestNow:
            hideOverlays();
            timer_.restNow(now);
            break;
        case Skip:
            if (!forceRestActive()) timer_.skipRest(now);
            break;
        case IncreaseWork:
        case DecreaseWork: {
            unsigned value = Settings::MinWorkMinutes;
            readNumber(WorkEdit, value);
            const int next = std::clamp(static_cast<int>(value) + (id == IncreaseWork ? 1 : -1),
                                        static_cast<int>(Settings::MinWorkMinutes),
                                        static_cast<int>(Settings::MaxWorkMinutes));
            setNumber(WorkEdit, static_cast<unsigned>(next));
            return;
        }
        case ForceRest:
            settings_.forceRest = forceRestActive();
            if (callbacks_.onSettingsCommitted) callbacks_.onSettingsCommitted(settings_);
            for (HWND card : restCards_) {
                auto* state = reinterpret_cast<RestWindow*>(GetWindowLongPtrW(card, GWLP_USERDATA));
                if (state) updateRestCue(card, state->alpha);
            }
            refresh(true);
            return;
        default:
            return;
        }
        refresh(true);
    }

    // --- Custom Control & Window Painting ---

    void drawMain(HDC dc) {
        if (!mainWindow_) return;
        RECT client{};
        GetClientRect(mainWindow_, &client);
        if (client.right <= 0 || client.bottom <= 0) return;
        const bool zh = isZh();
        std::wstring phase;
        switch (timer_.phase()) {
        case Phase::Working: phase = zh ? L"工作中 · 距离休息" : L"Working · next rest"; break;
        case Phase::Resting: phase = zh ? L"休息中 · 剩余时间" : L"Resting · remaining"; break;
        case Phase::Paused: phase = zh ? L"已暂停 · 剩余时间" : L"Paused · remaining"; break;
        default: phase = zh ? L"已停止提醒" : L"Reminder stopped"; break;
        }
        const auto countdown = clockText(timer_.remaining(GetTickCount64()));
        const int focus = GetDlgCtrlID(GetFocus());
        const bool active = timer_.phase() == Phase::Working || timer_.phase() == Phase::Resting;
        auto& cache = mainCache_;
        if (cache.width != client.right || cache.height != client.bottom || cache.phase != phase ||
            cache.countdown != countdown || cache.focus != focus || cache.active != active ||
            cache.zh != zh || !cache.surface.dc()) {
            if (!cache.surface.resize(dc, client.right, client.bottom)) return;
            Gdiplus::Graphics graphics(cache.surface.dc());
            graphics.Clear(theme::opaque(theme::Background));
            const float scale = static_cast<float>(client.right) / theme::MainWidth;
            const std::wstring badge = zh ? (L"v" RESTCUE_VERSION_WSTR L" · Win顺插件")
                                          : (L"v" RESTCUE_VERSION_WSTR L" · WinShun");
            theme::mainPanel(graphics, scale, phase, countdown, active, focus, zh, badge);
            cache.phase = phase;
            cache.countdown = countdown;
            cache.focus = focus;
            cache.width = client.right;
            cache.height = client.bottom;
            cache.active = active;
            cache.zh = zh;
        }
        BitBlt(dc, 0, 0, client.right, client.bottom, cache.surface.dc(), 0, 0, SRCCOPY);
    }

    static void blitBuffered(HDC dc, int width, int height,
                             void (*paint)(HDC, int, int, LPARAM), LPARAM param) {
        theme::Surface buffer;
        if (width <= 0 || height <= 0 || !buffer.resize(dc, width, height)) return;
        paint(buffer.dc(), width, height, param);
        BitBlt(dc, 0, 0, width, height, buffer.dc(), 0, 0, SRCCOPY);
    }

    struct ButtonPaint {
        HWND hwnd;
        const wchar_t* label;
        UINT id;
        UINT state;
    };

    static void paintButton(HDC dc, int width, int height, LPARAM param) {
        using namespace theme::controlId;
        const auto* item = reinterpret_cast<const ButtonPaint*>(param);
        const Gdiplus::RectF rect(0, 0, static_cast<float>(width), static_cast<float>(height));
        RECT bounds{0, 0, width, height};
        POINT point{};
        GetCursorPos(&point);
        ScreenToClient(item->hwnd, &point);
        const bool hover = PtInRect(&bounds, point) != FALSE;
        const bool pressed = (item->state & ODS_SELECTED) != 0;
        const bool focus = (item->state & ODS_FOCUS) != 0;
        const bool enabled = !(item->state & ODS_DISABLED);
        if (item->id == IncreaseWork || item->id == DecreaseWork) {
            theme::stepper(dc, rect, item->id == IncreaseWork, enabled, pressed, hover, focus);
        } else {
            theme::button(dc, rect, item->label, item->id == Apply, enabled, pressed, hover, focus);
        }
    }

    static void drawButton(const DRAWITEMSTRUCT& item) {
        wchar_t label[80]{};
        GetWindowTextW(item.hwndItem, label, ARRAYSIZE(label));
        RECT bounds{};
        GetClientRect(item.hwndItem, &bounds);
        ButtonPaint paint{item.hwndItem, label, static_cast<UINT>(item.CtlID), item.itemState};
        blitBuffered(item.hDC, bounds.right, bounds.bottom, paintButton, reinterpret_cast<LPARAM>(&paint));
    }

    static void paintCheck(HDC dc, int width, int height, LPARAM param) {
        HWND hwnd = reinterpret_cast<HWND>(param);
        wchar_t label[80]{};
        GetWindowTextW(hwnd, label, ARRAYSIZE(label));
        RECT bounds{0, 0, width, height};
        POINT point{};
        GetCursorPos(&point);
        ScreenToClient(hwnd, &point);
        const bool hover = PtInRect(&bounds, point) != FALSE;
        theme::checkBox(dc, Gdiplus::RectF(0, 0, static_cast<float>(width), static_cast<float>(height)),
            label, SendMessageW(hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED,
            (GetKeyState(VK_LBUTTON) & 0x8000) && hover, hover, GetFocus() == hwnd);
    }

    static LRESULT CALLBACK buttonProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                       UINT_PTR id, DWORD_PTR) {
        const int controlId = GetDlgCtrlID(hwnd);
        const bool customCheck = (controlId == theme::controlId::ForceRest);
        if (message == WM_ERASEBKGND) return 1;
        if (customCheck && message == WM_PAINT) {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            RECT bounds{};
            GetClientRect(hwnd, &bounds);
            blitBuffered(dc, bounds.right, bounds.bottom, paintCheck, reinterpret_cast<LPARAM>(hwnd));
            EndPaint(hwnd, &ps);
            return 0;
        }
        if (message == WM_MOUSEMOVE) {
            TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tracking);
            if (!GetPropW(hwnd, L"RestCueHover")) {
                SetPropW(hwnd, L"RestCueHover", reinterpret_cast<HANDLE>(1));
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (GetCapture() != hwnd) return 0;
        } else if (message == WM_MOUSELEAVE || message == WM_SETFOCUS || message == WM_KILLFOCUS) {
            RemovePropW(hwnd, L"RestCueHover");
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (message == WM_NCDESTROY) {
            RemovePropW(hwnd, L"RestCueHover");
            RemoveWindowSubclass(hwnd, buttonProc, id);
        }
        return DefSubclassProc(hwnd, message, wParam, lParam);
    }

    static LRESULT CALLBACK sliderProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_NCCREATE) {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return DefWindowProcW(hwnd, message, wParam, lParam);
        }
        auto* self = reinterpret_cast<UiEngine*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);

        using namespace theme::controlId;
        constexpr int minOpacity = static_cast<int>(Settings::MinOpacity);
        constexpr int maxOpacity = static_cast<int>(Settings::MaxOpacity);
        constexpr int opacityRange = maxOpacity - minOpacity;
        unsigned value = self->settings_.opacity;
        unsigned input = 0;
        if (self->readNumber(OpacityEdit, input)) {
            value = std::clamp(input, Settings::MinOpacity, Settings::MaxOpacity);
        }
        auto fromPoint = [&] {
            RECT rect{};
            GetClientRect(hwnd, &rect);
            const float edge = rect.bottom * .5f;
            const int x = static_cast<short>(LOWORD(lParam));
            const float fraction = (x - edge) / std::max(1.0f, rect.right - edge * 2);
            const auto next = static_cast<unsigned>(std::clamp(
                static_cast<int>(std::lround(minOpacity + opacityRange * fraction)), minOpacity, maxOpacity));
            self->setNumber(OpacityEdit, next);
        };
        switch (message) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            RECT rect{};
            GetClientRect(hwnd, &rect);
            theme::Surface buffer;
            if (buffer.resize(dc, rect.right, rect.bottom)) {
                theme::slider(buffer.dc(), rect.right, rect.bottom, value, GetFocus() == hwnd,
                              Settings::MinOpacity, Settings::MaxOpacity);
                BitBlt(dc, 0, 0, rect.right, rect.bottom, buffer.dc(), 0, 0, SRCCOPY);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_GETDLGCODE: return DLGC_WANTARROWS;
        case WM_LBUTTONDOWN: SetFocus(hwnd); SetCapture(hwnd); fromPoint(); return 0;
        case WM_MOUSEMOVE: if (GetCapture() == hwnd) fromPoint(); return 0;
        case WM_LBUTTONUP: if (GetCapture() == hwnd) { fromPoint(); ReleaseCapture(); } return 0;
        case WM_KEYDOWN: {
            int next = static_cast<int>(value);
            switch (wParam) {
            case VK_LEFT: case VK_DOWN: --next; break;
            case VK_RIGHT: case VK_UP: ++next; break;
            case VK_HOME: next = minOpacity; break;
            case VK_END: next = maxOpacity; break;
            case VK_PRIOR: next += 10; break;
            case VK_NEXT: next -= 10; break;
            default: return DefWindowProcW(hwnd, message, wParam, lParam);
            }
            self->setNumber(OpacityEdit, static_cast<unsigned>(std::clamp(next, minOpacity, maxOpacity)));
            return 0;
        }
        case WM_MOUSEWHEEL:
            self->setNumber(OpacityEdit, static_cast<unsigned>(std::clamp(static_cast<int>(value) +
                (static_cast<short>(HIWORD(wParam)) > 0 ? 1 : -1), minOpacity, maxOpacity)));
            return 0;
        case WM_SETFOCUS: case WM_KILLFOCUS:
            InvalidateRect(hwnd, nullptr, FALSE);
            if (self->mainWindow_) InvalidateRect(self->mainWindow_, nullptr, FALSE);
            return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    static LRESULT CALLBACK overlayProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_CREATE) {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return 0;
        }
        auto* state = reinterpret_cast<RestWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        switch (message) {
        case WM_NCDESTROY:
            if (state) {
                state->scene.clear();
                delete state;
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            }
            break;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            if (state && state->engine) {
                if (state->card) state->engine->updateRestCue(hwnd, state->alpha);
                else state->engine->drawRestSurface(hwnd, dc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_PRINTCLIENT:
            if (state && state->engine) state->engine->drawRestSurface(hwnd, reinterpret_cast<HDC>(wParam));
            return 0;
        case WM_ERASEBKGND: return 1;
        case WM_LBUTTONUP: return 0;
        case WM_SETCURSOR:
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            return TRUE;
        case WM_RBUTTONDOWN:
            if (state && state->engine) {
                const auto now = GetTickCount64();
                const auto elapsed = now >= state->engine->overlayStarted_ ? (now - state->engine->overlayStarted_) : 0;
                if (elapsed >= 250) state->rightPressed = true;
            }
            return 0;
        case WM_RBUTTONUP:
            if (state && state->engine && state->rightPressed) {
                state->rightPressed = false;
                if (!state->engine->forceRestActive()) {
                    PostMessageW(state->engine->hostWindow_, MsgOverlaySkip, 0, 0);
                }
            }
            return 0;
        case WM_CLOSE:
            if (state && state->engine && !state->engine->forceRestActive()) {
                PostMessageW(state->engine->hostWindow_, MsgOverlaySkip, 0, 0);
            }
            return 0;
        case WM_DPICHANGED: {
            const RECT* rect = reinterpret_cast<RECT*>(lParam);
            SetWindowPos(hwnd, HWND_TOPMOST, rect->left, rect->top, rect->right - rect->left,
                         rect->bottom - rect->top, SWP_NOACTIVATE);
            if (state && state->engine && state->card) {
                state->engine->updateRestCue(hwnd, state->alpha);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    static LRESULT CALLBACK mainProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_NCCREATE) {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return DefWindowProcW(hwnd, message, wParam, lParam);
        }
        auto* self = reinterpret_cast<UiEngine*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);

        using namespace theme::controlId;
        switch (message) {
        case WM_CREATE: {
            self->mainWindow_ = hwnd;
            self->darkBrush_ = CreateSolidBrush(theme::Background);
            self->editBrush_ = CreateSolidBrush(theme::EditBackground);
            BOOL dark = FALSE;
            DwmSetWindowAttribute(hwnd, DwmUseImmersiveDarkMode, &dark, sizeof(dark));
            COLORREF caption = theme::Background, foreground = theme::Foreground;
            DwmSetWindowAttribute(hwnd, DwmCaptionColor, &caption, sizeof(caption));
            DwmSetWindowAttribute(hwnd, DwmTextColor, &foreground, sizeof(foreground));
            self->createControls();
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            self->drawMain(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_PRINTCLIENT:
            self->drawMain(reinterpret_cast<HDC>(wParam));
            return 0;
        case WM_ERASEBKGND: return 1;
        case WM_DRAWITEM:
            if (wParam) {
                drawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
                return TRUE;
            }
            break;
        case WM_COMMAND:
            if (HIWORD(wParam) == BN_CLICKED) {
                self->handleCommand(LOWORD(wParam));
            } else if (LOWORD(wParam) == OpacityEdit && HIWORD(wParam) == EN_CHANGE) {
                InvalidateRect(GetDlgItem(hwnd, OpacitySlider), nullptr, FALSE);
            } else if (HIWORD(wParam) == EN_SETFOCUS || HIWORD(wParam) == EN_KILLFOCUS) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_GETDPISCALEDSIZE: {
            const UINT dpi = static_cast<UINT>(wParam);
            auto* size = reinterpret_cast<SIZE*>(lParam);
            if (!dpi || !size) break;
            RECT rect{0, 0, scaled(static_cast<int>(theme::MainWidth), dpi),
                            scaled(static_cast<int>(theme::MainHeight), dpi)};
            adjustWindowForDpi(rect, dpi);
            size->cx = rect.right - rect.left;
            size->cy = rect.bottom - rect.top;
            return TRUE;
        }
        case WM_DPICHANGED: {
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            const UINT dpi = LOWORD(wParam);
            if (suggested && dpi) self->fitMainWindow(hwnd, dpi, suggested);
            return 0;
        }
        case WM_CTLCOLOREDIT:
            SetTextColor(reinterpret_cast<HDC>(wParam), theme::Foreground);
            SetBkColor(reinterpret_cast<HDC>(wParam), theme::EditBackground);
            return reinterpret_cast<LRESULT>(self->editBrush_);
        case WM_CTLCOLORSTATIC:
            SetTextColor(reinterpret_cast<HDC>(wParam), theme::Foreground);
            SetBkColor(reinterpret_cast<HDC>(wParam), theme::Background);
            return reinterpret_cast<LRESULT>(self->darkBrush_);
        case WM_CLOSE:
            self->restoreSettingsAfterRest_ = false;
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            self->restoreSettingsAfterRest_ = false;
            self->controls_.clear();
            self->mainCache_.surface.clear();
            self->mainCache_.width = 0;
            self->mainCache_.height = 0;
            self->lastStatus_.clear();
            if (self->uiFont_) { DeleteObject(self->uiFont_); self->uiFont_ = nullptr; }
            if (self->headingFont_) { DeleteObject(self->headingFont_); self->headingFont_ = nullptr; }
            if (self->darkBrush_) { DeleteObject(self->darkBrush_); self->darkBrush_ = nullptr; }
            if (self->editBrush_) { DeleteObject(self->editBrush_); self->editBrush_ = nullptr; }
            self->mainWindow_ = nullptr;
            self->setVisualBusy(!self->overlays_.empty());
            self->updateAdaptiveTimer();
            self->releaseVisualsIfIdle();
            self->publishSnapshot();
            return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    static LRESULT CALLBACK hostProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_NCCREATE) {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return DefWindowProcW(hwnd, message, wParam, lParam);
        }
        auto* self = reinterpret_cast<UiEngine*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, message, wParam, lParam);

        switch (message) {
        case WM_TIMER:
            if (wParam == TickTimerId) self->refresh();
            return 0;
        case MsgApplyHostSettings:
            self->handleHostSettings();
            return 0;
        case MsgOpenSettings:
            self->openSettingsWindow();
            return 0;
        case MsgRestNow:
            self->hideOverlays();
            self->timer_.restNow(GetTickCount64());
            self->refresh(true);
            return 0;
        case MsgTogglePause:
            if (!(self->forceRestActive() && self->timer_.phase() == Phase::Resting)) {
                const auto now = GetTickCount64();
                if (self->timer_.phase() == Phase::Paused) self->timer_.resume(now);
                else self->timer_.pause(now);
                self->refresh(true);
            }
            return 0;
        case MsgSkipRest:
        case MsgOverlaySkip:
            if (!self->forceRestActive()) {
                self->timer_.skipRest(GetTickCount64());
                self->refresh(true);
            }
            return 0;
        case MsgRestartWork:
            self->hideOverlays();
            self->timer_.restartWork(GetTickCount64());
            self->refresh(true);
            return 0;
        case MsgLocaleChanged:
            self->updateControlLabelsForLocale();
            for (HWND card : self->restCards_) {
                auto* state = reinterpret_cast<RestWindow*>(GetWindowLongPtrW(card, GWLP_USERDATA));
                if (state) self->updateRestCue(card, state->alpha);
            }
            self->publishSnapshot(true);
            return 0;
        case WM_DISPLAYCHANGE:
            if (!self->overlays_.empty()) self->hideOverlays();
            self->refresh();
            return 0;
        case WM_POWERBROADCAST:
            if (wParam == PBT_APMSUSPEND) self->hideOverlays();
            if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                self->timer_.onSystemResume(GetTickCount64());
                self->refresh(true);
            }
            return TRUE;
        case MsgShutdown:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (self->currentTimerMs_ != 0) {
                KillTimer(hwnd, TickTimerId);
                self->currentTimerMs_ = 0;
            }
            self->hideOverlays();
            if (self->mainWindow_ && IsWindow(self->mainWindow_)) {
                DestroyWindow(self->mainWindow_);
            }
            self->gdiplus_.shutdown();
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    void registerClasses() {
        WNDCLASSEXW cls{};
        cls.cbSize = sizeof(cls);
        cls.hInstance = instance_;
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.hIcon = loadAppIcon(GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON));
        cls.hIconSm = loadAppIcon(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON));
        cls.hbrBackground = nullptr;

        cls.lpszClassName = HostClass;
        cls.lpfnWndProc = hostProc;
        RegisterClassExW(&cls);

        cls.lpszClassName = MainClass;
        cls.lpfnWndProc = mainProc;
        RegisterClassExW(&cls);

        cls.lpszClassName = OverlayClass;
        cls.lpfnWndProc = overlayProc;
        RegisterClassExW(&cls);

        cls.lpszClassName = RestCardClass;
        cls.lpfnWndProc = overlayProc;
        RegisterClassExW(&cls);

        cls.lpszClassName = SliderClass;
        cls.lpfnWndProc = sliderProc;
        RegisterClassExW(&cls);
    }

    void runThread() {
        instance_ = GetModuleHandleW(nullptr);
        registerClasses();

        // Top-level invisible owner window (NOT HWND_MESSAGE) so it receives
        // WM_POWERBROADCAST and WM_DISPLAYCHANGE without ever taking focus.
        HWND host = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, HostClass,
            L"RestCuePluginHost", WS_POPUP, 0, 0, 0, 0,
            nullptr, nullptr, instance_, this);
        {
            std::lock_guard lock(stateMutex_);
            hostWindow_ = host;
            ready_ = true;
        }
        readyCv_.notify_all();
        if (!host) return;

        handleHostSettings();

        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            if (mainWindow_ && message.message == WM_KEYDOWN && message.wParam == VK_RETURN &&
                (message.hwnd == GetDlgItem(mainWindow_, theme::controlId::WorkEdit) ||
                 message.hwnd == GetDlgItem(mainWindow_, theme::controlId::RestMinEdit) ||
                 message.hwnd == GetDlgItem(mainWindow_, theme::controlId::RestSecEdit) ||
                 message.hwnd == GetDlgItem(mainWindow_, theme::controlId::OpacityEdit))) {
                handleCommand(theme::controlId::Apply);
                continue;
            }
            if (mainWindow_ && (message.hwnd == mainWindow_ || IsChild(mainWindow_, message.hwnd)) &&
                IsDialogMessageW(mainWindow_, &message)) {
                continue;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        UnregisterClassW(SliderClass, instance_);
        UnregisterClassW(RestCardClass, instance_);
        UnregisterClassW(OverlayClass, instance_);
        UnregisterClassW(MainClass, instance_);
        UnregisterClassW(HostClass, instance_);
    }

    Callbacks callbacks_;
    IdleTrimmer* trimmer_ = nullptr;

    mutable std::mutex stateMutex_;
    std::condition_variable readyCv_;
    bool started_ = false;
    bool ready_ = false;
    Settings pendingSettings_;
    bool hasPendingSettings_ = false;
    HWND hostWindow_ = nullptr;
    std::thread uiThread_;
    std::atomic<bool> zh_{true};

    mutable std::mutex snapshotMutex_;
    LiveSnapshot snapshot_;

    // UI-thread-only state
    HINSTANCE instance_ = nullptr;
    Settings settings_;
    Timer timer_;
    theme::Runtime gdiplus_;
    bool commonControlsReady_ = false;
    bool visualBusy_ = false;
    UINT currentTimerMs_ = 0;

    HWND mainWindow_ = nullptr;
    HWND previousForeground_ = nullptr;
    HFONT uiFont_ = nullptr;
    HFONT headingFont_ = nullptr;
    HBRUSH darkBrush_ = nullptr;
    HBRUSH editBrush_ = nullptr;
    std::vector<Control> controls_;
    std::vector<HWND> overlays_;
    std::vector<HWND> restCards_;
    MainPanelCache mainCache_;
    bool fittingWindow_ = false;
    bool restoreSettingsAfterRest_ = false;
    ULONGLONG overlayStarted_ = 0;
    ULONGLONG lastTopmostRaise_ = 0;
    std::uint64_t lastOverlayFrame_ = 0;
    std::wstring lastStatus_;

    Phase lastNotifiedPhase_ = Phase::Stopped;
    std::uint64_t lastNotifiedMinute_ = 0;
    ULONGLONG lastNotifiedTick_ = 0;
};

} // namespace restcue
