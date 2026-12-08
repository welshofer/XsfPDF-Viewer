#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>
#include "layout.h"
#include "print_plan.h"
namespace scout {
constexpr UINT RenderMessage = WM_APP + 1;
constexpr int TileSize = 512, PreviewSize = 384;
constexpr size_t MiB = 1024 * 1024;
constexpr size_t RenderMemoryLimit = 192 * MiB;
constexpr size_t PixelCacheLimit = 32 * MiB, GpuCacheLimit = 32 * MiB;
constexpr uint32_t SearchMatchCase = 1;
constexpr uint32_t SearchWholeWord = 2;
struct TileKey {
    int page=0, scale=0, x=0, y=0, rotation=0;
    bool operator==(const TileKey&) const = default;
    bool preview() const { return scale<=0; }
};
struct TileHash {
    size_t operator()(const TileKey& k) const {
        size_t h=static_cast<size_t>(k.page);
        for(int n:{k.scale,k.x,k.y,k.rotation})h=(h*16777619)^static_cast<size_t>(n);
        return h;
    }
};
struct TextBox {
    float x0=0,y0=0,x1=0,y1=0;
    uint32_t character=0;
    int target=-1;
};
struct ExternalLink {
    float x0=0,y0=0,x1=0,y1=0;
    std::wstring uri;
};
struct PageAnnotation {
    float x0=0,y0=0,x1=0,y1=0;
    std::wstring author, contents;
};
struct SnapshotRequest {
    int page=0, rotation=0;
    float x0=0, y0=0, x1=0, y1=0; // raw PDF points relative to page origin
    float dpi=216.0f;
};
template<class RectLike>
inline RectLike rotateBox(RectLike b, float rawW, float rawH, int rotation) {
    const int r = normalizeRotation(rotation);
    if (r == 0) return b;
    float nx0 = b.x0, ny0 = b.y0, nx1 = b.x1, ny1 = b.y1;
    if (r == 90) {
        nx0 = rawH - b.y1; ny0 = b.x0;
        nx1 = rawH - b.y0; ny1 = b.x1;
    } else if (r == 180) {
        nx0 = rawW - b.x1; ny0 = rawH - b.y1;
        nx1 = rawW - b.x0; ny1 = rawH - b.y0;
    } else if (r == 270) {
        nx0 = b.y0; ny0 = rawW - b.x1;
        nx1 = b.y1; ny1 = rawW - b.x0;
    }
    b.x0 = std::min(nx0, nx1); b.x1 = std::max(nx0, nx1);
    b.y0 = std::min(ny0, ny1); b.y1 = std::max(ny0, ny1);
    return b;
}
inline TextBox rotateTextBox(TextBox b, float rawW, float rawH, int rotation) {
    return rotateBox(b, rawW, rawH, rotation);
}
inline std::pair<double, double> unrotatePoint(double rx, double ry, float rawW, float rawH, int rotation) {
    const int r = normalizeRotation(rotation);
    if (r == 90) return {ry, rawH - rx};
    if (r == 180) return {rawW - rx, rawH - ry};
    if (r == 270) return {rawW - ry, rx};
    return {rx, ry};
}
inline bool isSafeExternalUrl(const std::wstring& uri) {
    if (uri.size() < 8 || uri.size() > 2048) return false;
    return _wcsnicmp(uri.c_str(), L"https://", 8) == 0 || _wcsnicmp(uri.c_str(), L"http://", 7) == 0;
}
struct OutlineEntry { std::wstring title; int page=-1,depth=0; };
struct DocumentMetadata {
    std::wstring title, author, subject, creator, producer, pdfVersion;
};
struct RenderResult {
    enum class Kind { Opened,Bounds,Tile,Error,Closed,Password,Text,Outline,Search,SearchDone,WorkerFailed,FileChanged,Snapshot,Stats,
        PrintGeometry=0x500,PrintPixels,PrintError } kind=Kind::Error;
    uint64_t document=0, request=0;
    TileKey key;
    int pageCount=0;
    PageSize size;
    int x=0,y=0,width=0,height=0;
    double scale=1,milliseconds=0;
    bool copyAllowed=true;
    bool fullText=true;
    PrintPermission printPermission=PrintPermission::None;
    std::wstring message;
    std::vector<unsigned char> pixels;
    std::vector<TextBox> boxes,links;
    std::vector<ExternalLink> externalLinks;
    std::vector<PageAnnotation> annotations;
    std::vector<OutlineEntry> outline;
    std::vector<std::wstring> snippets;
    DocumentMetadata metadata;
    uint64_t memory=0,peak=0,rendered=0,cancelled=0,parsedBytes=0,listHits=0;
};
std::wstring wide(const std::string&);
std::string utf8(const std::wstring&);
}
