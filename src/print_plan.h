#pragma once
#include "layout.h"
#include <cstdint>
#include <stdexcept>

namespace scout {
enum class PrintPermission : uint8_t { None, Reduced, Full };
enum class PrintSizing { Actual, Fit };
enum class PrintOperation { Measure, Draw, Release };
constexpr int ReducedPrintDpi = 150;
constexpr int MaxPrintBandBytes = 1024 * 1024;
constexpr int MaxPrintRanges = 64;

struct PrintRange { uint32_t first, last; }; // inclusive, as returned by PrintDlgEx
inline std::vector<PrintRange> printRanges(std::vector<PrintRange> ranges, int count) {
    if (ranges.empty() || ranges.size() > MaxPrintRanges || count < 1 || count > 200000)
        throw std::runtime_error("Select a current page or valid page ranges.");
    for (auto r : ranges)
        if (!r.first || r.first > r.last || r.last > static_cast<uint32_t>(count))
            throw std::runtime_error("The print range is outside this document or reversed.");
    std::sort(ranges.begin(), ranges.end(), [](auto a, auto b) { return a.first < b.first; });
    std::vector<PrintRange> result;
    for (auto r : ranges) {
        if (!result.empty() && r.first <= result.back().last + 1)
            result.back().last = std::max(result.back().last, r.last);
        else result.push_back(r);
    }
    return result;
}

struct PrinterMetrics {
    int dpiX, dpiY, width, height, paperWidth, paperHeight, left, top;
};
struct PrintBand {
    double scaleX=1, scaleY=1, offsetX=0, offsetY=0;
    int page=0, rotate=0, y=0, width=0, height=0, rasterHeight=0;
};
inline bool validPrintBandSize(int width, int height) {
    return width > 0 && height > 0 && height <= 256 && uint64_t(width)*height*4 <= MaxPrintBandBytes;
}
inline bool validPrintBand(const PrintBand& b, PrintPermission permission) {
    const double limit = permission == PrintPermission::Reduced ? ReducedPrintDpi / 72.0 : 1e7;
    return permission != PrintPermission::None && b.page >= 0 && b.page < 200000 &&
        (b.rotate >= 0 && b.rotate <= 3) && b.y >= 0 && b.rasterHeight <= 1000000 &&
        int64_t(b.y) + b.height <= b.rasterHeight && validPrintBandSize(b.width, b.height) &&
        b.scaleX > 0 && b.scaleX <= limit && b.scaleY > 0 && b.scaleY <= limit &&
        std::abs(b.offsetX) <= 1e7 && std::abs(b.offsetY) <= 1e7;
}

inline std::vector<uint32_t> expandPrintPages(const std::vector<PrintRange>& ranges, uint32_t copies = 1, bool collate = false) {
    if (copies < 1 || copies > 999) throw std::runtime_error("Select between 1 and 999 copies.");
    std::vector<uint32_t> base;
    for (auto range : ranges)
        for (uint32_t page = range.first; page <= range.last; ++page)
            base.push_back(page);
    if (base.empty()) throw std::runtime_error("Select a current page or valid page ranges.");
    std::vector<uint32_t> sequence;
    sequence.reserve(base.size() * copies);
    if (collate) {
        for (uint32_t c = 0; c < copies; ++c)
            sequence.insert(sequence.end(), base.begin(), base.end());
    } else {
        for (uint32_t page : base)
            for (uint32_t c = 0; c < copies; ++c)
                sequence.push_back(page);
    }
    return sequence;
}

struct PrintPagePlan {
    PrintBand band;
    int rows, deviceHeight;
    int deviceY(int row) const {
        // Shared rounded edges, including the last band, avoid gaps in reduced-quality output.
        return static_cast<int>((int64_t(row)*deviceHeight + band.rasterHeight/2) / band.rasterHeight);
    }
};
inline PrintPagePlan planPrintedPage(PageSize page, int number, const PrinterMetrics& d,
                                    PrintSizing sizing, PrintPermission permission, int viewRotation = 0) {
    if (permission == PrintPermission::None) throw std::runtime_error("Printing is not permitted by this PDF.");
    if (!page.known || !(page.width > 0 && page.width <= 1000000 && page.height > 0 && page.height <= 1000000))
        throw std::runtime_error("Invalid PDF page geometry for printing.");
    if (d.dpiX < 1 || d.dpiX > 19200 || d.dpiY < 1 || d.dpiY > 19200 || d.left < 0 || d.top < 0 ||
        d.width < 1 || d.height < 1 || d.paperWidth > 1000000 || d.paperHeight > 1000000 ||
        int64_t(d.left)+d.width > d.paperWidth || int64_t(d.top)+d.height > d.paperHeight)
        throw std::runtime_error("The printer did not provide usable paper size, resolution and printable margins.");

    PrintBand b;
    b.page = number;
    const int baseTurns = (normalizeRotation(viewRotation) / 90) & 3;
    const double effW = (baseTurns & 1) ? page.height : page.width;
    const double effH = (baseTurns & 1) ? page.width : page.height;
    const int64_t paperX=int64_t(d.paperWidth)*d.dpiY, paperY=int64_t(d.paperHeight)*d.dpiX;
    const bool autoRotate = (effW>effH && paperX<paperY) || (effW<effH && paperX>paperY);
    b.rotate = (baseTurns + (autoRotate ? 1 : 0)) & 3;
    const double w = (b.rotate & 1) ? page.height : page.width, h = (b.rotate & 1) ? page.width : page.height;
    const bool fit = sizing == PrintSizing::Fit;
    const double zoom = fit ? std::min(d.width*72.0/(w*d.dpiX), d.height*72.0/(h*d.dpiY)) : 1;
    const auto samples = [&](int dots, int dpi) {
        if (permission == PrintPermission::Full) return dots;
        // Cap both samples per printed inch and samples per original PDF inch (even when enlarging).
        const double ratio = std::min(1.0, ReducedPrintDpi / (dpi*std::max(1.0, zoom)));
        const int n=static_cast<int>(std::floor(dots*ratio));
        if (!n) throw std::runtime_error("The selected print size cannot be represented within this PDF's resolution limit.");
        return n;
    };
    b.width = samples(d.width, d.dpiX);
    b.rasterHeight = samples(d.height, d.dpiY);
    const double rx = double(b.width)/d.width, ry = double(b.rasterHeight)/d.height;
    b.scaleX = zoom*d.dpiX/72*rx;
    b.scaleY = zoom*d.dpiY/72*ry;
    if (permission==PrintPermission::Reduced) {
        // Avoid passing the exact DPI ceiling rounded one ULP high over IPC.
        b.scaleX=std::min(b.scaleX,ReducedPrintDpi/72.0);
        b.scaleY=std::min(b.scaleY,ReducedPrintDpi/72.0);
    }
    // Printer DC (0,0) is the printable origin, not the physical paper corner.
    b.offsetX = ((fit ? d.width : d.paperWidth)/2.0 - (fit ? 0 : d.left))*rx - w*b.scaleX/2;
    b.offsetY = ((fit ? d.height : d.paperHeight)/2.0 - (fit ? 0 : d.top))*ry - h*b.scaleY/2;
    int rows = std::min(256, MaxPrintBandBytes / (4*b.width));
    b.height = std::min(rows, b.rasterHeight);
    if (!validPrintBand(b, permission) || w*b.scaleX > 1e7 || h*b.scaleY > 1e7)
        throw std::runtime_error("This page exceeds the supported print dimensions. Try fit or a different printer resolution.");
    return {b, rows, d.height};
}
}
