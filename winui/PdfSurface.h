#pragma once
#include "pch.h"
#include "../src/indexed_layout.h"
#include "../src/document_state.h"
#include "../src/input_timing.h"
#include "../src/page_text.h"
#include "../src/search_matches.h"
#include "../src/render_plan.h"

namespace xsf {
using Microsoft::WRL::ComPtr;

enum class PaperTheme { Normal = 0, Sepia = 1, Dark = 2, Midnight = 3 };

struct SharedGraphics {
    ComPtr<ID3D11Device> d3d;
    ComPtr<ID3D11DeviceContext> d3dContext;
    ComPtr<IDXGIFactory2> dxgiFactory;
    ComPtr<ID2D1Factory1> factory;
    ComPtr<ID2D1Device> d2dDevice;
    ComPtr<IDWriteFactory> write;
    uint64_t epoch = 0;

    void ensure();
    void discard();
};

class PdfSurface {
public:
    enum class Fit { None, Page, Width };
    struct Item { scout::RenderResult tile; ComPtr<ID2D1Bitmap> bitmap; uint64_t used = 0; };
    explicit PdfSurface(HWND hwnd, winrt::Microsoft::UI::Xaml::Controls::SwapChainPanel panel,
                        std::shared_ptr<SharedGraphics> graphics = {});
    ~PdfSurface();
    void prewarm() { renderer_.prewarm(); }
    void open(std::wstring const& path,const std::string& password={},bool preserve=false);
    void close();
    void receive();
    void resize(int width, int height, double dpi);
    void flush();
    void setMode(scout::ViewMode mode);
    void setZoom(double value, double ax = -1, double ay = -1);
    void smoothZoomBy(double factor, double ax = -1, double ay = -1);
    void setFit(Fit value);
    void navigate(int page);
    void stepPage(int direction);
    void select(int page);
    void pan(double x, double y);
    void smoothPanBy(double dx, double dy);
    void cancelAnimation();
    bool animating() const { return animating_; }
    void setSmoothEnabled(bool enabled) { smoothEnabled_ = enabled; if (!enabled) cancelAnimation(); }
    void setDiagnosticsMode(bool diag) { diagnosticsMode_ = diag; if (diag) setSmoothEnabled(false); }
    void setRotation(int degrees);
    void rotate(int deltaDegrees);
    int rotation() const { return rotation_; }
    void setCoverPage(bool cover);
    bool coverPage() const { return coverPage_; }
    void setDark(bool value) { if (dark_ != value) { dark_ = value; dirty_ = true; } }
    void setPaperTheme(PaperTheme theme);
    PaperTheme paperTheme() const { return paperTheme_; }
    void setDiffPartner(PdfSurface* partner);
    int hit(double x, double y) const;
    void stop();
    void retry(const std::string& password={});
    void cancel();
    void inspectFile();
    void maintenance(bool inactive, bool hiddenTab = false);
    void onWindowActivated();
    void recoverGraphics();
    void setBudget(size_t bytes);
    void find(std::wstring query, uint32_t flags = 0);
    void nextMatch(int direction);
    void jumpMatch(uint64_t request,int index);
    void requestOutline();
    void back();
    void forward();
    bool canBack() const { return !backStack_.empty(); }
    bool canForward() const { return !forwardStack_.empty(); }
    void destination(int page);
    void selectText(double x,double y,bool start);
    void selectWord(double x,double y);
    void selectLine(double x,double y);
    void selectAll();
    size_t copySelection(const std::function<void(const std::wstring&)>& write) const;
    int linkAt(double x,double y) const;
    std::wstring externalLinkAt(double x,double y) const;
    std::optional<scout::PageAnnotation> annotationAt(double x,double y) const;
    bool hitTextAt(double x,double y) const;
    bool followLink(double x,double y);
    bool invokeLink(uint64_t request,size_t index);
    void enablePageText(bool enable = true);
    void requestFullText();
    void clearSelection();
    void setSnapshotMarquee(std::optional<D2D1_RECT_F> rect);
    void requestSnapshot(double x0, double y0, double x1, double y1, float dpi = 216.0f);
    const scout::PageText& pageText() const {return pageText_;}
    const scout::DocumentMetadata& metadata() const {return metadata_;}
    scout::PageSize currentRawPageSize() const;
    bool canAutoRestore() const {return !userMoved_&&!preservePending_&&!pendingRestore_.has_value();}
    void restore(const scout::ReadingState& state);
    scout::ReadingState readingState() const;
    bool needsPassword() const {return needsPassword_;}
    bool stalled() const;
    bool fileChanged() const {return fileChanged_;}
    bool copyAllowed() const {return copyAllowed_;}
    scout::PrintPermission printPermission() const {
        return count()&&!loading_&&!fileChanged_&&!renderer_.failed()?printPermission_:scout::PrintPermission::None;
    }
    std::shared_ptr<scout::PrintChannel> beginPrint(uint64_t generation) {return renderer_.beginPrint(generation);}
    const std::wstring& readerStatus() const {return readerStatus_.empty()?pageText_.message():readerStatus_;}
    const std::vector<scout::OutlineEntry>& outline() const {return outline_;}
    const scout::SearchMatches& matches() const {return matches_;}
    uint64_t searchRequest() const {return searchRequest_;}
    uint32_t searchFlags() const {return searchFlags_;}
    uint64_t generation() const {return generation_;}
    bool searching() const {return searching_;}
    size_t workerPrivateBytes() const {return renderer_.privateBytes();}
    DWORD workerPid() const {return renderer_.pid();}
    const scout::FileIdentity& fileIdentity() const {return fileIdentity_;}
    void applyLinkedPage(int page);
    void applyLinkedView(PdfSurface& source);
    double zoom() const { return zoom_; }
    double x() const { return x_; }
    double y() const { return y_; }
    int page() const { return page_; }
    int count() const { return static_cast<int>(sizes_.size()); }
    int width() const { return width_; }
    int height() const { return height_; }
    double dpi() const { return dpi_; }
    double extentWidth() const { return layout_.width; }
    double extentHeight() const { return layout_.height; }
    bool loading() const { return loading_; }
    std::wstring const& path() const { return path_; }
    std::wstring const& error() const { return error_; }
    scout::ViewMode mode() const { return mode_; }
    Fit fit() const { return fit_; }
    void input();
    void resetInputTiming() { inputTiming_.reset(); }
    std::string diagnostics() const;
    std::function<void(bool)> requestFrame;
    std::function<void()> changed;
    std::function<void()> interactionChanged;
    std::function<void()> pageTextChanged;
    std::function<void()> identityReady;
    std::function<void(bool navigated)> viewInput;
    std::function<void(const scout::RenderResult&)> snapshotReady;
private:
    enum class Update { State, Pixels, Interaction };
    struct PageOverlay {
        uint64_t request = 0;
        bool ready = false;
        std::vector<scout::TextBox> links;
        std::vector<scout::ExternalLink> externalLinks;
        std::vector<scout::PageAnnotation> annotations;
    };
    void invalidate(bool layout, Update update = Update::State);
    void rebuild();
    void rebuildSizesFromRaw();
    void schedule();
    void paint();
    void paintPagesToTarget(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* brush, size_t& uploaded, bool& retry, bool& drew,
                            bool& nativeAlreadyCached, bool allowEffects, bool drawChrome);
    void paintDifference();
    bool stepAnimation();
    void createDevice();
    void createTarget();
    void discardDevice();
    void dropGpuBitmaps();
    void observePresentation();
    void cache(scout::RenderResult result);
    void trimCache(bool discardOptional = false);
    bool pageComplete(const scout::PageRenderPlan& plan, bool uploaded) const;
    void clear();
    void anchor(double ax, double ay);
    void clamp();
    void resetPageText();
    void textForCurrentPage(bool submit=false);
    bool surfaceActive() const;
    bool textAvailable() const;
    bool pointerToRawPage(double x, double y, int& outPage, double& outPx, double& outPy) const;
    winrt::Microsoft::UI::Xaml::Controls::SwapChainPanel panel_;
    std::shared_ptr<SharedGraphics> graphics_;
    scout::Renderer renderer_;
    scout::DocumentWatch watch_;
    uint64_t deviceEpoch_ = 0;
    ComPtr<IDXGISwapChain1> swap_;
    ComPtr<ID2D1DeviceContext> target_;
    ComPtr<ID2D1Bitmap1> backBuffer_;
    ComPtr<ID2D1Bitmap1> diffBeforeBuf_, diffAfterBuf_;
    ComPtr<ID2D1Effect> paperEffect_, diffBlend_, diffHighlight_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    ComPtr<IDWriteTextFormat> label_;
    int bufferWidth_ = 0, bufferHeight_ = 0;
    double bufferDpi_=0;
    std::unordered_map<scout::TileKey, Item, scout::TileHash> cache_;
    std::vector<scout::TileKey> desired_;
    std::unordered_set<scout::TileKey,scout::TileHash> pinned_;
    std::vector<scout::PageRenderPlan> visiblePlans_;
    std::unordered_set<int> failed_;
    std::vector<scout::PageSize> rawSizes_, sizes_;
    scout::IndexedLayout layout_;
    uint64_t generation_ = 0, clock_ = 0, frames_ = 0, bitmapDraws_ = 0, stale_ = 0;
    size_t cpuBytes_ = 0, gpuBytes_ = 0;
    int page_ = 0, width_ = 1, height_ = 1, rotation_ = 0;
    bool coverPage_ = false;
    scout::ViewMode mode_ = scout::ViewMode::Single;
    Fit fit_ = Fit::Page;
    PaperTheme paperTheme_ = PaperTheme::Normal;
    PdfSurface* diffPartner_ = nullptr;
    double dpi_ = 1, zoom_ = 1, scale_ = 1.333, x_ = 0, y_ = 0;
    bool dirty_ = true, layoutDirty_ = true, loading_ = false, dark_ = false, stopped_ = false, occluded_ = false;
    bool planDirty_ = true, chromeDirty_ = true, interactionChromeDirty_ = false;
    bool userMoved_ = false, preservePending_ = false, diagnosticsMode_ = false;
    bool smoothEnabled_ = true, animating_ = false, animZoomActive_ = false, animPanActive_ = false;
    double animTargetX_ = 0, animTargetY_ = 0, animTargetZoom_ = 1, animAx_ = -1, animAy_ = -1;
    std::chrono::steady_clock::time_point lastAnimAt_{};
    struct Anchor { int page; double rx, ry, ax, ay; };
    std::optional<Anchor> anchor_;
    std::optional<D2D1_RECT_F> snapshotMarquee_;
    uint64_t snapshotRequest_ = 0;
    std::wstring path_, error_;
    scout::DocumentMetadata metadata_;
    std::chrono::steady_clock::time_point opened_;
    bool firstPaint_ = false;
    double firstPaintMs_ = 0, frameMs_ = 0, maxFrameMs_ = 0;
    scout::InputTiming inputTiming_;
    uint64_t frameAttempts_ = 0, busyPresents_ = 0, frameChromeUpdates_ = 0;
    size_t budget_=scout::PixelCacheLimit;
    size_t visibleBytes_=0,workingSetLimit_=scout::PixelCacheLimit;
    uint64_t searchRequest_=0,outlineRequest_=0,overlayRequestSeq_=0;
    uint32_t searchFlags_=0;
    scout::SearchMatches matches_;
    struct PendingSearch { std::string query; int start = 0; uint32_t flags = 0; };
    std::optional<PendingSearch> pendingSearch_;
    std::wstring searchNotice_;
    scout::PageText pageText_;
    std::unordered_map<int, PageOverlay> overlays_;
    bool textSubmitted_=false, linksSubmitted_=false, fullTextRequested_=false;
    std::vector<scout::OutlineEntry> outline_;
    std::vector<int> backStack_, forwardStack_;
    bool needsPassword_=false,copyAllowed_=false,searching_=false,textEnabled_=false,fileChanged_=false,inactive_=false;
    std::wstring readerStatus_,reloadPath_;
    scout::FileIdentity fileIdentity_;
    std::optional<scout::ReadingState> pendingRestore_;
    unsigned deviceFailures_=0;
    uint64_t lastMemoryTrim_=0;
    LARGE_INTEGER openQpc_{};
    UINT firstPresentId_=0,crispPresentId_=0;
    double firstPresentedMs_=0,crispPresentedMs_=0,firstCrispSubmitMs_=0;
    bool lastFrameCrisp_=false;
    int previewKey_=0,renderScaleKey_=1024;
    size_t nativeTilesDrawn_=0;
    scout::PrintPermission printPermission_=scout::PrintPermission::None;
};
std::string json(std::wstring const& value);
}
