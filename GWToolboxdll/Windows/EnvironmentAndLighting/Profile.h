#pragma once

#include <chrono>
#include <utility>

namespace EnvironmentAndLighting::Profile {
    using Clock = std::chrono::steady_clock;

    struct Counter {
        unsigned calls = 0;
        unsigned samples = 0;
        Clock::duration elapsed{};

        double MeanUs() const { return samples ? std::chrono::duration<double, std::micro>(elapsed).count() / samples : 0.; }
    };

    struct Timings {
        Counter state, refresh, bounds;
        unsigned frames = 0;
    };

    inline bool enabled = false;
    inline Timings current, last;

    inline void BeginFrame(const bool profiling)
    {
        static Clock::time_point start;
        if (enabled != profiling) {
            enabled = profiling;
            current = last = {};
            start = Clock::now();
        }
        if (!enabled) return;
        const auto now = Clock::now();
        if (now - start >= std::chrono::seconds(1)) {
            last = std::exchange(current, {});
            start = now;
        }
        ++current.frames;
    }

    struct Sample {
        Counter& counter;
        Clock::time_point start{};

        explicit Sample(Counter& target, const unsigned interval = 1) : counter(target)
        {
            if (enabled && counter.calls++ % interval == 0) start = Clock::now();
        }

        ~Sample()
        {
            if (start == Clock::time_point{}) return;
            counter.elapsed += Clock::now() - start;
            ++counter.samples;
        }
    };
}
