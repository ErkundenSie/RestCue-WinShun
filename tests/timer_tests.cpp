#include "timer.hpp"
#include <cstdlib>
#include <iostream>

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::cerr << "FAIL at line " << __LINE__ << ": " #expr "\n"; \
        return 1; \
    } \
} while (0)

int main() {
    using namespace restcue;

    Timer t;
    CHECK(t.phase() == Phase::Stopped);
    CHECK(t.remaining(1000) == 0);

    t.start(1000, 60'000, 10'000);
    CHECK(t.phase() == Phase::Working);
    CHECK(t.remaining(1000) == 60'000);
    CHECK(t.remaining(31'000) == 30'000);

    // Delayed tick still gives full rest duration
    t.tick(70'000);
    CHECK(t.phase() == Phase::Resting);
    CHECK(t.remaining(70'000) == 10'000);

    // Pause and resume during rest preserves remaining time
    t.pause(73'000);
    CHECK(t.phase() == Phase::Paused);
    CHECK(t.remaining(90'000) == 7'000);
    t.resume(90'000);
    CHECK(t.phase() == Phase::Resting);
    CHECK(t.remaining(90'000) == 7'000);

    // Skip rest restarts work
    t.skipRest(92'000);
    CHECK(t.phase() == Phase::Working);
    CHECK(t.remaining(92'000) == 60'000);

    // System resume restarts working/resting, leaves paused alone
    t.onSystemResume(120'000);
    CHECK(t.phase() == Phase::Working);
    CHECK(t.remaining(120'000) == 60'000);

    t.pause(130'000);
    t.onSystemResume(200'000);
    CHECK(t.phase() == Phase::Paused);
    CHECK(t.remaining(200'000) == 50'000);

    // RestNow immediately starts rest
    t.restNow(210'000);
    CHECK(t.phase() == Phase::Resting);
    CHECK(t.remaining(210'000) == 10'000);

    // Fade alpha boundaries
    CHECK(fadeAlpha(0, 10'000, 10'000, 70) == 0);
    CHECK(fadeAlpha(2000, 8000, 10'000, 70) == 178);
    CHECK(fadeAlpha(10'000, 0, 10'000, 70) == 0);
    CHECK(fadeAlpha(2000, 8000, 10'000, 100) == 255);

    std::cout << "timer_tests passed\n";
    return 0;
}
