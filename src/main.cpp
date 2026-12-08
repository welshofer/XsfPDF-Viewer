#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <psapi.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include "browser.h"
#include "renderer.h"

using Microsoft::WRL::ComPtr;
using namespace scout;
namespace fs = std::filesystem;
namespace {
enum Command {
    OpenPdf = 100, OpenFolder, ParentFolder, RefreshFolder, GoFolder,
    Single = 110, Scroll, TwoUp, Grid,
    ZoomOut = 120, ZoomIn, FitPage, FitWidth, ActualSize,
    Previous = 130, Next, PageInput, GoPage, ToggleSidebar, ClosePdf,
    ViewControl = 200, TreeControl, FilesControl, FolderInput
};
constexpr UINT DiagnosticsMessage = WM_APP + 30;
constexpr int ScrollRange = 1000000000;
constexpr double BaseScale = 96.0 / 72.0;
const wchar_t* modeName(ViewMode mode) {
    switch (mode) {
    case ViewMode::Single: return L"Single";
    case ViewMode::Scroll: return L"Scroll";
    case ViewMode::TwoUp: return L"Two-up";
    default: return L"Grid";
    }
}
struct CacheItem {
    RenderResult tile;
    ComPtr<ID2D1Bitmap> bitmap;
    uint64_t used = 0;
};
struct TreeNode {
    uint64_t id;
    HTREEITEM item;
    std::wstring path;
    bool loaded = false, loading = false;
    uint64_t revision = 0;
};
struct App {
    HWND window = nullptr, view = nullptr, tree = nullptr, files = nullptr;
    HWND folderEdit = nullptr, pageEdit = nullptr, pageLabel = nullptr;
    HWND folderLabel = nullptr, filesLabel = nullptr, status = nullptr, zoomLabel = nullptr;
    std::unordered_map<int, HWND> controls;
    std::unique_ptr<Renderer> renderer;
    std::unique_ptr<BrowserWorker> browser;
    ComPtr<ID2D1Factory> factory;
    ComPtr<IDWriteFactory> writeFactory;
    ComPtr<IDWriteTextFormat> textFormat, titleFormat;
    ComPtr<ID2D1HwndRenderTarget> target;
    ComPtr<ID2D1SolidColorBrush> brush;
    HFONT font = nullptr;
    std::vector<PageSize> sizes;
    std::unordered_map<uint64_t, TreeNode> nodes;
    std::vector<FileEntry> fileEntries;
    std::unordered_map<TileKey, CacheItem, TileHash> cache;
    std::unordered_set<int> failedPages;
    std::vector<TileKey> desired;
    Layout layout;
    ViewMode mode = ViewMode::Single;
    enum class Fit { None, Page, Width } fit = Fit::Page;
    uint64_t generation = 0, selectedNode = 0, selection = 0, nextNode = 0, clock = 0;
    uint64_t frames = 0, bitmapDraws = 0, acceptedTiles = 0, staleTiles = 0;
    size_t cacheBytes = 0, gpuBytes = 0;
    double dpi = 1, zoom = 1, scale = BaseScale, offsetX = 0, offsetY = 0;
    double openMilliseconds = 0, firstPaintMilliseconds = 0;
    int currentPage = 0, sideWidth = 292, pendingFile = -1;
    int viewWidth = 1, viewHeight = 1;
    bool sidebar = true, loading = false, panning = false, draggingSplit = false, closing = false;
    bool firstPaint = false;
    POINT panPoint{};
    double panX = 0, panY = 0;
    std::wstring path, folder, error, browseError, diagnosticsPath;
    std::chrono::steady_clock::time_point openedAt;

