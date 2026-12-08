#pragma once
#include "layout.h"

namespace scout {
inline int swipePageDirection(ViewMode mode, double dx, double dy, double vx, double vy,
                              bool overflowX, bool overflowY, bool pinched) {
    if (pinched) return 0;
    const auto deliberate = [](double distance, double velocity) {
        return std::abs(distance) >= 64 ||
            (std::abs(distance) >= 24 && std::abs(velocity) >= 0.5 && distance * velocity > 0);
    };
    if (std::abs(dx) > std::abs(dy) * 1.25 && !overflowX && deliberate(dx, vx))
        return dx < 0 ? 1 : -1;
    const bool paged = mode == ViewMode::Single || mode == ViewMode::TwoUp;
    if (paged && std::abs(dy) > std::abs(dx) * 1.25 && !overflowY && deliberate(dy, vy))
        return dy < 0 ? 1 : -1;
    return 0;
}
}
