#pragma once

#include <windows.h>
#include <psapi.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

namespace restcue {

// Trims working set after UI/overlay bursts settle (adapted from WinShun's
// plugins-common/IdleTrim.h), with clean stop/join on plugin shutdown.
class IdleTrimmer {
public:
    static constexpr ULONGLONG kIdleMs = 10'000;
    static constexpr std::chrono::seconds kRecheck {10};
    static constexpr SIZE_T kAbove = SIZE_T {4} << 20;

    ~IdleTrimmer() { stop(); }

    void start() {
        std::lock_guard lock(mutex_);
        if (running_) return;
        running_ = true;
        stopping_ = false;
        lastUse_.store(::GetTickCount64(), std::memory_order_relaxed);
        worker_ = std::thread([this] { loop(); });
    }

    void stop() {
        {
            std::lock_guard lock(mutex_);
            if (!running_) return;
            stopping_ = true;
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
        std::lock_guard lock(mutex_);
        running_ = false;
    }

    void touch() {
        lastUse_.store(::GetTickCount64(), std::memory_order_relaxed);
    }

    void setBusy(bool busy) {
        if (busy) {
            busyCount_.fetch_add(1, std::memory_order_relaxed);
        } else {
            const int prev = busyCount_.fetch_sub(1, std::memory_order_relaxed);
            if (prev <= 1) busyCount_.store(0, std::memory_order_relaxed);
        }
        touch();
    }

    void trimNow() {
        ::SetProcessWorkingSetSizeEx(::GetCurrentProcess(),
                                     static_cast<SIZE_T>(-1),
                                     static_cast<SIZE_T>(-1), 0);
    }

private:
    static SIZE_T workingSetBytes() {
        PROCESS_MEMORY_COUNTERS_EX2 counters {};
        counters.cb = sizeof(counters);
        if (!::GetProcessMemoryInfo(::GetCurrentProcess(),
                reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters))) {
            counters = {};
            counters.cb = sizeof(PROCESS_MEMORY_COUNTERS);
            if (!::GetProcessMemoryInfo(::GetCurrentProcess(),
                    reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters))) {
                return SIZE_MAX;
            }
        }
        return (counters.WorkingSetSize > counters.PrivateWorkingSetSize)
            ? counters.WorkingSetSize
            : counters.PrivateWorkingSetSize;
    }

    void loop() {
        SIZE_T floor = 0;
        std::unique_lock lock(mutex_);
        while (!stopping_) {
            cv_.wait_for(lock, kRecheck, [this] { return stopping_; });
            if (stopping_) break;
            if (busyCount_.load(std::memory_order_relaxed) > 0) continue;
            const ULONGLONG now = ::GetTickCount64();
            const ULONGLONG last = lastUse_.load(std::memory_order_relaxed);
            if (now >= last && (now - last) < kIdleMs) continue;
            const SIZE_T current = workingSetBytes();
            if (current != SIZE_MAX && current <= floor + kAbove) continue;
            lock.unlock();
            trimNow();
            const SIZE_T after = workingSetBytes();
            floor = (after == SIZE_MAX) ? 0 : after;
            lock.lock();
        }
    }

    std::mutex mutex_;
    std::condition_variable cv_;
    std::thread worker_;
    bool running_ = false;
    bool stopping_ = false;
    std::atomic<int> busyCount_ {0};
    std::atomic<ULONGLONG> lastUse_ {0};
};

} // namespace restcue
