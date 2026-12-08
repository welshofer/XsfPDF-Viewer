#pragma once
#include "render_types.h"

namespace scout {
struct PageRenderPlan {
    PageRect frame;
    int scale = 0;
    size_t bytes = 0;
    std::vector<TileKey> tiles;
};

inline size_t tilePixelBytes(const TileKey& key, const PageSize& size) {
    const float scale = static_cast<float>(key.preview()
        ? static_cast<double>(key.scale < 0 ? std::clamp(-key.scale, 32, PreviewSize) : PreviewSize) /
            std::max(size.width, size.height)
        : key.scale / 1024.0);
    const int width = static_cast<int>(std::ceil(size.width * scale));
    const int height = static_cast<int>(std::ceil(size.height * scale));
    if (key.preview()) return static_cast<size_t>(width) * height * 4;
    const int left = std::max(0, key.x - 1), top = std::max(0, key.y - 1);
    const int right = std::min(width, key.x + TileSize + 1);
    const int bottom = std::min(height, key.y + TileSize + 1);
    return static_cast<size_t>(std::max(0, right - left)) * std::max(0, bottom - top) * 4;
}

inline PageRenderPlan planPagePixels(const PageRect& page, const PageSize& size,
                                    double scrollX, double scrollY, int viewportWidth, int viewportHeight,
                                    int rotation = 0) {
    PageRenderPlan plan;
    const int rot = normalizeRotation(rotation);
    // The final raster has at least one pixel per displayed pixel. Snap its
    // origin so Direct2D does not filter an otherwise 1:1 tile at a half pixel.
    plan.scale = std::max(1, static_cast<int>(std::ceil(page.width / size.width * 1024 - 1e-8)));
    const double scale = plan.scale / 1024.0;
    plan.frame = {page.page, std::round(page.x - scrollX), std::round(page.y - scrollY),
                  size.width * scale, size.height * scale};
    if (!size.known) return plan;
    const double left = std::max(0.0, -plan.frame.x), top = std::max(0.0, -plan.frame.y);
    const double right = std::min(plan.frame.width, viewportWidth - plan.frame.x);
    const double bottom = std::min(plan.frame.height, viewportHeight - plan.frame.y);
    if (right <= left || bottom <= top) return plan;
    const int x0 = static_cast<int>(std::floor(left / TileSize)) * TileSize;
    const int y0 = static_cast<int>(std::floor(top / TileSize)) * TileSize;
    for (int y = y0; y < bottom; y += TileSize)
        for (int x = x0; x < right; x += TileSize) {
            const TileKey key{page.page, plan.scale, x, y, rot};
            plan.tiles.push_back(key);
            plan.bytes += tilePixelBytes(key, size);
        }
    return plan;
}
}
