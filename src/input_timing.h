#pragma once
#include <algorithm>
#include <chrono>
#include <optional>
#include <vector>

namespace scout {
class InputTiming {
public:
    using Clock = std::chrono::steady_clock;
    struct Summary { size_t count = 0, cached = 0; double p95 = 0, max = 0; };

    void begin(Clock::time_point now) {
        if (!start_) { start_ = now; cached_ = true; }
    }
    void finishAttempt(Clock::time_point now, bool submitted, bool nativeAlreadyCached) {
        if (!start_) return;
        cached_ &= nativeAlreadyCached;
        if (!submitted) return; // A busy swap chain hasn't consumed the pending input.
        Sample sample{std::chrono::duration<double, std::milli>(now - *start_).count(), cached_};
        if (samples_.size() < Limit) samples_.push_back(sample);
        else { samples_[next_] = sample; next_ = (next_ + 1) % Limit; }
        start_.reset();
    }
    void abandon() { start_.reset(); }
    void reset() { abandon(); samples_.clear(); next_ = 0; }
    Summary summary() const {
        Summary s;
        std::vector<double> sorted;
        for (auto sample : samples_) { sorted.push_back(sample.ms); s.cached += sample.cached; }
        if (!sorted.empty()) {
            std::sort(sorted.begin(), sorted.end());
            s.count = sorted.size(); s.p95 = sorted[(95 * s.count + 99) / 100 - 1]; s.max = sorted.back();
        }
        return s;
    }
private:
    struct Sample { double ms; bool cached; };
    static constexpr size_t Limit = 2048;
    std::vector<Sample> samples_;
    std::optional<Clock::time_point> start_;
    size_t next_ = 0;
    bool cached_ = true;
};
}