    HWND control(int id, const wchar_t* kind, const wchar_t* text, DWORD style = 0, DWORD ex = 0) {
        HWND h = CreateWindowExW(ex, kind, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style,
                                0, 0, 10, 10, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                GetModuleHandleW(nullptr), nullptr);
        if (!h) throw std::runtime_error("Could not create a native control.");
        if (id) controls[id] = h;
        return h;
    }
    HWND button(int id, const wchar_t* text, DWORD style = BS_PUSHBUTTON) {
        return control(id, WC_BUTTONW, text, style);
    }
    void initialize();
    void arrange();
    void setFonts();
    void statusText();
    void updateScrollbars();
    void rebuild(bool preserve = true);
    void schedule();
    void paint();
    void discardTarget();
    void cacheTile(RenderResult result);
    void clearCache();
    void drainRenderer();
    void drainBrowser();
    void openFile(const std::wstring& filename);
    void closeFile();
    void chooseFile();
    void chooseFolder();
    void setFolder(const std::wstring& name);
    uint64_t addNode(HTREEITEM parent, const std::wstring& label, const std::wstring& name);
    void requestFolder(uint64_t id, bool select);
    void refreshFolder();
    void command(int id);
    void changeMode(ViewMode value);
    void navigate(int page);
    void scrollTo(double x, double y);
    void scrollBar(bool horizontal, WPARAM value);
    void setZoom(double value, POINT* anchor = nullptr);
    bool key(MSG& msg);
    LRESULT notify(NMHDR* header);
    void diagnostics();
    void shutdown();
};

LRESULT CALLBACK ViewProc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK MainProc(HWND, UINT, WPARAM, LPARAM);
std::wstring textOf(HWND h) {
    const int n = GetWindowTextLengthW(h);
    std::wstring s(n + 1, 0);
    GetWindowTextW(h, s.data(), n + 1);
    s.resize(n);
    return s;
}
void App::initialize() {
    dpi = GetDpiForWindow(window) / 96.0;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf())) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(writeFactory.GetAddressOf()))))
        throw std::runtime_error("Direct2D / DirectWrite initialization failed.");
    button(OpenPdf, L"Open PDF...");
    button(OpenFolder, L"Folder...");
    button(ParentFolder, L"Up");
    button(RefreshFolder, L"Refresh");
    button(Single, L"Single", BS_AUTORADIOBUTTON | BS_PUSHLIKE | WS_GROUP);
    button(Scroll, L"Scroll", BS_AUTORADIOBUTTON | BS_PUSHLIKE);
    button(TwoUp, L"Two-up", BS_AUTORADIOBUTTON | BS_PUSHLIKE);
    button(Grid, L"Grid", BS_AUTORADIOBUTTON | BS_PUSHLIKE);
    button(ToggleSidebar, L"Folders");
    button(ClosePdf, L"Close PDF");
    button(Previous, L"<");
    pageEdit = control(PageInput, WC_EDITW, L"1", ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE);
    SendMessageW(pageEdit, EM_SETLIMITTEXT, 6, 0);
    pageLabel = control(0, WC_STATICW, L"/ 0", SS_CENTERIMAGE);
    button(Next, L">");
    button(ZoomOut, L"-");
    zoomLabel = control(0, WC_STATICW, L"100%", SS_CENTERIMAGE | SS_CENTER);
    button(ZoomIn, L"+");
    button(ActualSize, L"100%");
    button(FitPage, L"Fit page");
    button(FitWidth, L"Fit width");
    folderEdit = control(FolderInput, WC_EDITW, L"", ES_AUTOHSCROLL, WS_EX_CLIENTEDGE);
    folderLabel = control(0, WC_STATICW, L"FOLDERS", SS_CENTERIMAGE);
    filesLabel = control(0, WC_STATICW, L"PDF FILES", SS_CENTERIMAGE);
    tree = control(TreeControl, WC_TREEVIEWW, L"Folders",
                   TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT | TVS_SHOWSELALWAYS, WS_EX_CLIENTEDGE);
    files = control(FilesControl, WC_LISTVIEWW, L"PDF files",
                    LVS_REPORT | LVS_OWNERDATA | LVS_SINGLESEL | LVS_SHOWSELALWAYS, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(files, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    LVCOLUMNW column{};
    column.mask = LVCF_TEXT | LVCF_WIDTH;
    column.pszText = const_cast<wchar_t*>(L"Name"); column.cx = 206;
    ListView_InsertColumn(files, 0, &column);
    column.pszText = const_cast<wchar_t*>(L"Size"); column.cx = 64;
    ListView_InsertColumn(files, 1, &column);
    status = control(0, WC_STATICW, L"Open a PDF or choose a folder.", SS_CENTERIMAGE);
    view = CreateWindowExW(0, L"XsfPDF.View", L"PDF document", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                          WS_VSCROLL | WS_HSCROLL, 0, 0, 10, 10, window,
                          reinterpret_cast<HMENU>(ViewControl), GetModuleHandleW(nullptr), this);
    if (!view) throw std::runtime_error("Could not create the PDF canvas.");
    renderer = std::make_unique<Renderer>([w = window] { PostMessageW(w, RenderMessage, 0, 0); });
    browser = std::make_unique<BrowserWorker>(window);
    setFonts();
    CheckRadioButton(window, Single, Grid, Single);
    DragAcceptFiles(window, TRUE);
    const wchar_t* tipText[][2] = {
        {L"Open PDF", L"Ctrl+O: open a PDF without importing it"},
        {L"Folder", L"Ctrl+Shift+O: browse a folder"},
        {L"Single", L"Ctrl+1: single page"},
        {L"Scroll", L"Ctrl+2: continuous scroll"},
        {L"Two-up", L"Ctrl+3: facing pages (1-2, 3-4, ...)"},
        {L"Grid", L"Ctrl+4: page grid; double-click a page to read"},
        {L"Fit page", L"F: fit the current page or pair"},
        {L"Fit width", L"W: fit the current page or pair to the width"}
    };
    const int tipIds[] = {OpenPdf, OpenFolder, Single, Scroll, TwoUp, Grid, FitPage, FitWidth};
    HWND tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP,
                                CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                window, nullptr, GetModuleHandleW(nullptr), nullptr);
    for (size_t i = 0; i < std::size(tipIds); ++i) {
        TOOLINFOW info{sizeof(info)};
        info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        info.hwnd = window; info.uId = reinterpret_cast<UINT_PTR>(controls[tipIds[i]]);
        info.lpszText = const_cast<wchar_t*>(tipText[i][1]);
        SendMessageW(tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
    }
    wchar_t drives[512]{};
    const DWORD count = GetLogicalDriveStringsW(static_cast<DWORD>(std::size(drives)), drives);
    if (count && count < std::size(drives))
        for (const wchar_t* drive = drives; *drive; drive += wcslen(drive) + 1) addNode(TVI_ROOT, drive, drive);
    arrange();
}
void App::setFonts() {
    const HFONT old = font;
    font = CreateFontW(-static_cast<int>(15 * dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                      DEFAULT_PITCH, L"Segoe UI");
    EnumChildWindows(window, [](HWND h, LPARAM f) -> BOOL {
        SendMessageW(h, WM_SETFONT, f, TRUE); return TRUE;
    }, reinterpret_cast<LPARAM>(font));
    if (old) DeleteObject(old);
    textFormat.Reset(); titleFormat.Reset();
    HRESULT hr = writeFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, static_cast<float>(15 * dpi), L"en-us", &textFormat);
    if (SUCCEEDED(hr)) hr = writeFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, static_cast<float>(26 * dpi), L"en-us", &titleFormat);
    if (FAILED(hr)) throw std::runtime_error("Could not create document canvas fonts.");
    textFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
}
void App::arrange() {
    RECT client{}; GetClientRect(window, &client);
    const int w = client.right, h = client.bottom;
    const auto px = [&](double n) { return static_cast<int>(std::round(n * dpi)); };
    const int sw = sidebar ? std::min(px(sideWidth), w / 2) : 0;
    const int statusH = px(28), top = px(86), padding = px(8), bh = px(30);
    auto place = [&](HWND item, int x, int y, int width, int height) {
        MoveWindow(item, x, y, std::max(1, width), std::max(1, height), TRUE);
    };
    int x = padding;
    for (const auto pair : {std::pair{OpenPdf, 98}, {OpenFolder, 82}, {ParentFolder, 44}, {RefreshFolder, 74}}) {
        place(controls[pair.first], x, px(7), px(pair.second), bh);
        x += px(pair.second + 6);
    }
    x += px(12);
    for (const auto pair : {std::pair{Single, 70}, {Scroll, 70}, {TwoUp, 76}, {Grid, 62}}) {
        place(controls[pair.first], x, px(7), px(pair.second), bh);
        x += px(pair.second + 3);
    }
    place(controls[ToggleSidebar], x + px(16), px(7), px(76), bh);
    place(controls[ClosePdf], x + px(98), px(7), px(90), bh);
    place(folderEdit, padding, px(48), sw - padding * 2, bh);
    ShowWindow(folderEdit, sidebar ? SW_SHOW : SW_HIDE);
    x = sw + px(10);
    for (const auto pair : {std::pair{Previous, 34}, {PageInput, 56}}) {
        place(controls[pair.first], x, px(48), px(pair.second), bh); x += px(pair.second + 4);
    }
    place(pageLabel, x, px(48), px(64), bh); x += px(68);
    place(controls[Next], x, px(48), px(34), bh); x += px(48);
    place(controls[ZoomOut], x, px(48), px(34), bh); x += px(38);
    place(zoomLabel, x, px(48), px(60), bh); x += px(64);
    place(controls[ZoomIn], x, px(48), px(34), bh); x += px(42);
    for (const auto pair : {std::pair{ActualSize, 58}, {FitPage, 76}, {FitWidth, 80}}) {
        place(controls[pair.first], x, px(48), px(pair.second), bh); x += px(pair.second + 4);
    }
    const int treeH = std::max(px(90), static_cast<int>((h - top - statusH) * 0.37));
    place(folderLabel, padding, top, sw - padding * 2, px(24));
    place(tree, padding, top + px(25), sw - padding * 2, treeH);
    place(filesLabel, padding, top + px(30) + treeH, sw - padding * 2, px(24));
    const int listY = top + treeH + px(55);
    place(files, padding, listY, sw - padding * 2, h - listY - statusH - px(5));
    for (HWND child : {tree, files, folderLabel, filesLabel}) ShowWindow(child, sidebar ? SW_SHOW : SW_HIDE);
    ListView_SetColumnWidth(files, 0, std::max(px(70), sw - px(94)));
    ListView_SetColumnWidth(files, 1, px(64));
    place(status, px(10), h - statusH, w - px(20), statusH);
    place(view, sw + px(2), top, w - sw - px(2), h - top - statusH);
    RECT area{}; GetClientRect(view, &area);
    viewWidth = std::max(1L, area.right); viewHeight = std::max(1L, area.bottom);
    if (target && FAILED(target->Resize(D2D1::SizeU(viewWidth, viewHeight)))) discardTarget();
    rebuild();
}
void App::statusText() {
    SetWindowTextW(pageLabel, (L"/ " + std::to_wstring(sizes.size())).c_str());
    if (GetFocus() != pageEdit) SetWindowTextW(pageEdit, std::to_wstring(currentPage + 1).c_str());
    SetWindowTextW(zoomLabel, (std::to_wstring(static_cast<int>(std::round(zoom * 100))) + L"%").c_str());
    std::wstring message;
    if (!error.empty()) message = L"PDF error: " + error;
    else if (loading) message = L"Opening " + path + L"...";
    else if (!sizes.empty()) {
        message = std::wstring(modeName(mode)) + L"  |  Page " + std::to_wstring(currentPage + 1) +
            L" of " + std::to_wstring(sizes.size()) + L"  |  " +
            std::to_wstring(static_cast<int>(std::round(zoom * 100))) +
            L"%  |  Cache " + std::to_wstring(cacheBytes / MiB) + L" MB  |  " + fs::path(path).filename().wstring();
    } else message = L"Choose a folder and click a PDF.  Ctrl+O opens a file.  F1 shows shortcuts.";
    if (!browseError.empty()) message += L"  |  Folder: " + browseError;
    SetWindowTextW(status, message.c_str());
    const bool loaded = !sizes.empty();
    for (int id : {Previous, Next, PageInput, ZoomIn, ZoomOut, FitPage, FitWidth, ActualSize})
        EnableWindow(controls[id], loaded);
}
void App::updateScrollbars() {
    auto update = [&](int bar, double extent, int viewport, double offset) {
        const double total = std::max(extent, static_cast<double>(viewport));
        SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS | SIF_DISABLENOSCROLL};
        info.nMin = 0; info.nMax = ScrollRange;
        info.nPage = static_cast<UINT>(std::clamp(viewport / total * (ScrollRange + 1.0), 1.0, ScrollRange + 1.0));
        info.nPos = static_cast<int>(offset / total * ScrollRange);
        SetScrollInfo(view, bar, &info, TRUE);
    };
    update(SB_HORZ, layout.width, viewWidth, offsetX);
    update(SB_VERT, layout.height, viewHeight, offsetY);
}
void App::rebuild(bool preserve) {
    const PageRect* previousRect = layout.find(currentPage);
    double relativeY = 0, relativeX = 0;
    if (preserve && previousRect) {
        relativeY = (offsetY + viewHeight / 2.0 - previousRect->y) / previousRect->height;
        relativeX = (offsetX + viewWidth / 2.0 - previousRect->x) / previousRect->width;
    }
    if (!sizes.empty() && mode != ViewMode::Grid && fit != Fit::None) {
        currentPage = std::clamp(currentPage, 0, static_cast<int>(sizes.size()) - 1);
        const int first = mode == ViewMode::TwoUp ? currentPage / 2 * 2 : currentPage;
        double width = sizes[first].width, height = sizes[first].height;
        const bool pair = mode == ViewMode::TwoUp && first + 1 < static_cast<int>(sizes.size());
        if (pair) { width += sizes[first + 1].width; height = std::max<double>(height, sizes[first + 1].height); }
        const double sx = (viewWidth - (pair ? 60 : 40) * dpi) / width;
        const double sy = (viewHeight - 40 * dpi) / height;
        zoom = std::clamp((fit == Fit::Page ? std::min(sx, sy) : sx) / (BaseScale * dpi), 0.05, 16.0);
    }
    scale = std::round(zoom * BaseScale * dpi * 1024) / 1024;
    layout.build(sizes, mode, currentPage, viewWidth, viewHeight, scale, dpi);
    const auto* newRect = layout.find(currentPage);
    if (preserve && previousRect && newRect) {
        offsetY = newRect->y + newRect->height * relativeY - viewHeight / 2.0;
        offsetX = newRect->x + newRect->width * relativeX - viewWidth / 2.0;
    }
    offsetX = std::clamp(offsetX, 0.0, std::max(0.0, layout.width - viewWidth));
    offsetY = std::clamp(offsetY, 0.0, std::max(0.0, layout.height - viewHeight));
    updateScrollbars();
    schedule();
    statusText();
    InvalidateRect(view, nullptr, FALSE);
}
void App::schedule() {
    if (!renderer) return;
    desired.clear();
    const auto visible = layout.visible(offsetX, offsetY, viewWidth, viewHeight);
    for (const auto& page : visible)
        if (!failedPages.contains(page.page)) desired.push_back({page.page, 0, 0, 0});
    if (mode != ViewMode::Grid) {
        for (const auto& page : visible) {
            if (!sizes[page.page].known || failedPages.contains(page.page)) continue;
            const int scaleKey = static_cast<int>(std::round(scale * 1024));
            const int left = std::max(0, static_cast<int>(std::floor((offsetX - page.x) / TileSize)) * TileSize);
            const int top = std::max(0, static_cast<int>(std::floor((offsetY - page.y) / TileSize)) * TileSize);
            const int right = static_cast<int>(std::ceil(std::min(page.width, offsetX + viewWidth - page.x)));
            const int bottom = static_cast<int>(std::ceil(std::min(page.height, offsetY + viewHeight - page.y)));
            for (int y = top; y < bottom; y += TileSize)
                for (int x = left; x < right; x += TileSize)
                    if (desired.size() < 128) desired.push_back({page.page, scaleKey, x, y});
        }
    }
    // Just the adjacent pages' small previews, never a document-wide render.
    if (!visible.empty()) {
        for (int p : {visible.front().page - 1, visible.back().page + 1})
            if (p >= 0 && p < static_cast<int>(sizes.size()) && !failedPages.contains(p))
                desired.push_back({p, 0, 0, 0});
    }
    std::vector<TileKey> missing;
    for (const auto& key : desired) if (!cache.contains(key)) missing.push_back(key);
    renderer->request(missing);
}
void App::discardTarget() {
    for (auto& [key, item] : cache) item.bitmap.Reset();
    gpuBytes = 0;
    brush.Reset(); target.Reset();
}
void App::clearCache() {
    cache.clear(); cacheBytes = 0; gpuBytes = 0;
    desired.clear(); failedPages.clear();
}
void App::cacheTile(RenderResult result) {
    const size_t bytes = result.pixels.size();
    if (const auto old = cache.find(result.key); old != cache.end()) {
        cacheBytes -= old->second.tile.pixels.size();
        if (old->second.bitmap) gpuBytes -= old->second.tile.pixels.size();
        cache.erase(old);
    }
    while (cacheBytes + bytes > PixelCacheLimit && !cache.empty()) {
        auto oldest = cache.begin();
        for (auto it = cache.begin(); it != cache.end(); ++it) {
            const uint64_t weight = it->second.used + (it->first.preview() ? 1000000 : 0);
            const uint64_t oldWeight = oldest->second.used + (oldest->first.preview() ? 1000000 : 0);
            if (weight < oldWeight) oldest = it;
        }
        cacheBytes -= oldest->second.tile.pixels.size();
        if (oldest->second.bitmap) gpuBytes -= oldest->second.tile.pixels.size();
        cache.erase(oldest);
    }
    CacheItem item;
    item.tile = std::move(result); item.used = ++clock;
    const auto key = item.tile.key;
    cache.emplace(key, std::move(item)); cacheBytes += bytes;
    ++acceptedTiles;
}
void App::paint() {
    PAINTSTRUCT ps{}; BeginPaint(view, &ps);
    if (!target) {
        HRESULT hr = factory->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96, 96),
            D2D1::HwndRenderTargetProperties(view, D2D1::SizeU(viewWidth, viewHeight),
                                            D2D1_PRESENT_OPTIONS_IMMEDIATELY), &target);
        if (SUCCEEDED(hr)) hr = target->CreateSolidColorBrush(D2D1::ColorF(0x263547), &brush);
        if (FAILED(hr)) {
            discardTarget();
            error = L"Direct2D could not create the document surface (0x" + std::to_wstring(static_cast<unsigned>(hr)) + L").";
            RECT r{}; GetClientRect(view, &r);
            FillRect(ps.hdc, &r, GetSysColorBrush(COLOR_WINDOW));
            DrawTextW(ps.hdc, error.c_str(), -1, &r, DT_CENTER | DT_WORDBREAK);
            EndPaint(view, &ps); statusText(); return;
        }
    }
    target->BeginDraw();
    target->Clear(D2D1::ColorF(0xdde3ea));
    auto rect = [](double x, double y, double w, double h) {
        return D2D1::RectF(static_cast<float>(x), static_cast<float>(y), static_cast<float>(x + w), static_cast<float>(y + h));
    };
    auto text = [&](const std::wstring& value, D2D1_RECT_F area, IDWriteTextFormat* format, UINT32 color) {
        brush->SetColor(D2D1::ColorF(color));
        target->DrawTextW(value.c_str(), static_cast<UINT32>(value.size()), format, area, brush.Get());
    };
    if (sizes.empty()) {
        const double left = std::max(30 * dpi, (viewWidth - 510 * dpi) / 2), top = std::max(30 * dpi, viewHeight * 0.28);
        text(loading ? L"Opening PDF..." : error.empty() ? L"XsfPDF" : L"Could not open this PDF",
             rect(left, top, viewWidth - left - 20 * dpi, 55 * dpi), titleFormat.Get(), 0x20334a);
        const std::wstring detail = !error.empty() ? error : loading ? fs::path(path).filename().wstring() :
            L"Your PDFs. No imports. No waiting for a library.\n\nChoose a folder on the left and click a PDF,\nor use Open PDF (Ctrl+O).\n\nSingle page  /  Scroll  /  Two-up  /  Page grid\nCtrl+wheel to zoom. F1 for keyboard shortcuts.";
        text(detail, rect(left, top + 65 * dpi, viewWidth - left - 30 * dpi, 300 * dpi), textFormat.Get(), 0x536377);
    }
    bool drewCurrent = false;
    for (const auto& page : layout.visible(offsetX, offsetY, viewWidth, viewHeight)) {
        const double x = page.x - offsetX, y = page.y - offsetY;
        brush->SetColor(D2D1::ColorF(0xb4bfcc));
        target->FillRectangle(rect(x + 3 * dpi, y + 4 * dpi, page.width, page.height), brush.Get());
        brush->SetColor(D2D1::ColorF(D2D1::ColorF::White));
        target->FillRectangle(rect(x, y, page.width, page.height), brush.Get());
        target->PushAxisAlignedClip(rect(x, y, page.width, page.height), D2D1_ANTIALIAS_MODE_ALIASED);
        bool drawn = false;
        auto draw = [&](CacheItem& item, bool preview) {
            auto& tile = item.tile;
            if (!item.bitmap) {
                if (gpuBytes + tile.pixels.size() > GpuCacheLimit) {
                    for (auto& [key, other] : cache) {
                        if (&other != &item && other.bitmap &&
                            std::find(desired.begin(), desired.end(), key) == desired.end()) {
                            gpuBytes -= other.tile.pixels.size(); other.bitmap.Reset();
                            if (gpuBytes + tile.pixels.size() <= GpuCacheLimit) break;
                        }
                    }
                }
                if (gpuBytes + tile.pixels.size() > GpuCacheLimit) return;
                const HRESULT hr = target->CreateBitmap(D2D1::SizeU(tile.width, tile.height), tile.pixels.data(),
                    tile.width * 4, D2D1::BitmapProperties(D2D1::PixelFormat(
                        DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96), &item.bitmap);
                if (FAILED(hr)) { error = L"Direct2D could not upload a page tile."; return; }
                gpuBytes += tile.pixels.size();
            }
            item.used = ++clock;
            if (preview) target->DrawBitmap(item.bitmap.Get(), rect(x, y, page.width, page.height));
            else {
                const double ratio = page.width / sizes[page.page].width / tile.scale;
                target->DrawBitmap(item.bitmap.Get(), rect(x + tile.x * ratio, y + tile.y * ratio,
                                                          tile.width * ratio, tile.height * ratio));
            }
            drawn = true; ++bitmapDraws;
        };
        if (auto thumb = cache.find({page.page, 0, 0, 0}); thumb != cache.end()) draw(thumb->second, true);
        if (mode != ViewMode::Grid) {
            // Old-scale tiles are cheap immediate zoom feedback; current-scale
            // tiles always overlay them as the worker refines the view.
            for (auto& [key, item] : cache)
                if (key.page == page.page && !key.preview() && key.scale != static_cast<int>(scale * 1024))
                    draw(item, false);
            for (auto& [key, item] : cache)
                if (key.page == page.page && !key.preview() && key.scale == static_cast<int>(scale * 1024))
                    draw(item, false);
        }
        if (!drawn || failedPages.contains(page.page))
            text(failedPages.contains(page.page) ? L"Page could not be rendered.\nSee the status bar for details."
                                               : L"Rendering page " + std::to_wstring(page.page + 1) + L"...",
                 rect(x + 16 * dpi, y + 20 * dpi, page.width - 32 * dpi, 100 * dpi), textFormat.Get(), 0x536377);
        target->PopAxisAlignedClip();
        if (mode == ViewMode::Grid) {
            text(std::to_wstring(page.page + 1), rect(x, y + page.height + 4 * dpi, page.width, 22 * dpi),
                 textFormat.Get(), 0x334b68);
            if (page.page == currentPage) {
                brush->SetColor(D2D1::ColorF(0x1769c2));
                target->DrawRectangle(rect(x - 2 * dpi, y - 2 * dpi, page.width + 4 * dpi, page.height + 4 * dpi),
                                      brush.Get(), static_cast<float>(2 * dpi));
            }
        }
        drewCurrent |= drawn && page.page == currentPage;
    }
    const HRESULT hr = target->EndDraw();
    if (FAILED(hr)) {
        discardTarget();
        if (hr == D2DERR_RECREATE_TARGET) InvalidateRect(view, nullptr, FALSE);
        else { error = L"Direct2D drawing failed."; statusText(); }
    } else {
        ++frames;
        if (!firstPaint && drewCurrent) {
            firstPaint = true;
            firstPaintMilliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - openedAt).count();
        }
    }
    EndPaint(view, &ps);
}
void App::drainRenderer() {
    bool geometryChanged = false;
    bool changed = false;
    for (auto& r : renderer->drain()) {
        if (r.document != generation) { ++staleTiles; continue; }
        switch (r.kind) {
        case RenderResult::Kind::Opened:
            sizes.assign(r.pageCount, PageSize{r.size.width, r.size.height, false});
            sizes[0] = r.size;
            loading = false; currentPage = 0; offsetX = offsetY = 0;
            openMilliseconds = r.milliseconds;
            layout.pages.clear();
            geometryChanged = true;
            break;
        case RenderResult::Kind::Bounds:
            if (r.key.page < static_cast<int>(sizes.size()) && !sizes[r.key.page].known) {
                sizes[r.key.page] = r.size; geometryChanged = true;
            }
            break;
        case RenderResult::Kind::Tile:
            if (std::find(desired.begin(), desired.end(), r.key) == desired.end()) { ++staleTiles; break; }
            cacheTile(std::move(r)); changed = true;
            break;
        case RenderResult::Kind::Error:case RenderResult::Kind::Password:
            error = r.message; loading = false;
            if (!sizes.empty()) failedPages.insert(r.key.page);
            changed = true;
            break;
        case RenderResult::Kind::Closed: break;
        }
    }
    if (geometryChanged) rebuild();
    else if (changed) { schedule(); statusText(); InvalidateRect(view, nullptr, FALSE); }
}
uint64_t App::addNode(HTREEITEM parent, const std::wstring& label, const std::wstring& name) {
    const uint64_t id = ++nextNode;
    TVINSERTSTRUCTW insert{};
    insert.hParent = parent; insert.hInsertAfter = TVI_SORT;
    insert.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN;
    insert.item.pszText = const_cast<wchar_t*>(label.c_str());
    insert.item.lParam = static_cast<LPARAM>(id); insert.item.cChildren = 1;
    const HTREEITEM item = TreeView_InsertItem(tree, &insert);
    nodes.emplace(id, TreeNode{id, item, name});
    return id;
}
void App::requestFolder(uint64_t id, bool select) {
    auto it = nodes.find(id); if (it == nodes.end()) return;
    if (!select && (it->second.loaded || it->second.loading)) return;
    if (select) {
        KillTimer(window, 1); pendingFile = -1;
        selectedNode = id; folder = it->second.path; ++selection;
        SetWindowTextW(folderEdit, folder.c_str());
        fileEntries.clear(); ListView_SetItemCountEx(files, 0, LVSICF_NOINVALIDATEALL);
        SetWindowTextW(filesLabel, L"PDF FILES - loading...");
        browseError.clear(); statusText();
    }
    it->second.loading = true;
    browser->enumerate(id, select ? selection : 0, ++it->second.revision, it->second.path);
}
void App::refreshFolder() {
    const auto it = nodes.find(selectedNode);
    if (it == nodes.end()) return;
    const HTREEITEM parent = it->second.item;
    std::vector<HTREEITEM> descendants;
    for (auto child = TreeView_GetChild(tree, parent); child; child = TreeView_GetNextSibling(tree, child))
        descendants.push_back(child);
    for (size_t i = 0; i < descendants.size(); ++i) {
        for (auto child = TreeView_GetChild(tree, descendants[i]); child; child = TreeView_GetNextSibling(tree, child))
            descendants.push_back(child);
        TVITEMW item{}; item.hItem = descendants[i]; item.mask = TVIF_PARAM;
        if (TreeView_GetItem(tree, &item)) nodes.erase(static_cast<uint64_t>(item.lParam));
    }
    while (const auto child = TreeView_GetChild(tree, parent)) TreeView_DeleteItem(tree, child);
    nodes.at(selectedNode).loaded = false;
    nodes.at(selectedNode).loading = false;
    requestFolder(selectedNode, true);
}
void App::drainBrowser() {
    for (auto& result : browser->drain()) {
        auto it = nodes.find(result.node);
        if (it == nodes.end() || result.revision != it->second.revision) continue;
        it->second.loading = false;
        if (result.cancelled) continue;
        if (!it->second.loaded && result.error.empty()) {
            const auto parent = it->second.item;
            it->second.loaded = true;
            for (const auto& name : result.folders) addNode(parent, name, joinPath(result.path, name));
            TVITEMW item{}; item.mask = TVIF_CHILDREN; item.hItem = parent;
            item.cChildren = result.folders.empty() ? 0 : 1; TreeView_SetItem(tree, &item);
        }
        if (result.selection == selection && result.node == selectedNode) {
            fileEntries = std::move(result.files);
            browseError = result.error;
            ListView_SetItemCountEx(files, static_cast<int>(fileEntries.size()), LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
            InvalidateRect(files, nullptr, TRUE);
            SetWindowTextW(filesLabel, (L"PDF FILES - " + std::to_wstring(fileEntries.size())).c_str());
            statusText();
        } else if (!result.error.empty()) {
            browseError = result.error; statusText();
        }
    }
}
void App::setFolder(const std::wstring& name) {
    if (name.empty()) return;
    std::error_code ec;
    const auto absolute = fs::absolute(fs::path(name), ec).lexically_normal().wstring();
    if (ec) { browseError = wide(ec.message()); statusText(); return; }
    for (const auto& [id, node] : nodes)
        if (_wcsicmp(node.path.c_str(), absolute.c_str()) == 0) {
            if (TreeView_GetSelection(tree) == node.item) requestFolder(id, true);
            else TreeView_SelectItem(tree, node.item);
            return;
        }
    const uint64_t id = addNode(TVI_ROOT, absolute, absolute);
    TreeView_SelectItem(tree, nodes.at(id).item);
    TreeView_Expand(tree, nodes.at(id).item, TVE_EXPAND);
}
void App::openFile(const std::wstring& filename) {
    if (filename.empty()) return;
    std::error_code ec;
    const auto absolute = fs::absolute(fs::path(filename), ec).lexically_normal().wstring();
    if (ec) { error = L"Could not resolve PDF path: " + wide(ec.message()); statusText(); return; }
    KillTimer(window, 1); pendingFile = -1;
    path = absolute; ++generation;
    if (folder.empty()) setFolder(fs::path(path).parent_path().wstring());
    sizes.clear(); layout.pages.clear(); clearCache();
    error.clear(); loading = true; currentPage = 0; offsetX = offsetY = 0;
    firstPaint = false; firstPaintMilliseconds = openMilliseconds = 0;
    openedAt = std::chrono::steady_clock::now();
    SetWindowTextW(window, (fs::path(path).filename().wstring() + L" - XsfPDF").c_str());
    renderer->open(generation, path);
    rebuild(false);
}
void App::closeFile() {
    KillTimer(window, 1); pendingFile = -1;
    ++generation; renderer->open(generation, L"");
    path.clear(); error.clear(); sizes.clear(); clearCache();
    loading = false; currentPage = 0; firstPaint = false; offsetX = offsetY = 0;
    SetWindowTextW(window, L"XsfPDF");
    rebuild(false);
}
void App::chooseFile() {
    std::vector<wchar_t> name(32768);
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.hwndOwner = window; dialog.lpstrFilter = L"PDF documents (*.pdf)\0*.pdf\0";
    dialog.lpstrFile = name.data(); dialog.nMaxFile = static_cast<DWORD>(name.size());
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&dialog)) { setFolder(fs::path(name.data()).parent_path().wstring()); openFile(name.data()); }
    else if (const auto code = CommDlgExtendedError(); code) {
        error = L"File picker failed: " + std::to_wstring(code); statusText();
    }
}
void App::chooseFolder() {
    ComPtr<IFileOpenDialog> dialog;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
    if (SUCCEEDED(hr)) hr = dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    if (SUCCEEDED(hr)) hr = dialog->Show(window);
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
    if (SUCCEEDED(hr)) {
        ComPtr<IShellItem> item;
        hr = dialog->GetResult(&item);
        if (SUCCEEDED(hr)) {
            PWSTR selected = nullptr;
            hr = item->GetDisplayName(SIGDN_FILESYSPATH, &selected);
            if (SUCCEEDED(hr)) { setFolder(selected); CoTaskMemFree(selected); return; }
        }
    }
    browseError = L"Folder picker failed: " + std::to_wstring(static_cast<unsigned>(hr)); statusText();
}
void App::changeMode(ViewMode value) {
    if (value == mode) return;
    const bool wasGrid = mode == ViewMode::Grid;
    mode = value;
    CheckRadioButton(window, Single, Grid, Single + static_cast<int>(mode));
    if (mode == ViewMode::Grid) { fit = Fit::None; zoom = 1; }
    else if (wasGrid || fit != Fit::None) fit = mode == ViewMode::Scroll ? Fit::Width : Fit::Page;
    layout.pages.clear(); offsetX = offsetY = 0;
    rebuild(false);
    if (mode == ViewMode::Scroll || mode == ViewMode::Grid) navigate(currentPage);
}
void App::navigate(int page) {
    if (sizes.empty()) return;
    currentPage = std::clamp(page, 0, static_cast<int>(sizes.size()) - 1);
    if (mode == ViewMode::Single || mode == ViewMode::TwoUp) {
        offsetX = offsetY = 0; rebuild(false);
    } else if (const auto* r = layout.find(currentPage)) {
        offsetY = r->y - 20 * dpi;
        offsetX = std::max(0.0, r->x - 20 * dpi);
        offsetY = std::clamp(offsetY, 0.0, std::max(0.0, layout.height - viewHeight));
        offsetX = std::clamp(offsetX, 0.0, std::max(0.0, layout.width - viewWidth));
        updateScrollbars(); schedule(); statusText(); InvalidateRect(view, nullptr, FALSE);
    }
}
void App::scrollTo(double x, double y) {
    offsetX = std::clamp(x, 0.0, std::max(0.0, layout.width - viewWidth));
    offsetY = std::clamp(y, 0.0, std::max(0.0, layout.height - viewHeight));
    if (mode == ViewMode::Scroll) {
        double best = -1;
        for (const auto& r : layout.visible(offsetX, offsetY, viewWidth, viewHeight)) {
            const double area = std::max(0.0, std::min(r.right(), offsetX + viewWidth) - std::max(r.x, offsetX)) *
                std::max(0.0, std::min(r.bottom(), offsetY + viewHeight) - std::max(r.y, offsetY));
            if (area > best) { best = area; currentPage = r.page; }
        }
    }
    updateScrollbars(); schedule(); statusText(); InvalidateRect(view, nullptr, FALSE);
}
void App::scrollBar(bool horizontal, WPARAM value) {
    SCROLLINFO info{sizeof(info), SIF_TRACKPOS};
    GetScrollInfo(view, horizontal ? SB_HORZ : SB_VERT, &info);
    double offset = horizontal ? offsetX : offsetY;
    const double viewport = horizontal ? viewWidth : viewHeight;
    const double extent = horizontal ? layout.width : layout.height;
    switch (LOWORD(value)) {
    case SB_LINEUP: offset -= 48 * dpi; break;
    case SB_LINEDOWN: offset += 48 * dpi; break;
    case SB_PAGEUP: offset -= viewport * 0.85; break;
    case SB_PAGEDOWN: offset += viewport * 0.85; break;
    case SB_THUMBTRACK: case SB_THUMBPOSITION: offset = info.nTrackPos * extent / ScrollRange; break;
    case SB_TOP: offset = 0; break;
    case SB_BOTTOM: offset = extent; break;
    default: return;
    }
    scrollTo(horizontal ? offset : offsetX, horizontal ? offsetY : offset);
}
void App::setZoom(double value, POINT* anchor) {
    if (sizes.empty()) return;
    const double ax = anchor ? anchor->x : viewWidth / 2.0, ay = anchor ? anchor->y : viewHeight / 2.0;
    int page = currentPage;
    double rx = 0.5, ry = 0.5;
    for (const auto& r : layout.visible(offsetX, offsetY, viewWidth, viewHeight))
        if (offsetX + ax >= r.x && offsetX + ax <= r.right() && offsetY + ay >= r.y && offsetY + ay <= r.bottom()) {
            page = r.page; rx = (offsetX + ax - r.x) / r.width; ry = (offsetY + ay - r.y) / r.height; break;
        }
    fit = Fit::None; zoom = std::clamp(value, mode == ViewMode::Grid ? 0.5 : 0.1, mode == ViewMode::Grid ? 2.4 : 16.0);
    rebuild(false);
    if (const auto* r = layout.find(page)) scrollTo(r->x + rx * r->width - ax, r->y + ry * r->height - ay);
}
void App::command(int id) {
    switch (id) {
    case OpenPdf: chooseFile(); return;
    case OpenFolder: chooseFolder(); return;
    case GoFolder: setFolder(textOf(folderEdit)); return;
    case ParentFolder: if (!folder.empty()) setFolder(fs::path(folder).parent_path().wstring()); return;
    case RefreshFolder:
        refreshFolder();
        if (!path.empty()) openFile(path);
        return;
    case ToggleSidebar: sidebar = !sidebar; arrange(); return;
    case ClosePdf: closeFile(); return;
    case Single: changeMode(ViewMode::Single); break;
    case Scroll: changeMode(ViewMode::Scroll); break;
    case TwoUp: changeMode(ViewMode::TwoUp); break;
    case Grid: changeMode(ViewMode::Grid); break;
    case ZoomOut: setZoom(zoom / 1.2); break;
    case ZoomIn: setZoom(zoom * 1.2); break;
    case ActualSize: setZoom(1); break;
    case FitPage: case FitWidth:
        if (mode == ViewMode::Grid) changeMode(id == FitPage ? ViewMode::Single : ViewMode::Scroll);
        fit = id == FitPage ? Fit::Page : Fit::Width; rebuild(); break;
    case Previous: navigate(currentPage - (mode == ViewMode::TwoUp ? 2 : 1)); break;
    case Next: navigate(currentPage + (mode == ViewMode::TwoUp ? 2 : 1)); break;
    case GoPage: {
        const auto number = textOf(pageEdit);
        wchar_t* end = nullptr;
        const long page = wcstol(number.c_str(), &end, 10);
        if (number.empty() || *end || page < 1 || page > static_cast<long>(sizes.size())) {
            MessageBoxW(window, L"Enter a page number within this PDF.", L"Go to page", MB_OK | MB_ICONINFORMATION);
            return;
        }
        navigate(static_cast<int>(page) - 1); break;
    }
    }
    SetFocus(view);
}
bool App::key(MSG& msg) {
    if (msg.message != WM_KEYDOWN) return false;
    const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    const HWND focus = GetFocus();
    if (ctrl) {
        if (msg.wParam == 'O') { command(shift ? OpenFolder : OpenPdf); return true; }
        if (msg.wParam >= '1' && msg.wParam <= '4') { command(Single + static_cast<int>(msg.wParam - '1')); return true; }
        if (msg.wParam == 'G') { SetFocus(pageEdit); SendMessageW(pageEdit, EM_SETSEL, 0, -1); return true; }
        if (msg.wParam == 'L') { if (!sidebar) command(ToggleSidebar); SetFocus(folderEdit); SendMessageW(folderEdit, EM_SETSEL, 0, -1); return true; }
        if (msg.wParam == 'W') { command(ClosePdf); return true; }
    }
    if (focus == folderEdit || focus == pageEdit) {
        if (msg.wParam == VK_RETURN) {
            if (focus == folderEdit) command(GoFolder); else command(GoPage);
            return true;
        }
        if (msg.wParam == VK_ESCAPE) { SetFocus(view); return true; }
        return false;
    }
    if (msg.wParam == VK_F1) {
        MessageBoxW(window,
            L"Ctrl+O: open PDF    Ctrl+Shift+O: choose folder\nCtrl+L: folder path    Ctrl+G: go to page\n"
            L"Ctrl+1 / 2 / 3 / 4: single / scroll / two-up / grid\n"
            L"+ / - or Ctrl+wheel: zoom    F: fit page    W: fit width    A: 100%\n"
            L"Left / Right: previous / next page    Home / End: first / last\n"
            L"Page Up / Down or Space: scroll (or turn fitted pages)\n"
            L"Mouse wheel: scroll    Shift+wheel: horizontal scroll\n"
            L"Drag the page: pan    Grid double-click: open selected page\n"
            L"F9: toggle folders    F5: refresh folder and reload PDF\nCtrl+W: close PDF\n\n"
            L"Rendering is read-only and includes existing annotations. No editing,\n"
            L"indexing, account, telemetry, document JavaScript, or background service.",
            L"XsfPDF shortcuts", MB_OK | MB_ICONINFORMATION); return true;
    }
    if (msg.wParam == VK_F5) { command(RefreshFolder); return true; }
    if (msg.wParam == VK_F9) { command(ToggleSidebar); return true; }
    if (focus == tree || focus == files) return false;
    switch (msg.wParam) {
    case VK_OEM_PLUS: case VK_ADD: command(ZoomIn); return true;
    case VK_OEM_MINUS: case VK_SUBTRACT: command(ZoomOut); return true;
    case 'F': command(FitPage); return true;
    case 'W': command(FitWidth); return true;
    case 'A': command(ActualSize); return true;
    case VK_LEFT: command(Previous); return true;
    case VK_RIGHT: command(Next); return true;
    case VK_HOME: navigate(0); return true;
    case VK_END: navigate(static_cast<int>(sizes.size()) - 1); return true;
    case VK_UP: scrollTo(offsetX, offsetY - 48 * dpi); return true;
    case VK_DOWN: scrollTo(offsetX, offsetY + 48 * dpi); return true;
    case VK_PRIOR: case VK_NEXT: case VK_SPACE: {
        const bool back = msg.wParam == VK_PRIOR || (msg.wParam == VK_SPACE && shift);
        if ((mode == ViewMode::Single || mode == ViewMode::TwoUp) && layout.height <= viewHeight + 1)
            command(back ? Previous : Next);
        else scrollTo(offsetX, offsetY + (back ? -1 : 1) * viewHeight * 0.85);
        return true;
    }
    case VK_RETURN: if (mode == ViewMode::Grid) { changeMode(ViewMode::Single); return true; } break;
    }
    return false;
}
LRESULT App::notify(NMHDR* header) {
    if (header->hwndFrom == tree) {
        if (header->code == TVN_SELCHANGEDW) {
            const auto* event = reinterpret_cast<NMTREEVIEWW*>(header);
            requestFolder(static_cast<uint64_t>(event->itemNew.lParam), true);
        } else if (header->code == TVN_ITEMEXPANDINGW) {
            const auto* event = reinterpret_cast<NMTREEVIEWW*>(header);
            if (event->action == TVE_EXPAND) requestFolder(static_cast<uint64_t>(event->itemNew.lParam), false);
        }
    } else if (header->hwndFrom == files) {
        if (header->code == LVN_GETDISPINFOW) {
            auto* info = reinterpret_cast<NMLVDISPINFOW*>(header);
            if (info->item.iItem >= 0 && info->item.iItem < static_cast<int>(fileEntries.size()) &&
                (info->item.mask & LVIF_TEXT)) {
                const auto& entry = fileEntries[info->item.iItem];
                const auto value = info->item.iSubItem == 0 ? entry.name :
                    entry.bytes < MiB ? std::to_wstring((entry.bytes + 1023) / 1024) + L" KB" :
                    std::to_wstring(entry.bytes / MiB) + L" MB";
                lstrcpynW(info->item.pszText, value.c_str(), info->item.cchTextMax);
            }
        } else if (header->code == LVN_ITEMCHANGED) {
            const auto* item = reinterpret_cast<NMLISTVIEW*>(header);
            if ((item->uChanged & LVIF_STATE) && (item->uNewState & LVIS_SELECTED) &&
                !(item->uOldState & LVIS_SELECTED)) {
                pendingFile = item->iItem;
                SetTimer(window, 1, 100, nullptr);
            }
        } else if (header->code == NM_CLICK || header->code == NM_DBLCLK) {
            const auto* click = reinterpret_cast<NMITEMACTIVATE*>(header);
            if (click->iItem >= 0 && click->iItem < static_cast<int>(fileEntries.size())) {
                const auto name = joinPath(folder, fileEntries[click->iItem].name);
                if (name != path || !error.empty()) openFile(name);
                if (header->code == NM_DBLCLK) SetFocus(view);
            }
        }
    }
    return 0;
}
std::string jsonString(const std::wstring& value) {
    std::string out = "\"";
    for (unsigned char c : utf8(value)) {
        if (c == '\\' || c == '"') { out += '\\'; out += static_cast<char>(c); }
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c < 32) out += '?';
        else out += static_cast<char>(c);
    }
    return out + '"';
}
void App::diagnostics() {
    if (diagnosticsPath.empty()) return;
    PROCESS_MEMORY_COUNTERS_EX memory{sizeof(memory)};
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
    std::ofstream out(fs::path(diagnosticsPath), std::ios::binary | std::ios::trunc);
    out << std::fixed << std::setprecision(3);
    out << "{\"document\":" << jsonString(path) << ",\"generation\":" << generation
        << ",\"mode\":" << jsonString(modeName(mode)) << ",\"pages\":" << sizes.size()
        << ",\"currentPage\":" << currentPage + 1 << ",\"zoom\":" << zoom
        << ",\"loading\":" << (loading ? "true" : "false") << ",\"error\":" << jsonString(error)
        << ",\"folderError\":" << jsonString(browseError) << ",\"files\":" << fileEntries.size()
        << ",\"folder\":" << jsonString(folder)
        << ",\"offsetX\":" << offsetX << ",\"offsetY\":" << offsetY
        << ",\"layoutWidth\":" << layout.width << ",\"layoutHeight\":" << layout.height
        << ",\"viewWidth\":" << viewWidth << ",\"viewHeight\":" << viewHeight
        << ",\"cacheBytes\":" << cacheBytes << ",\"gpuBytes\":" << gpuBytes
        << ",\"rendererBytes\":" << renderer->memory() << ",\"rendererPeakBytes\":" << renderer->peakMemory()
        << ",\"privateBytes\":" << memory.PrivateUsage << ",\"workingSetBytes\":" << memory.WorkingSetSize
        << ",\"handles\":" << GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS)
        << ",\"frames\":" << frames << ",\"bitmapDraws\":" << bitmapDraws
        << ",\"acceptedTiles\":" << acceptedTiles << ",\"staleTilesRejected\":" << staleTiles
        << ",\"cancelledRenders\":" << renderer->cancelled()
        << ",\"openMs\":" << openMilliseconds << ",\"firstPaintMs\":" << firstPaintMilliseconds
        << ",\"visiblePages\":[";
    bool comma = false;
    for (const auto& r : layout.visible(offsetX, offsetY, viewWidth, viewHeight)) {
        if (comma) out << ','; comma = true;
        out << r.page + 1;
    }
    out << "],\"missingVisibleTiles\":";
    size_t missing = 0;
    for (const auto& k : desired) if (!cache.contains(k)) ++missing;
    out << missing << ",\"cachedPages\":[";
    comma = false;
    std::unordered_set<int> pages;
    for (const auto& [k, item] : cache) pages.insert(k.page);
    for (int p : pages) { if (comma) out << ','; comma = true; out << p + 1; }
    out << "]}";
    out.flush();
    if (!out) { error = L"Could not write the requested diagnostic file."; statusText(); }
}
void App::shutdown() {
    if (closing) return;
    closing = true;
    KillTimer(window, 1);
    if (browser) browser->stop();
    if (renderer) renderer->stop();
    clearCache(); discardTarget();
    if (font) { DeleteObject(font); font = nullptr; }
}
LRESULT CALLBACK ViewProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        app = static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    if (!app) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: app->paint(); return 0;
    case WM_VSCROLL: app->scrollBar(false, wp); return 0;
    case WM_HSCROLL: app->scrollBar(true, wp); return 0;
    case WM_MOUSEWHEEL: {
        const double turns = GET_WHEEL_DELTA_WPARAM(wp) / 120.0;
        if (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}; ScreenToClient(hwnd, &p);
            app->setZoom(app->zoom * std::pow(1.2, turns), &p);
        } else if (GET_KEYSTATE_WPARAM(wp) & MK_SHIFT) app->scrollTo(app->offsetX - turns * 96 * app->dpi, app->offsetY);
        else if ((app->mode == ViewMode::Single || app->mode == ViewMode::TwoUp) &&
                 app->layout.height <= app->viewHeight + 1 && std::abs(turns) >= 0.5)
            app->command(turns > 0 ? Previous : Next);
        else app->scrollTo(app->offsetX, app->offsetY - turns * 96 * app->dpi);
        return 0;
    }
    case WM_MOUSEHWHEEL: app->scrollTo(app->offsetX + GET_WHEEL_DELTA_WPARAM(wp) / 120.0 * 96 * app->dpi, app->offsetY); return 0;
    case WM_LBUTTONDOWN: case WM_MBUTTONDOWN:
        SetFocus(hwnd);
        if (app->mode == ViewMode::Grid && msg == WM_LBUTTONDOWN) {
            for (const auto& r : app->layout.visible(app->offsetX, app->offsetY, app->viewWidth, app->viewHeight))
                if (GET_X_LPARAM(lp) + app->offsetX >= r.x && GET_X_LPARAM(lp) + app->offsetX <= r.right() &&
                    GET_Y_LPARAM(lp) + app->offsetY >= r.y && GET_Y_LPARAM(lp) + app->offsetY <= r.bottom()) {
                    app->currentPage = r.page; app->statusText(); InvalidateRect(hwnd, nullptr, FALSE); break;
                }
        }
        app->panning = true; app->panPoint = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        app->panX = app->offsetX; app->panY = app->offsetY; SetCapture(hwnd); return 0;
    case WM_MOUSEMOVE:
        if (app->panning)
            app->scrollTo(app->panX - GET_X_LPARAM(lp) + app->panPoint.x, app->panY - GET_Y_LPARAM(lp) + app->panPoint.y);
        return 0;
    case WM_LBUTTONUP: case WM_MBUTTONUP:
        app->panning = false; if (GetCapture() == hwnd) ReleaseCapture(); return 0;
    case WM_CAPTURECHANGED: app->panning = false; return 0;
    case WM_LBUTTONDBLCLK:
        if (app->mode == ViewMode::Grid) app->changeMode(ViewMode::Single);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) { SetCursor(LoadCursorW(nullptr, app->panning ? IDC_SIZEALL : IDC_ARROW)); return TRUE; }
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        app = static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        app->window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    if (!app) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_CREATE:
        try { app->initialize(); }
        catch (const std::exception& ex) {
            MessageBoxW(hwnd, wide(ex.what()).c_str(), L"XsfPDF could not start", MB_ICONERROR);
            return -1;
        }
        return 0;
    case WM_SIZE: if (app->view && wp != SIZE_MINIMIZED) app->arrange(); return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lp);
        info->ptMinTrackSize = {static_cast<LONG>(1030 * app->dpi), static_cast<LONG>(520 * app->dpi)}; return 0;
    }
    case WM_DPICHANGED: {
        app->dpi = HIWORD(wp) / 96.0;
        const auto* r = reinterpret_cast<RECT*>(lp);
        app->setFonts(); app->discardTarget();
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        app->arrange(); return 0;
    }
    case WM_COMMAND:
        if (HIWORD(wp) == BN_CLICKED || lp == 0) app->command(LOWORD(wp));
        return 0;
    case WM_NOTIFY: return app->notify(reinterpret_cast<NMHDR*>(lp));
    case WM_TIMER:
        if (wp == 1) {
            KillTimer(hwnd, 1);
            const int file = app->pendingFile; app->pendingFile = -1;
            if (file >= 0 && file < static_cast<int>(app->fileEntries.size()))
                app->openFile(joinPath(app->folder, app->fileEntries[file].name));
        }
        return 0;
    case RenderMessage: app->drainRenderer(); return 0;
    case BrowseMessage: app->drainBrowser(); return 0;
    case DiagnosticsMessage: app->diagnostics(); return 0;
    case WM_DROPFILES: {
        const auto drop = reinterpret_cast<HDROP>(wp);
        const UINT n = DragQueryFileW(drop, 0, nullptr, 0);
        std::wstring filename(n + 1, 0); DragQueryFileW(drop, 0, filename.data(), n + 1); filename.resize(n);
        DragFinish(drop);
        app->setFolder(fs::path(filename).parent_path().wstring()); app->openFile(filename); return 0;
    }
    case WM_COPYDATA: {
        const auto* data = reinterpret_cast<COPYDATASTRUCT*>(lp);
        if (data && data->dwData == 1 && data->cbData >= sizeof(wchar_t) &&
            data->cbData <= 65536 && data->cbData % sizeof(wchar_t) == 0) {
            const auto* value = static_cast<const wchar_t*>(data->lpData);
            if (value && value[data->cbData / sizeof(wchar_t) - 1] == 0) {
                app->openFile(value); return TRUE;
            }
        }
        return FALSE;
    }
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: return SendMessageW(app->view, msg, wp, lp);
    case WM_LBUTTONDOWN:
        if (app->sidebar && std::abs(GET_X_LPARAM(lp) - app->sideWidth * app->dpi) < 7 * app->dpi) {
            app->draggingSplit = true; SetCapture(hwnd);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (app->draggingSplit) {
            app->sideWidth = std::clamp(static_cast<int>(GET_X_LPARAM(lp) / app->dpi), 220, 450);
            app->arrange();
        }
        return 0;
    case WM_LBUTTONUP: app->draggingSplit = false; if (GetCapture() == hwnd) ReleaseCapture(); return 0;
    case WM_CAPTURECHANGED: app->draggingSplit = false; return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && app->sidebar) {
            POINT p{}; GetCursorPos(&p); ScreenToClient(hwnd, &p);
            if (std::abs(p.x - app->sideWidth * app->dpi) < 7 * app->dpi) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE)); return TRUE;
            }
        }
        break;
    case WM_CLOSE: app->shutdown(); DestroyWindow(hwnd); return 0;
    case WM_DESTROY: app->shutdown(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com)) { MessageBoxW(nullptr, L"Windows COM initialization failed.", L"XsfPDF", MB_ICONERROR); return 1; }
    INITCOMMONCONTROLSEX common{sizeof(common), ICC_TREEVIEW_CLASSES | ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&common);
    App app;
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring initialFile;
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--diagnostics") == 0 && i + 1 < argc) app.diagnosticsPath = argv[++i];
        else if (initialFile.empty()) initialFile = argv[i];
    }
    LocalFree(argv);
    WNDCLASSEXW cls{sizeof(cls)};
    cls.hInstance = instance; cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = GetSysColorBrush(COLOR_BTNFACE); cls.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    cls.lpszClassName = L"XsfPDF.Main"; cls.lpfnWndProc = MainProc;
    RegisterClassExW(&cls);
    cls.lpszClassName = L"XsfPDF.View"; cls.lpfnWndProc = ViewProc; cls.style = CS_DBLCLKS;
    cls.hbrBackground = nullptr; RegisterClassExW(&cls);
    HWND window = CreateWindowExW(WS_EX_CONTROLPARENT, L"XsfPDF.Main", L"XsfPDF",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 1280, 900,
        nullptr, nullptr, instance, &app);
    if (!window) { CoUninitialize(); return 1; }
    ShowWindow(window, show); UpdateWindow(window);
    if (!initialFile.empty()) {
        app.setFolder(fs::path(initialFile).parent_path().wstring());
        app.openFile(initialFile);
    }
    MSG msg{};
    int result;
    while ((result = GetMessageW(&msg, nullptr, 0, 0)) > 0) {
        if (app.key(msg)) continue;
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB) {
            HWND next = GetNextDlgTabItem(window, GetFocus(), GetKeyState(VK_SHIFT) < 0);
            if (next) SetFocus(next);
            continue;
        }
        TranslateMessage(&msg); DispatchMessageW(&msg);
    }
    app.shutdown();
    CoUninitialize();
    return result == -1 ? 1 : static_cast<int>(msg.wParam);
}
