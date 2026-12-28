#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include "winshun.h"
#include "idle_trim.hpp"
#include "settings.hpp"
#include "ui_engine.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <string>
#include <vector>

namespace {

using winshun::ActionRequest;
using winshun::Effects;
using winshun::Item;
using winshun::Items;
using winshun::Json;
using winshun::Query;

constexpr const char* kIconPlugin = "icon.png";
constexpr const char* kIconSettings = "glyph:U+E713";
constexpr const char* kIconRest = "glyph:U+E7B3";
constexpr const char* kIconPause = "glyph:U+E769";
constexpr const char* kIconPlay = "glyph:U+E768";
constexpr const char* kIconSkip = "glyph:U+E893";
constexpr const char* kIconRestart = "glyph:U+E72C";

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool matchesFilter(const std::string& filter, const std::string& haystack) {
    if (filter.empty()) return true;
    return toLowerAscii(haystack).find(toLowerAscii(filter)) != std::string::npos;
}

std::string formatDuration(unsigned seconds, bool zh) {
    const unsigned m = seconds / 60;
    const unsigned s = seconds % 60;
    if (m > 0 && s > 0) {
        return zh ? (std::to_string(m) + " 分 " + std::to_string(s) + " 秒")
                  : (std::to_string(m) + "m " + std::to_string(s) + "s");
    }
    if (m > 0) {
        return zh ? (std::to_string(m) + " 分钟") : (std::to_string(m) + " min");
    }
    return zh ? (std::to_string(s) + " 秒") : (std::to_string(s) + " s");
}

class RestCuePlugin : public winshun::Plugin {
public:
    RestCuePlugin()
        : ui_(restcue::UiEngine::Callbacks{
              [this](const restcue::Settings& updated) {
                  updateSettings(updated.toJson());
              },
              [this](const restcue::LiveSnapshot& snap) {
                  pushCardStatus(snap);
              }
          }, &trimmer_) {}

    ~RestCuePlugin() override {
        ui_.stop();
        trimmer_.stop();
    }

protected:
    std::string name() const override { return "erkundensie.restcue"; }

    void initialized() override {
        zh_.store(chinese(), std::memory_order_relaxed);
        trimmer_.start();
        const auto initial = restcue::Settings::fromJson(settings());
        ui_.start(initial, zh_.load(std::memory_order_relaxed));
    }

    void settingsChanged(const Json& s) override {
        trimmer_.touch();
        ui_.applyHostSettings(restcue::Settings::fromJson(s));
    }

    void appearanceChanged() override {
        const bool isZh = chinese();
        zh_.store(isZh, std::memory_order_relaxed);
        ui_.setChinese(isZh);
    }

    void showSettings() override {
        trimmer_.touch();
        ui_.openSettings();
    }

    void shuttingDown() override {
        ui_.stop();
        trimmer_.stop();
    }

    Json trayMenu() override {
        const bool zh = chinese();
        const auto snap = ui_.snapshot();
        const auto rem = snap.liveRemaining(::GetTickCount64());
        const auto clock = restcue::UiEngine::clockTextUtf8(rem);

        std::string statusTitle;
        switch (snap.phase) {
        case restcue::Phase::Working:
            statusTitle = zh ? ("工作中 · 距离下次休息 " + clock) : ("Working · next rest " + clock);
            break;
        case restcue::Phase::Resting:
            statusTitle = zh ? ("休息中 · 剩余 " + clock) : ("Resting · " + clock + " left");
            break;
        case restcue::Phase::Paused:
            statusTitle = zh ? ("已暂停 · 剩余 " + clock) : ("Paused · " + clock + " left");
            break;
        default:
            statusTitle = zh ? "已停止" : "Stopped";
            break;
        }

        const bool forced = snap.settings.forceRest;
        const bool canPause = snap.phase != restcue::Phase::Stopped &&
                              !(forced && snap.phase == restcue::Phase::Resting);
        const bool canSkip = snap.phase == restcue::Phase::Resting && !forced;

        Json::Array items;
        items.push_back(Json::Object {
            {"id", "status"},
            {"title", statusTitle},
            {"enabled", false}
        });
        items.push_back(Json::Object {}); // separator
        items.push_back(Json::Object {
            {"id", "open"},
            {"title", zh ? "打开设置" : "Open settings"},
            {"enabled", true}
        });
        items.push_back(Json::Object {
            {"id", "toggle"},
            {"title", snap.phase == restcue::Phase::Paused
                ? (zh ? "继续提醒" : "Resume reminder")
                : (zh ? "暂停提醒" : "Pause reminder")},
            {"enabled", canPause}
        });
        items.push_back(Json::Object {
            {"id", "rest"},
            {"title", zh ? "立即休息" : "Rest now"},
            {"enabled", true}
        });
        items.push_back(Json::Object {
            {"id", "skip"},
            {"title", zh ? "跳过本次休息" : "Skip this rest"},
            {"enabled", canSkip}
        });
        items.push_back(Json::Object {
            {"id", "restart"},
            {"title", zh ? "重新计时" : "Restart work timer"},
            {"enabled", !(forced && snap.phase == restcue::Phase::Resting)}
        });
        return Json(std::move(items));
    }

