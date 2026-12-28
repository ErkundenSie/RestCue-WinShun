#pragma once

#include "winshun.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace restcue {

struct Settings {
    static constexpr unsigned MinWorkMinutes = 1, MaxWorkMinutes = 1440;
    static constexpr unsigned MinRestSeconds = 1, MaxRestSeconds = 7200;
    static constexpr unsigned MaxRestMinutes = MaxRestSeconds / 60;
    static constexpr unsigned MaxRestSecondsPart = 59;
    static constexpr unsigned MinOpacity = 10, MaxOpacity = 95;

    unsigned workMinutes = 30;
    unsigned restSeconds = 10;
    unsigned opacity = 70;
    bool forceRest = false;

    constexpr bool valid() const {
        return workMinutes >= MinWorkMinutes && workMinutes <= MaxWorkMinutes &&
               restSeconds >= MinRestSeconds && restSeconds <= MaxRestSeconds &&
               opacity >= MinOpacity && opacity <= MaxOpacity;
    }

    constexpr bool operator==(const Settings& other) const {
        return workMinutes == other.workMinutes &&
               restSeconds == other.restSeconds &&
               opacity == other.opacity &&
               forceRest == other.forceRest;
    }

    constexpr bool operator!=(const Settings& other) const {
        return !(*this == other);
    }

    static unsigned readClamped(const winshun::Json& obj, const char* key,
                                unsigned fallback, unsigned lo, unsigned hi) {
        const auto& v = obj[key];
        double d = static_cast<double>(fallback);
        if (v.isNumber()) {
            d = v.toNumber();
        } else if (v.isString()) {
            char* end = nullptr;
            const double parsed = std::strtod(v.toString().c_str(), &end);
            if (end && end != v.toString().c_str()) d = parsed;
        }
        if (!std::isfinite(d)) return fallback;
        const long long rounded = static_cast<long long>(std::llround(d));
        return static_cast<unsigned>(std::clamp<long long>(rounded, lo, hi));
    }

    static Settings fromJson(const winshun::Json& obj) {
        Settings s;
        s.workMinutes = readClamped(obj, "workMinutes", s.workMinutes, MinWorkMinutes, MaxWorkMinutes);
        s.restSeconds = readClamped(obj, "restSeconds", s.restSeconds, MinRestSeconds, MaxRestSeconds);
        s.opacity = readClamped(obj, "opacity", s.opacity, MinOpacity, MaxOpacity);
        if (obj["forceRest"].isBool()) {
            s.forceRest = obj["forceRest"].toBool();
        }
        return s;
    }

    winshun::Json toJson() const {
        return winshun::Json::Object {
            {"workMinutes", static_cast<int>(workMinutes)},
            {"restSeconds", static_cast<int>(restSeconds)},
            {"opacity", static_cast<int>(opacity)},
            {"forceRest", forceRest}
        };
    }
};

} // namespace restcue
