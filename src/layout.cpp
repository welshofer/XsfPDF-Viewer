#include "layout.h"

namespace scout {
void Layout::build(const std::vector<PageSize>& sizes, ViewMode mode, int current,
                   double vw, double vh, double scale, double dpi, bool coverPage) {
    pages.clear();
    width = vw;
    height = vh;
    columns = 1;
    if (sizes.empty()) return;
    const double gap = 20 * dpi, label = 24 * dpi;
    current = std::clamp(current, 0, static_cast<int>(sizes.size()) - 1);
    if (mode == ViewMode::Single || mode == ViewMode::TwoUp) {
        const auto [first, last] = mode == ViewMode::TwoUp
            ? twoUpSpread(current, static_cast<int>(sizes.size()), coverPage)
            : std::pair<int, int>{current, std::min(current + 1, static_cast<int>(sizes.size()))};
        double total = gap, tallest = 0;
        for (int p = first; p < last; ++p) {
            total += sizes[p].width * scale + gap;
            tallest = std::max(tallest, sizes[p].height * scale);
        }
        width = std::max(vw, total);
        height = std::max(vh, tallest + gap * 2);
        double x = (width - total) / 2 + gap;
        for (int p = first; p < last; ++p) {
            pages.push_back({p, x, (height - sizes[p].height * scale) / 2,
                             sizes[p].width * scale, sizes[p].height * scale});
            x += sizes[p].width * scale + gap;
        }
        columns = last - first;
    } else if (mode == ViewMode::Scroll) {
        for (const auto& s : sizes) width = std::max(width, s.width * scale + gap * 2);
        double y = gap;
        pages.reserve(sizes.size());
        for (int p = 0; p < static_cast<int>(sizes.size()); ++p) {
            const double w = sizes[p].width * scale, h = sizes[p].height * scale;
            pages.push_back({p, (width - w) / 2, y, w, h});
            y += h + gap;
        }
        height = std::max(vh, y);
    } else {
        const double cellW = std::clamp(180 * scale / (96.0 / 72.0), 92 * dpi, 440 * dpi);
        const double maxThumbnailHeight = cellW * 1.42;
        columns = std::max(1, static_cast<int>((vw - gap) / (cellW + gap)));
        const double rowWidth = columns * (cellW + gap) + gap;
        width = std::max(vw, rowWidth);
        const double left = (width - rowWidth) / 2 + gap;
        pages.reserve(sizes.size());
        double y = gap;
        for (int first = 0; first < static_cast<int>(sizes.size()); first += columns) {
            const int last = std::min(first + columns, static_cast<int>(sizes.size()));
            double rowHeight = 0;
            for (int p = first; p < last; ++p) {
                const double s = std::min(cellW / sizes[p].width, maxThumbnailHeight / sizes[p].height);
                const double w = sizes[p].width * s, h = sizes[p].height * s;
                pages.push_back({p, left + (p - first) * (cellW + gap) + (cellW - w) / 2, y, w, h});
                rowHeight = std::max(rowHeight, h);
            }
            y += rowHeight + label + gap;
        }
        height = std::max(vh, y);
    }
}

std::vector<PageRect> Layout::visible(double x, double y, double w, double h, double margin) const {
    std::vector<PageRect> found;
    if (pages.size() <= 2) {
        for (const auto& p : pages)
            if (p.bottom() >= y - margin && p.y <= y + h + margin &&
                p.right() >= x - margin && p.x <= x + w + margin) found.push_back(p);
        return found;
    }
    // Rows have increasing tops. A lower_bound plus one preceding row also
    // covers mixed-aspect grid cells, whose bottoms are not monotonically sorted.
    auto end = std::upper_bound(pages.begin(), pages.end(), y + h + margin,
        [](double value, const PageRect& page) { return value < page.y; });
    auto start = std::lower_bound(pages.begin(), end, y - margin,
        [](const PageRect& page, double value) { return page.y < value; });
    if (start != pages.begin()) {
        const auto back = std::min<std::ptrdiff_t>(start - pages.begin(), std::max(1, columns));
        start -= back;
        while (start != pages.begin() && (start - 1)->y == start->y) --start;
    }
    for (auto it = start; it != end; ++it)
        if (it->bottom() >= y - margin && it->right() >= x - margin && it->x <= x + w + margin)
            found.push_back(*it);
    return found;
}

const PageRect* Layout::find(int page) const {
    auto it = std::lower_bound(pages.begin(), pages.end(), page,
        [](const PageRect& r, int value) { return r.page < value; });
    return it != pages.end() && it->page == page ? &*it : nullptr;
}
}