    void menu(const std::string& id) override {
        trimmer_.touch();
        if (id == "open") {
            ui_.openSettings();
        } else if (id == "toggle") {
            ui_.togglePause();
        } else if (id == "rest") {
            ui_.restNow();
        } else if (id == "skip") {
            ui_.skipRest();
        } else if (id == "restart") {
            ui_.restartWork();
        }
    }

    Json queryResult(const Query& q) override {
        return Json::Object {
            {"items", winshun::itemsJson(query(q))},
            {"rerun", 1}
        };
    }

    Items query(const Query& q) override {
        trimmer_.touch();
        const bool zh = chinese();
        const auto snap = ui_.snapshot();
        const auto rem = snap.liveRemaining(::GetTickCount64());
        const auto clock = restcue::UiEngine::clockTextUtf8(rem);
        const std::string filter = winshun::trim(q.text);
        const bool forced = snap.settings.forceRest;

        Items items;

        // Primary live status row (always shown unless user typed a specific action filter)
        Item status("status", "");
        status.withIcon(kIconPlugin);
        status.withCopy(clock);
        const std::string cfgSummary = zh
            ? ("专注 " + std::to_string(snap.settings.workMinutes) + " 分钟 · 休息 " +
               formatDuration(snap.settings.restSeconds, true) + " · 遮罩 " +
               std::to_string(snap.settings.opacity) + "%" + (forced ? " · 强制休息" : ""))
            : ("Work " + std::to_string(snap.settings.workMinutes) + " min · Rest " +
               formatDuration(snap.settings.restSeconds, false) + " · Opacity " +
               std::to_string(snap.settings.opacity) + "%" + (forced ? " · Forced" : ""));

        switch (snap.phase) {
        case restcue::Phase::Working:
            status.title = zh ? ("工作中 · 距离下次休息 " + clock) : ("Working · next rest in " + clock);
            status.subtitle = (zh ? "Enter 立即休息 · " : "Enter to rest now · ") + cfgSummary;
            break;
        case restcue::Phase::Resting:
            status.title = zh ? ("休息中 · 剩余 " + clock) : ("Resting · " + clock + " left");
            status.subtitle = forced
                ? (zh ? "强制休息进行中，请完成本次休息" : "Forced rest active, please complete break")
                : (zh ? "Enter 跳过本次休息 · 右键浮窗也可退出" : "Enter to skip rest · or right-click overlay");
            if (forced) status.invalid();
            break;
        case restcue::Phase::Paused:
            status.title = zh ? ("已暂停 · 剩余 " + clock) : ("Paused · " + clock + " left");
            status.subtitle = (zh ? "Enter 继续提醒 · " : "Enter to resume · ") + cfgSummary;
            break;
        default:
            status.title = zh ? "RestCue 已停止" : "RestCue stopped";
            status.subtitle = zh ? "Enter 打开设置窗口" : "Enter to open settings window";
            break;
        }
        if (filter.empty() || matchesFilter(filter, status.title + " " + status.subtitle)) {
            items.push_back(std::move(status));
        }

        auto addAction = [&](const char* id, const std::string& title, const std::string& subtitle,
                             const char* icon, const char* aliases, bool fav = true) {
            if (!matchesFilter(filter, title + " " + subtitle + " " + aliases)) return;
            Item it(id, title, subtitle);
            it.withIcon(icon);
            if (fav) it.favoritable();
            items.push_back(std::move(it));
        };

        addAction("open_settings",
                  zh ? "打开 RestCue 设置窗口" : "Open RestCue settings window",
                  zh ? "调整专注时长、休息时长、遮罩浓度与强制休息" : "Configure work interval, rest duration, opacity and forced rest",
                  kIconSettings,
                  "settings config 设置 窗口 界面");

        addAction("rest_now",
                  zh ? ("立即休息（" + formatDuration(snap.settings.restSeconds, true) + "）")
                     : ("Rest now (" + formatDuration(snap.settings.restSeconds, false) + ")"),
                  zh ? "立即显示多屏渐变遮罩与透明进度圆环" : "Show multi-monitor dim veil and translucent ring now",
                  kIconRest,
                  "rest break now 立即休息 小休 开始休息");

        if (snap.phase == restcue::Phase::Paused) {
            addAction("toggle_pause",
                      zh ? "继续提醒" : "Resume reminder",
                      zh ? ("从剩余 " + clock + " 继续计时") : ("Resume with " + clock + " remaining"),
                      kIconPlay,
                      "resume continue play 继续 恢复");
        } else if (!(forced && snap.phase == restcue::Phase::Resting)) {
            addAction("toggle_pause",
                      zh ? "暂停提醒" : "Pause reminder",
                      zh ? "保留当前剩余时间；暂停休息时会隐藏遮罩" : "Keep remaining time; hides overlay if resting",
                      kIconPause,
                      "pause stop 暂停");
        }

        if (snap.phase == restcue::Phase::Resting && !forced) {
            addAction("skip_rest",
                      zh ? "跳过本次休息" : "Skip this rest",
                      zh ? "结束当前休息并重新开始工作周期" : "End current rest and start a new work cycle",
                      kIconSkip,
                      "skip 跳过 退出休息", false);
        }

        if (!(forced && snap.phase == restcue::Phase::Resting)) {
            addAction("restart_work",
                      zh ? "重新开始专注计时" : "Restart work timer",
                      zh ? ("从现在起重新计时 " + std::to_string(snap.settings.workMinutes) + " 分钟")
                         : ("Start a fresh " + std::to_string(snap.settings.workMinutes) + " min focus session"),
                      kIconRestart,
                      "restart reset 重新计时 重置");
        }

        if (items.empty()) {
            Item empty("empty",
                       zh ? ("没有匹配「" + filter + "」的操作") : ("No action matches \"" + filter + "\""),
                       zh ? "可输入：设置 / 立即休息 / 暂停 / 跳过 / 重新计时" : "Try: settings / rest / pause / skip / restart");
            empty.withIcon(kIconPlugin).invalid();
            items.push_back(std::move(empty));
        }

        return items;
    }

