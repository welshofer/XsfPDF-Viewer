#pragma once
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace scout {
enum class ViewMode { Single, Scroll, TwoUp, Grid };
struct PageSize {
    float width = 612, height = 792;
    bool known = false;
};
inline int normalizeRotation(int degrees) {
    int r = ((degrees % 360) + 360) % 360;
    return ((r + 45) / 90 * 90) % 360;
}
inline PageSize rotatedSize(PageSize size, int rotation) {
    const int r = normalizeRotation(rotation);
    if (r == 90 || r == 270) return {size.height, size.width, size.known};
    return size;
}
inline std::pair<int, int> twoUpSpread(int current, int count, bool coverPage) {
    if (count <= 0) return {0, 0};
    current = std::clamp(current, 0, count - 1);
    if (coverPage) {
        if (current == 0) return {0, 1};
        const int first = ((current - 1) / 2) * 2 + 1;
        return {first, std::min(first + 2, count)};
    }
    const int first = current / 2 * 2;
    return {first, std::min(first + 2, count)};
}
struct PageRect {
    int page = 0;
    double x = 0, y = 0, width = 0, height = 0;
    double right() const { return x + width; }
    double bottom() const { return y + height; }
};
struct Layout {
    std::vector<PageRect> pages;
    double width = 0, height = 0;
    int columns = 1;
    void build(const std::vector<PageSize>& sizes, ViewMode mode, int current,
               double viewportWidth, double viewportHeight, double scale, double dpi,
               bool coverPage = false);
    std::vector<PageRect> visible(double x, double y, double width, double height,
                                  double margin = 0) const;
    const PageRect* find(int page) const;
};
}