    Effects action(const ActionRequest& a) override {
        trimmer_.touch();
        const bool zh = chinese();
        const std::string target = (a.trigger == "status")
            ? a.action
            : a.item["id"].toString();
        const auto snap = ui_.snapshot();
        const bool forced = snap.settings.forceRest;

        auto notifyAndHide = [&](const std::string& msg) -> Effects {
            if (a.trigger == "status") return {};
            return {winshun::effect::notify(msg), winshun::effect::hide()};
        };

        if (target == "open_settings") {
            ui_.openSettings();
            return a.trigger == "status" ? Effects{} : Effects{winshun::effect::hide()};
        }
        if (target == "rest_now") {
            ui_.restNow();
            return a.trigger == "status" ? Effects{} : Effects{winshun::effect::hide()};
        }
        if (target == "toggle_pause") {
            if (forced && snap.phase == restcue::Phase::Resting) {
                return notifyAndHide(zh ? "强制休息期间不可暂停" : "Cannot pause during forced rest");
            }
            const bool resuming = (snap.phase == restcue::Phase::Paused);
            ui_.togglePause();
            return notifyAndHide(resuming
                ? (zh ? "RestCue 已继续计时" : "RestCue resumed")
                : (zh ? "RestCue 已暂停" : "RestCue paused"));
        }
        if (target == "skip_rest") {
            if (forced) {
                return notifyAndHide(zh ? "已开启强制休息，无法跳过" : "Forced rest is enabled");
            }
            ui_.skipRest();
            return notifyAndHide(zh ? "已跳过本次休息" : "Rest skipped");
        }
        if (target == "restart_work") {
            if (forced && snap.phase == restcue::Phase::Resting) {
                return notifyAndHide(zh ? "强制休息期间不可重置" : "Cannot restart during forced rest");
            }
            ui_.restartWork();
            return notifyAndHide(zh ? "已重新开始专注计时" : "Work timer restarted");
        }
        if (target == "status") {
            if (snap.phase == restcue::Phase::Paused) {
                ui_.togglePause();
                return notifyAndHide(zh ? "RestCue 已继续计时" : "RestCue resumed");
            }
            if (snap.phase == restcue::Phase::Resting) {
                if (forced) {
                    return notifyAndHide(zh ? "强制休息进行中" : "Forced rest is active");
                }
                ui_.skipRest();
                return notifyAndHide(zh ? "已跳过本次休息" : "Rest skipped");
            }
            if (snap.phase == restcue::Phase::Working) {
                ui_.restNow();
                return {winshun::effect::hide()};
            }
            ui_.openSettings();
            return {winshun::effect::hide()};
        }
        return {};
    }

private:
    void pushCardStatus(const restcue::LiveSnapshot& snap) {
        const bool zh = zh_.load(std::memory_order_relaxed);
        const auto rem = snap.liveRemaining(::GetTickCount64());
        std::string text;
        std::string tone = "ok";
        double progress = -1.0;

        switch (snap.phase) {
        case restcue::Phase::Working: {
            const auto mins = std::max<std::uint64_t>(1, (rem + 59999) / 60000);
            text = zh ? ("工作中 · 约 " + std::to_string(mins) + " 分钟后休息")
                      : ("Working · next rest in ~" + std::to_string(mins) + " min");
            tone = "ok";
            break;
        }
        case restcue::Phase::Resting: {
            text = zh ? ("休息中 · 剩余 " + restcue::UiEngine::clockTextUtf8(rem))
                      : ("Resting · " + restcue::UiEngine::clockTextUtf8(rem) + " left");
            tone = "busy";
            if (snap.restDurationMs > 0) {
                const double done = 1.0 - static_cast<double>(rem) / static_cast<double>(snap.restDurationMs);
                progress = std::clamp(done, 0.0, 1.0);
            }
            break;
        }
        case restcue::Phase::Paused:
            text = zh ? ("已暂停 · 剩余 " + restcue::UiEngine::clockTextUtf8(rem))
                      : ("Paused · " + restcue::UiEngine::clockTextUtf8(rem) + " left");
            tone = "idle";
            break;
        default:
            text = zh ? "未启动" : "Stopped";
            tone = "idle";
            break;
        }

        const std::vector<std::pair<std::string, std::string>> buttons = {
            {"open_settings", zh ? "打开设置窗口" : "Settings window"},
            {"rest_now", zh ? "立即休息" : "Rest now"}
        };
        status(text, progress, tone, buttons);
    }

    std::atomic<bool> zh_{true};
    restcue::IdleTrimmer trimmer_;
    restcue::UiEngine ui_;
};

} // namespace

int main() {
    using SetAwareness = BOOL(WINAPI*)(HANDLE);
    auto setAwareness = reinterpret_cast<SetAwareness>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"));
    if (!setAwareness || !setAwareness(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)))) {
        SetProcessDPIAware();
    }
    RestCuePlugin plugin;
    return plugin.serve();
}
