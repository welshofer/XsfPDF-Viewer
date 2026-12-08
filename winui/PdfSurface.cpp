#include "pch.h"
#include "PdfSurface.h"
#include "../src/comparison.h"

namespace xsf {
using namespace scout;
using namespace winrt;
using namespace winrt::Microsoft::UI::Xaml::Controls;
constexpr double BaseScale = 96.0 / 72.0;

namespace {
D2D1_MATRIX_5X4_F paperColorMatrix(PaperTheme theme) {
    if (theme == PaperTheme::Sepia) {
        return D2D1::Matrix5x4F(
            0.95f, 0.0f,  0.0f,  0.0f,
            0.0f,  0.90f, 0.0f,  0.0f,
            0.0f,  0.0f,  0.80f, 0.0f,
            0.0f,  0.0f,  0.0f,  1.0f,
            0.02f, 0.01f, 0.0f,  0.0f);
    }
    // Hue-preserving luminance inversion: maps white -> deep charcoal/midnight, black -> crisp light text,
    // while keeping blue/red/green charts and imagery natural instead of color-inverted negatives.
    const bool midnight = theme == PaperTheme::Midnight;
    const float bgR = midnight ? 0.067f : 0.118f;
    const float bgG = midnight ? 0.075f : 0.122f;
    const float bgB = midnight ? 0.094f : 0.137f;
    const float span = midnight ? 0.80f : 0.77f;
    const float diag = span * (1.0f / 3.0f);
    const float off = -span * (2.0f / 3.0f);
    return D2D1::Matrix5x4F(
        diag, off,  off,  0.0f,
        off,  diag, off,  0.0f,
        off,  off,  diag, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
        bgR + span, bgG + span, bgB + span, 0.0f);
}

D2D1_COLOR_F paperBackingColor(PaperTheme theme) {
    switch (theme) {
    case PaperTheme::Sepia: return D2D1::ColorF(0xf6ecd3);
    case PaperTheme::Dark: return D2D1::ColorF(0x1e1f23);
    case PaperTheme::Midnight: return D2D1::ColorF(0x111318);
    default: return D2D1::ColorF(0xffffff);
    }
}

bool systemAnimationsEnabled() {
    BOOL enabled = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) return enabled != FALSE;
    return true;
}
}

void SharedGraphics::ensure() {
    if (d3d && d2dDevice && dxgiFactory && write) return;
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0,
                                   D3D11_SDK_VERSION, &d3d, nullptr, &d3dContext);
    if (FAILED(hr)) {
        OutputDebugStringW(L"XsfPDF: hardware Direct3D unavailable; using Windows software rendering.\n");
        check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0,
                                       D3D11_SDK_VERSION, &d3d, nullptr, &d3dContext));
    }
    ComPtr<IDXGIDevice> dxgi; check_hresult(d3d.As(&dxgi));
    D2D1_FACTORY_OPTIONS options{};
    check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
                                    &options, reinterpret_cast<void**>(factory.GetAddressOf())));
    check_hresult(factory->CreateDevice(dxgi.Get(), &d2dDevice));
    ComPtr<IDXGIAdapter> adapter; check_hresult(dxgi->GetAdapter(&adapter));
    check_hresult(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory)));
    check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                      reinterpret_cast<IUnknown**>(write.GetAddressOf())));
    ++epoch;
}

void SharedGraphics::discard() {
    write.Reset(); d2dDevice.Reset(); factory.Reset();
    dxgiFactory.Reset(); d3dContext.Reset(); d3d.Reset();
    ++epoch;
}

std::string json(std::wstring const& value) {
    std::string out = "\"";
    for (unsigned char c : utf8(value)) {
        if (c == '\\' || c == '"') out += '\\';
        if (c >= 32) out += static_cast<char>(c);
        else if (c == '\n') out += "\\n";
    }
    return out + '"';
}
PdfSurface::PdfSurface(HWND hwnd, SwapChainPanel panel, std::shared_ptr<SharedGraphics> graphics)
    : panel_(panel), graphics_(graphics ? std::move(graphics) : std::make_shared<SharedGraphics>()),
      renderer_(hwnd), watch_(hwnd), smoothEnabled_(systemAnimationsEnabled()) {}
PdfSurface::~PdfSurface() { stop(); }
void PdfSurface::stop() {
    if (stopped_) return;
    stopped_ = true;
    cancelAnimation();
    resetPageText();
    renderer_.stop();
    clear();
    discardDevice();
}
void PdfSurface::invalidate(bool layout, Update update) {
    layoutDirty_ |= layout; dirty_ = true;
    planDirty_ |= layout || update != Update::Pixels;
    if (update == Update::Interaction) interactionChromeDirty_ = true;
    else if (layout || update != Update::Pixels) chromeDirty_ = true;
    if (requestFrame) requestFrame(update == Update::Interaction && !animating_);
}
void PdfSurface::input() {
    inputTiming_.begin(scout::InputTiming::Clock::now());
}
void PdfSurface::clear() {
    cache_.clear(); desired_.clear(); failed_.clear();
    visiblePlans_.clear();pinned_.clear();visibleBytes_=0;workingSetLimit_=budget_;
    cpuBytes_ = gpuBytes_ = 0;
    lastFrameCrisp_=false;
}
void PdfSurface::rebuildSizesFromRaw() {
    sizes_.resize(rawSizes_.size());
    for (size_t i = 0; i < rawSizes_.size(); ++i)
        sizes_[i] = rotatedSize(rawSizes_[i], rotation_);
    layout_.reset(sizes_);
}
scout::PageSize PdfSurface::currentRawPageSize() const {
    if (page_ >= 0 && page_ < static_cast<int>(rawSizes_.size())) return rawSizes_[page_];
    return {};
}
void PdfSurface::open(std::wstring const& name,const std::string& password,bool preserve) {
    cancelAnimation();
    std::error_code ec;
    const auto full = std::filesystem::absolute(name, ec).lexically_normal().wstring();
    if (ec) { close();error_=wide(ec.message());if(pageTextChanged)pageTextChanged();if(changed)changed();return; }
    if(preserve&&count())pendingRestore_=readingState();
    else if(!preserve)pendingRestore_.reset();
    userMoved_=false;
    preservePending_=preserve;
    if(!preserve)rotation_=0;
    ++generation_; path_ = full; error_.clear(); metadata_={}; loading_ = true;needsPassword_=false;fileChanged_=false;reloadPath_.clear();
    fileIdentity_={};watch_.watch(path_,generation_);
    outline_.clear();matches_.clear();pendingSearch_.reset();searchNotice_.clear();backStack_.clear();forwardStack_.clear();
    ++searchRequest_;++outlineRequest_;++snapshotRequest_;snapshotMarquee_.reset();
    copyAllowed_=searching_=false;readerStatus_.clear();
    rawSizes_.clear(); sizes_.clear(); layout_.reset(); clear();
    page_ = 0; x_ = y_ = 0; anchor_.reset();
    resetPageText();
    opened_ = std::chrono::steady_clock::now(); firstPaint_ = false; firstPaintMs_ = 0;
    QueryPerformanceCounter(&openQpc_);firstPresentId_=crispPresentId_=0;firstPresentedMs_=crispPresentedMs_=firstCrispSubmitMs_=0;
    renderer_.open(generation_, path_,password);
    invalidate(true);
    if (changed) changed();
}
void PdfSurface::close() {
    cancelAnimation();
    ++generation_; renderer_.open(generation_, L"");watch_.watch(L"",generation_);
    inputTiming_.abandon();
    clear(); rawSizes_.clear(); sizes_.clear(); layout_.reset(); path_.clear(); error_.clear(); metadata_={};
    page_ = 0; x_ = y_ = 0; rotation_ = 0; loading_ = false; anchor_.reset();
    userMoved_ = preservePending_ = false;
    matches_.clear();pendingSearch_.reset();searchNotice_.clear();outline_.clear();backStack_.clear();forwardStack_.clear();
    ++searchRequest_;++outlineRequest_;++snapshotRequest_;snapshotMarquee_.reset();
    copyAllowed_=needsPassword_=searching_=fileChanged_=false;
    readerStatus_.clear();pendingRestore_.reset();resetPageText();
    invalidate(true);
    if (changed) changed();
}
void PdfSurface::receive() {
    bool geometry = false, pixels = false, state = false;
    auto results=renderer_.drain();if(results.empty())return;
    auto applyRawBounds=[&](int page, const PageSize& raw) {
        if (page >= 0 && page < count() && !rawSizes_[page].known && raw.known) {
            if (!anchor_) anchor(width_ / 2.0, height_ / 2.0);
            rawSizes_[page] = raw;
            sizes_[page] = rotatedSize(raw, rotation_);
            layout_.update(page, sizes_[page]);
            geometry = true;
        }
    };
    for (auto& result : results) {
        if (result.document != generation_||fileChanged_) { ++stale_; continue; }
        if (result.kind != RenderResult::Kind::Tile && result.kind != RenderResult::Kind::Bounds &&
            result.kind != RenderResult::Kind::Stats && result.kind != RenderResult::Kind::Closed &&
            result.kind != RenderResult::Kind::FileChanged && result.kind != RenderResult::Kind::Snapshot &&
            !(result.kind == RenderResult::Kind::Text && !result.fullText)) state = true;
        switch (result.kind) {
        case RenderResult::Kind::Opened:
            if(result.pageCount<=0) {
                cancel();
                error_=L"Invalid page count from the PDF renderer. Retry to reopen.";
                break;
            }
            rawSizes_.assign(result.pageCount, PageSize{result.size.width, result.size.height, false});
            rawSizes_[0] = result.size;
            rebuildSizesFromRaw();
            loading_ = false; geometry = true;
            copyAllowed_=result.copyAllowed;
            printPermission_=result.printPermission;
            metadata_=std::move(result.metadata);
            renderer_.budget(budget_);
            if(pendingRestore_){auto saved=*pendingRestore_;pendingRestore_.reset();restore(saved);}
            break;
        case RenderResult::Kind::Bounds:
            applyRawBounds(result.key.page, result.size);
            break;
        case RenderResult::Kind::Tile:
            applyRawBounds(result.key.page, result.size);
            if (pinned_.contains(result.key)) { cache(std::move(result)); pixels = true; }
            else ++stale_;
            break;
        case RenderResult::Kind::Snapshot:
            if (result.request == snapshotRequest_ && snapshotReady) snapshotReady(result);
            break;
        case RenderResult::Kind::Error:
            error_ = result.message; loading_ = false;
            if (count()) failed_.insert(result.key.page);
            else if(pageTextChanged)pageTextChanged();
            break;
        case RenderResult::Kind::Password:needsPassword_=true;error_=result.message;loading_=false;if(pageTextChanged)pageTextChanged();break;
        case RenderResult::Kind::WorkerFailed:
            error_=result.message;loading_=searching_=copyAllowed_=false;
            ++searchRequest_;matches_.clear();pendingSearch_.reset();resetPageText();break;
        case RenderResult::Kind::Text:
            applyRawBounds(result.key.page, result.size);
            if(surfaceActive()) {
                // Always cache lightweight overlay data (internal/external links & annotations) for multi-page access
                if(result.key.page>=0&&result.key.page<count()) {
                    auto it=overlays_.find(result.key.page);
                    if(it!=overlays_.end()&&it->second.request==result.request) {
                        it->second.ready=true;
                        it->second.links=result.links;
                        std::erase_if(it->second.links,[n=count()](const auto& l){return l.target<0||l.target>=n;});
                        it->second.externalLinks=result.externalLinks;
                        it->second.annotations=result.annotations;
                    }
                }
                if(pageText_.accept(result,copyAllowed_,count())) {
                    if(result.fullText&&!pageText_.selection().empty())pixels=true;
                    if(pageTextChanged)pageTextChanged();
                }
            }
            break;
        case RenderResult::Kind::Outline:
            if(result.request==outlineRequest_){outline_=std::move(result.outline);readerStatus_=result.message;}break;
        case RenderResult::Kind::Search:
            if(searching_&&result.request==searchRequest_&&result.key.page>=0&&result.key.page<count()) {
                matches_.appendPage(result.key.page,result.boxes,result.snippets);
                if(!result.message.empty())readerStatus_=searchNotice_=result.message;
                if(matches_.full()){renderer_.search("",searchRequest_);searching_=false;readerStatus_=L"Search stopped at 5,000 highlight segments. Refine the query.";}
            }
            break;
        case RenderResult::Kind::SearchDone:
            if(searching_&&result.request==searchRequest_){
                searching_=false;
                if(!result.message.empty())readerStatus_=result.message;
                else readerStatus_=matches_.size()||!searchNotice_.empty()?searchNotice_:L"No matches. Image-only PDFs need a text layer; OCR is not included.";
            }
            break;
        case RenderResult::Kind::FileChanged:case RenderResult::Kind::Stats:break;
        case RenderResult::Kind::Closed: break;
        }
    }
    if (geometry || state || pixels) invalidate(geometry, state || geometry ? Update::State : Update::Pixels);
    textForCurrentPage();
}
void PdfSurface::retry(const std::string& password){renderer_.cancel();open(reloadPath_.empty()?path_:reloadPath_,password,true);}
void PdfSurface::cancel(){
    cancelAnimation();
    renderer_.cancel();loading_=searching_=needsPassword_=copyAllowed_=false;
    error_=L"PDF work cancelled. Retry to reopen.";++searchRequest_;matches_.clear();pendingSearch_.reset();readerStatus_.clear();resetPageText();invalidate(false);
}
bool PdfSurface::stalled() const {
    bool pending=loading_||searching_;
    for(auto const& key:desired_)pending|=!cache_.contains(key);
    return pending&&!needsPassword_&&!renderer_.failed()&&GetTickCount64()-renderer_.lastResponse()>10000;
}
void PdfSurface::inspectFile() {
    for(auto& result:watch_.drain())if(result.generation==generation_) {
        if(result.changed) {
            reloadPath_=result.path;fileChanged_=true;error_=result.message;
            if(count())pendingRestore_=readingState();
            renderer_.cancel();clear();matches_.clear();pendingSearch_.reset();readerStatus_.clear();
            ++searchRequest_;searching_=copyAllowed_=false;resetPageText();invalidate(false);
        }else {fileIdentity_=result.identity;if(!result.message.empty())readerStatus_=result.message;if(identityReady)identityReady();}
    }
    if(changed)changed();
}
void PdfSurface::dropGpuBitmaps() {
    for (auto& [key, item] : cache_) item.bitmap.Reset();
    gpuBytes_ = 0;
}
void PdfSurface::maintenance(bool inactive, bool hiddenTab) {
    MEMORYSTATUSEX memory{sizeof(memory)};GlobalMemoryStatusEx(&memory);
    const bool wasInactive=inactive_;inactive_=inactive;
    if(inactive&&!wasInactive) {
        cancelAnimation();
        inputTiming_.abandon();
        renderer_.request({});renderer_.trim();cache_.clear();cpuBytes_=gpuBytes_=0;resetPageText();
        discardDevice();lastMemoryTrim_=GetTickCount64();
    } else if (hiddenTab && !inactive && gpuBytes_ > 0) {
        // Hidden background tabs release GPU tile bitmaps immediately while keeping fast CPU cache for tab switch.
        dropGpuBitmaps();
        renderer_.trim();
    }
    if(memory.dwMemoryLoad>85&&GetTickCount64()-lastMemoryTrim_>5000) {
        trimCache(true);renderer_.trim();lastMemoryTrim_=GetTickCount64();
    }
    if(!inactive&&wasInactive){textForCurrentPage();invalidate(false);}
    observePresentation();
}
void PdfSurface::onWindowActivated() {
    if (occluded_ && !stopped_) {
        occluded_ = false;
        invalidate(false, Update::Pixels);
    }
}
void PdfSurface::observePresentation() {
    if(firstPresentId_&&(!firstPresentedMs_||(!crispPresentedMs_&&crispPresentId_))&&swap_) {
        DXGI_FRAME_STATISTICS stats{};
        if(SUCCEEDED(swap_->GetFrameStatistics(&stats))&&stats.SyncQPCTime.QuadPart>=openQpc_.QuadPart) {
            LARGE_INTEGER frequency;QueryPerformanceFrequency(&frequency);
            const double ms=(stats.SyncQPCTime.QuadPart-openQpc_.QuadPart)*1000.0/frequency.QuadPart;
            if(stats.PresentCount>=firstPresentId_&&!firstPresentedMs_)firstPresentedMs_=ms;
            if(crispPresentId_&&stats.PresentCount>=crispPresentId_&&!crispPresentedMs_)crispPresentedMs_=ms;
        }
    }
}
void PdfSurface::recoverGraphics(){discardDevice();if(graphics_)graphics_->discard();deviceFailures_=0;invalidate(false);}
void PdfSurface::setBudget(size_t bytes) {
    const auto next=std::clamp(bytes,size_t(4*MiB),size_t(PixelCacheLimit));
    if(next==budget_)return;
    budget_=next;workingSetLimit_=std::max(budget_,visibleBytes_);
    trimCache();renderer_.budget(budget_);invalidate(false);
}
void PdfSurface::setPaperTheme(PaperTheme theme) {
    if (paperTheme_ == theme) return;
    paperTheme_ = theme;
    invalidate(false);
}
void PdfSurface::setDiffPartner(PdfSurface* partner) {
    if (diffPartner_ == partner) return;
    diffPartner_ = partner;
    invalidate(false);
}
void PdfSurface::setSnapshotMarquee(std::optional<D2D1_RECT_F> rect) {
    snapshotMarquee_ = rect;
    invalidate(false, Update::Pixels);
}
void PdfSurface::requestSnapshot(double x0, double y0, double x1, double y1, float dpi) {
    if (!surfaceActive()) return;
    const double cx = (x0 + x1) * 0.5, cy = (y0 + y1) * 0.5;
    int page = hit(cx, cy);
    if (page < 0) page = hit(x0, y0);
    if (page < 0 || page >= count()) return;
    auto p = layout_.find(page);
    if (!p || p->width <= 0) return;
    const double s = p->width / sizes_[page].width;
    auto toRaw = [&](double vx, double vy) {
        const double rx = (vx + x_ - p->x) / s;
        const double ry = (vy + y_ - p->y) / s;
        return unrotatePoint(rx, ry, rawSizes_[page].width, rawSizes_[page].height, rotation_);
    };
    const auto a = toRaw(x0, y0);
    const auto b = toRaw(x1, y1);
    SnapshotRequest req;
    req.page = page;
    req.rotation = rotation_;
    req.x0 = static_cast<float>(std::min(a.first, b.first));
    req.y0 = static_cast<float>(std::min(a.second, b.second));
    req.x1 = static_cast<float>(std::max(a.first, b.first));
    req.y1 = static_cast<float>(std::max(a.second, b.second));
    req.dpi = dpi;
    renderer_.snapshot(++snapshotRequest_, req);
}
void PdfSurface::find(std::wstring query, uint32_t flags) {
    const bool cancelActive=searching_&&!pendingSearch_;
    matches_.clear();readerStatus_.clear();searchNotice_.clear();++searchRequest_;
    searchFlags_=flags;
    pendingSearch_.reset();
    if(cancelActive)renderer_.search("",searchRequest_,0,0);
    searching_=!query.empty()&&count()&&!fileChanged_&&!renderer_.failed();
    if(searching_) {
        int start=page_;
        if(layoutDirty_)rebuild();
        const auto visible=layout_.visible(x_,y_,width_,height_);
        if(!visible.empty()&&std::none_of(visible.begin(),visible.end(),[&](const auto& p){return p.page==page_;}))
            start=visible.front().page;
        pendingSearch_=PendingSearch{utf8(query),start,flags};
    }
    invalidate(false);
}
void PdfSurface::nextMatch(int direction) {
    jumpMatch(searchRequest_,matches_.next(direction));
}
void PdfSurface::jumpMatch(uint64_t request,int index) {
    if(request!=searchRequest_)return;
    const auto* hit=matches_.choose(index);if(!hit)return;
    const auto page=hit->page;
    const auto box=rotateTextBox(hit->first,rawSizes_[page].width,rawSizes_[page].height,rotation_);
    navigate(page);
    rebuild();
    if(auto p=layout_.find(page)) {
        const double s=p->width/sizes_[page].width;
        pan(p->x+box.x0*s-width_/2.0,p->y+box.y0*s-height_/2.0);
    }
}
void PdfSurface::requestOutline(){renderer_.outline(++outlineRequest_);}
void PdfSurface::resetPageText() {
    pageText_.reset();overlays_.clear();textSubmitted_=false;linksSubmitted_=false;fullTextRequested_=false;if(pageTextChanged)pageTextChanged();
}
bool PdfSurface::surfaceActive() const {
    return !stopped_&&!inactive_&&!fileChanged_&&!renderer_.failed()&&count()>0;
}
bool PdfSurface::textAvailable() const {
    return surfaceActive()&&(textEnabled_||fullTextRequested_||pageText_.ready());
}
void PdfSurface::textForCurrentPage(bool submit) {
    if(!surfaceActive())return;
    if(pageText_.page()!=page_) {
        pageText_.reset(generation_,page_);textSubmitted_=false;linksSubmitted_=false;fullTextRequested_=false;
        if(pageTextChanged)pageTextChanged();
    }
    if(submit) {
        if((textEnabled_||fullTextRequested_)&&!textSubmitted_) {
            renderer_.text(page_,pageText_.request(),true);
            textSubmitted_=true;linksSubmitted_=true;
        } else if(!linksSubmitted_&&mode_!=ViewMode::Grid) {
            renderer_.text(page_,pageText_.linksRequest(),false);
            linksSubmitted_=true;
        }
        // Populate lightweight overlays (links + annotations) for all other visible pages (e.g. Two-Up right page)
        if(mode_!=ViewMode::Grid) {
            for(const auto& plan:visiblePlans_) {
                const int p=plan.frame.page;
                if(p==page_||p<0||p>=count()||failed_.contains(p))continue;
                if(!overlays_.contains(p)) {
                    if(overlays_.size()>=16)overlays_.erase(overlays_.begin());
                    const uint64_t req=++overlayRequestSeq_+0x40000000ULL;
                    overlays_.emplace(p,PageOverlay{req,false,{},{},{}});
                    renderer_.text(p,req,false);
                }
            }
        }
    }
}
void PdfSurface::enablePageText(bool enable) {
    textEnabled_=enable;
    if(enable){textForCurrentPage(true);invalidate(false);}
}
void PdfSurface::requestFullText() {
    if(!surfaceActive())return;
    fullTextRequested_=true;
    textForCurrentPage(true);
}
void PdfSurface::clearSelection(){pageText_.clearSelection();invalidate(false);}
bool PdfSurface::pointerToRawPage(double x,double y,int& outPage,double& outPx,double& outPy) const {
    const int page=hit(x,y);if(page<0||page>=count())return false;
    auto p=layout_.find(page);if(!p||p->width<=0)return false;
    const double s=p->width/sizes_[page].width;
    const double rx=(x+x_-p->x)/s,ry=(y+y_-p->y)/s;
    const auto [px,py]=unrotatePoint(rx,ry,rawSizes_[page].width,rawSizes_[page].height,rotation_);
    outPage=page;outPx=px;outPy=py;return true;
}
void PdfSurface::selectText(double x,double y,bool start) {
    if(start)clearSelection();
    if(!surfaceActive()||!copyAllowed_)return;
    int page=-1;double px=0,py=0;
    if(!pointerToRawPage(x,y,page,px,py))return;
    if(page!=page_){if(!start)return;select(page);}
    textForCurrentPage();
    requestFullText();
    pageText_.select(px,py,start);invalidate(false);
}
void PdfSurface::selectWord(double x,double y) {
    if(!surfaceActive()||!copyAllowed_)return;
    int page=-1;double px=0,py=0;
    if(!pointerToRawPage(x,y,page,px,py))return;
    if(page!=page_)select(page);
    textForCurrentPage();
    requestFullText();
    pageText_.selectWord(px,py);invalidate(false);
}
void PdfSurface::selectLine(double x,double y) {
    if(!surfaceActive()||!copyAllowed_)return;
    int page=-1;double px=0,py=0;
    if(!pointerToRawPage(x,y,page,px,py))return;
    if(page!=page_)select(page);
    textForCurrentPage();
    requestFullText();
    pageText_.selectLine(px,py);invalidate(false);
}
void PdfSurface::selectAll() {
    if(!surfaceActive()||!copyAllowed_)return;
    textForCurrentPage();
    requestFullText();
    pageText_.selectAll();invalidate(false);
}
size_t PdfSurface::copySelection(const std::function<void(const std::wstring&)>& write) const {
    if(!surfaceActive()||!copyAllowed_||pageText_.page()!=page_)return 0;
    return pageText_.copyTo(write);
}
bool PdfSurface::hitTextAt(double x,double y) const {
    if(!surfaceActive()||!copyAllowed_||mode_==ViewMode::Grid)return false;
    int page=-1;double px=0,py=0;
    if(!pointerToRawPage(x,y,page,px,py)||page!=pageText_.page())return false;
    return pageText_.hitGlyph(px,py);
}
int PdfSurface::linkAt(double x,double y) const {
    if(!surfaceActive()||mode_==ViewMode::Grid)return -1;
    int page=-1;double px=0,py=0;
    if(!pointerToRawPage(x,y,page,px,py))return -1;
    if(page==pageText_.page()) {
        for(const auto& b:pageText_.links())
            if(px>=b.x0&&px<=b.x1&&py>=b.y0&&py<=b.y1)return b.target;
    } else if(auto it=overlays_.find(page);it!=overlays_.end()&&it->second.ready) {
        for(const auto& b:it->second.links)
            if(px>=b.x0&&px<=b.x1&&py>=b.y0&&py<=b.y1)return b.target;
    }
    return -1;
}
std::wstring PdfSurface::externalLinkAt(double x,double y) const {
    if(!surfaceActive()||mode_==ViewMode::Grid)return {};
    int page=-1;double px=0,py=0;
    if(!pointerToRawPage(x,y,page,px,py))return {};
    if(page==pageText_.page()) {
        for(const auto& b:pageText_.externalLinks())
            if(px>=b.x0&&px<=b.x1&&py>=b.y0&&py<=b.y1)return b.uri;
    } else if(auto it=overlays_.find(page);it!=overlays_.end()&&it->second.ready) {
        for(const auto& b:it->second.externalLinks)
            if(px>=b.x0&&px<=b.x1&&py>=b.y0&&py<=b.y1)return b.uri;
    }
    return {};
}
std::optional<scout::PageAnnotation> PdfSurface::annotationAt(double x,double y) const {
    if(!surfaceActive()||mode_==ViewMode::Grid)return {};
    int page=-1;double px=0,py=0;
    if(!pointerToRawPage(x,y,page,px,py))return {};
    if(page==pageText_.page()) {
        for(const auto& a:pageText_.annotations())
            if(px>=a.x0&&px<=a.x1&&py>=a.y0&&py<=a.y1)return a;
    } else if(auto it=overlays_.find(page);it!=overlays_.end()&&it->second.ready) {
        for(const auto& a:it->second.annotations)
            if(px>=a.x0&&px<=a.x1&&py>=a.y0&&py<=a.y1)return a;
    }
    return {};
}
bool PdfSurface::followLink(double x,double y) {
    if(!surfaceActive()||mode_==ViewMode::Grid)return false;
    int page=-1;double px=0,py=0;
    if(!pointerToRawPage(x,y,page,px,py))return false;
    if(page==pageText_.page()) {
        const auto req=pageText_.ready()?pageText_.request():pageText_.linksRequest();
        for(size_t i=0;i<pageText_.links().size();++i) {
            const auto& b=pageText_.links()[i];
            if(px>=b.x0&&px<=b.x1&&py>=b.y0&&py<=b.y1)return invokeLink(req,i);
        }
    } else if(auto it=overlays_.find(page);it!=overlays_.end()&&it->second.ready) {
        for(const auto& b:it->second.links) {
            if(px>=b.x0&&px<=b.x1&&py>=b.y0&&py<=b.y1&&b.target>=0&&b.target<count()) {
                destination(b.target);
                return true;
            }
        }
    }
    return false;
}
bool PdfSurface::invokeLink(uint64_t request,size_t index) {
    if(!surfaceActive()||pageText_.page()!=page_)return false;
    const int target=pageText_.linkTarget(request,index);
    if(target<0||target>=count())return false;
    destination(target);return true;
}
void PdfSurface::back() {
    if(backStack_.empty())return;
    if(forwardStack_.size()==64)forwardStack_.erase(forwardStack_.begin());
    forwardStack_.push_back(page_);
    const int p=backStack_.back();backStack_.pop_back();
    navigate(p);
}
void PdfSurface::forward() {
    if(forwardStack_.empty())return;
    if(backStack_.size()==64)backStack_.erase(backStack_.begin());
    backStack_.push_back(page_);
    const int p=forwardStack_.back();forwardStack_.pop_back();
    navigate(p);
}
void PdfSurface::destination(int page) {
    if(backStack_.size()==64)backStack_.erase(backStack_.begin());
    backStack_.push_back(page_);
    forwardStack_.clear();
    navigate(page);
}
scout::ReadingState PdfSurface::readingState() const {
    ReadingState state;state.identity=fileIdentity_;state.page=page_;state.mode=static_cast<int>(mode_);state.fit=static_cast<int>(fit_);state.zoom=zoom_;state.rotation=rotation_;
    if(auto r=layout_.find(page_)){state.rx=(x_-r->x)/r->width;state.ry=(y_-r->y)/r->height;}return state;
}
void PdfSurface::restore(const ReadingState& state) {
    cancelAnimation();
    if(!count()){pendingRestore_=state;return;}
    const int rot = normalizeRotation(state.rotation);
    if (rot != rotation_) {
        rotation_ = rot;
        if (!rawSizes_.empty()) rebuildSizesFromRaw();
    }
    page_=std::clamp(state.page,0,count()-1);mode_=static_cast<ViewMode>(state.mode);fit_=static_cast<Fit>(state.fit);zoom_=state.zoom;
    anchor_=Anchor{page_,state.rx,state.ry,0,0};textForCurrentPage();invalidate(true);
}
void PdfSurface::applyLinkedPage(int page) {
    if(page_==page)return;
    cancelAnimation();
    page_=page;anchor_.reset();dirty_=layoutDirty_=planDirty_=chromeDirty_=true;
    textForCurrentPage();
}
void PdfSurface::applyLinkedView(PdfSurface& source) {
    if(source.layoutDirty_)source.rebuild();
    if(rotation_!=source.rotation_) {
        rotation_=source.rotation_;
        if(!rawSizes_.empty())rebuildSizesFromRaw();
        dirty_=layoutDirty_=planDirty_=chromeDirty_=true;
    }
    if(fit_!=source.fit_||(source.fit_==Fit::None&&zoom_!=source.zoom_)) {
        fit_=source.fit_;zoom_=source.zoom_;dirty_=layoutDirty_=planDirty_=chromeDirty_=true;
    }
    if(layoutDirty_)rebuild();
    const double x=linkedScroll(source.x_,source.extentWidth()-source.width_,extentWidth()-width_);
    const double y=linkedScroll(source.y_,source.extentHeight()-source.height_,extentHeight()-height_);
    if(x!=x_||y!=y_){x_=x;y_=y;dirty_=planDirty_=chromeDirty_=true;}
}
void PdfSurface::anchor(double ax, double ay) {
    const int p = hit(ax, ay);
    if (const auto* r = layout_.find(p >= 0 ? p : page_))
        anchor_ = Anchor{r->page, (x_ + ax - r->x) / r->width, (y_ + ay - r->y) / r->height, ax, ay};
}
void PdfSurface::resize(int w, int h, double dpi) {
    w = std::max(1, w); h = std::max(1, h);
    if (width_ == w && height_ == h && dpi_ == dpi) return;
    cancelAnimation();
    if (!anchor_) anchor(width_ / 2.0, height_ / 2.0);
    width_ = w; height_ = h; dpi_ = dpi;
    if (anchor_) { anchor_->ax = w / 2.0; anchor_->ay = h / 2.0; }
    invalidate(true);
}
void PdfSurface::setMode(ViewMode value) {
    if (value == mode_) return;
    cancelAnimation();
    userMoved_ = true;
    input();
    const bool fromGrid = mode_ == ViewMode::Grid;
    mode_ = value;
    if (mode_ == ViewMode::Grid) { fit_ = Fit::None; zoom_ = 1; }
    else if (fromGrid || fit_ != Fit::None) fit_ = mode_ == ViewMode::Scroll ? Fit::Width : Fit::Page;
    anchor_ = Anchor{page_, 0, 0, 20 * dpi_, 20 * dpi_};
    invalidate(true);
}
void PdfSurface::setRotation(int degrees) {
    const int normalized = normalizeRotation(degrees);
    if (normalized == rotation_) return;
    cancelAnimation();
    userMoved_ = true;
    if (viewInput) viewInput(false);
    input();
    rotation_ = normalized;
    if (!rawSizes_.empty()) rebuildSizesFromRaw();
    if (count()) anchor_ = Anchor{page_, 0.5, 0.5, width_ / 2.0, height_ / 2.0};
    invalidate(true);
}
void PdfSurface::rotate(int deltaDegrees) {
    if (!count()) return;
    setRotation(rotation_ + deltaDegrees);
}
void PdfSurface::setCoverPage(bool cover) {
    if (coverPage_ == cover) return;
    cancelAnimation();
    coverPage_ = cover;
    if (count() && mode_ == ViewMode::TwoUp) {
        userMoved_ = true;
        input();
        anchor_ = Anchor{page_, 0, 0, 20 * dpi_, 20 * dpi_};
        invalidate(true);
    }
}
void PdfSurface::cancelAnimation() {
    animating_ = animZoomActive_ = animPanActive_ = false;
}
void PdfSurface::smoothPanBy(double dx, double dy) {
    if (!count()) return;
    if (!smoothEnabled_ || diagnosticsMode_) { pan(x_ + dx, y_ + dy); return; }
    userMoved_ = true;
    if (viewInput) viewInput(false);
    const double baseX = animPanActive_ ? animTargetX_ : x_;
    const double baseY = animPanActive_ ? animTargetY_ : y_;
    animTargetX_ = std::clamp(baseX + dx, 0.0, std::max(0.0, layout_.width - width_));
    animTargetY_ = std::clamp(baseY + dy, 0.0, std::max(0.0, layout_.height - height_));
    animPanActive_ = true;
    if (!animating_) { animating_ = true; lastAnimAt_ = std::chrono::steady_clock::now(); }
    invalidate(false, Update::Interaction);
}
void PdfSurface::smoothZoomBy(double factor, double ax, double ay) {
    if (!count()) return;
    if (!smoothEnabled_ || diagnosticsMode_) { setZoom(zoom_ * factor, ax, ay); return; }
    userMoved_ = true;
    if (viewInput) viewInput(false);
    const double baseZoom = animZoomActive_ ? animTargetZoom_ : zoom_;
    animTargetZoom_ = std::clamp(baseZoom * factor, mode_ == ViewMode::Grid ? 0.5 : 0.01, mode_ == ViewMode::Grid ? 2.4 : 16.0);
    animAx_ = ax; animAy_ = ay;
    animZoomActive_ = true;
    animPanActive_ = false;
    if (!animating_) { animating_ = true; lastAnimAt_ = std::chrono::steady_clock::now(); }
    invalidate(true, Update::Interaction);
}
bool PdfSurface::stepAnimation() {
    if (!animating_) return false;
    const auto now = std::chrono::steady_clock::now();
    const double dt = std::clamp(std::chrono::duration<double>(now - lastAnimAt_).count(), 0.004, 0.05);
    lastAnimAt_ = now;
    const double alpha = 1.0 - std::exp(-dt * 20.0);
    bool keepGoing = false;
    if (animZoomActive_) {
        const double diff = animTargetZoom_ - zoom_;
        const double nextZoom = std::abs(diff) <= std::max(0.002, zoom_ * 0.004) ? animTargetZoom_ : zoom_ + diff * alpha;
        if (!anchor_) anchor(animAx_ < 0 ? width_ / 2.0 : animAx_, animAy_ < 0 ? height_ / 2.0 : animAy_);
        fit_ = Fit::None;
        zoom_ = nextZoom;
        layoutDirty_ = planDirty_ = interactionChromeDirty_ = true;
        if (nextZoom == animTargetZoom_) animZoomActive_ = false;
        else keepGoing = true;
    }
    if (animPanActive_) {
        const double dx = animTargetX_ - x_;
        const double dy = animTargetY_ - y_;
        const bool doneX = std::abs(dx) < 0.75;
        const bool doneY = std::abs(dy) < 0.75;
        x_ = doneX ? animTargetX_ : x_ + dx * alpha;
        y_ = doneY ? animTargetY_ : y_ + dy * alpha;
        clamp();
        anchor_.reset();
        planDirty_ = interactionChromeDirty_ = true;
        if (mode_ == ViewMode::Scroll) {
            double best = -1;
            for (const auto& r : layout_.visible(x_, y_, width_, height_)) {
                const double area = std::max(0.0, std::min(r.bottom(), y_ + height_) - std::max(r.y, y_));
                if (area > best) { best = area; page_ = r.page; }
            }
        }
        textForCurrentPage();
        if (doneX && doneY) animPanActive_ = false;
        else keepGoing = true;
    }
    if (!keepGoing) animating_ = false;
    return keepGoing;
}
void PdfSurface::setZoom(double value, double ax, double ay) {
    if (!count()) return;
    cancelAnimation();
    userMoved_ = true;
    if(viewInput)viewInput(false);
    input();
    if (!anchor_) anchor(ax < 0 ? width_ / 2.0 : ax, ay < 0 ? height_ / 2.0 : ay);
    fit_ = Fit::None;
    zoom_ = std::clamp(value, mode_ == ViewMode::Grid ? 0.5 : 0.01, mode_ == ViewMode::Grid ? 2.4 : 16.0);
    invalidate(true, Update::Interaction);
}
void PdfSurface::setFit(Fit value) {
    cancelAnimation();
    userMoved_ = true;
    if(viewInput)viewInput(false);
    input();
    if (mode_ == ViewMode::Grid) setMode(value == Fit::Width ? ViewMode::Scroll : ViewMode::Single);
    fit_ = value;
    anchor_.reset(); x_ = y_ = 0;
    invalidate(true);
}
void PdfSurface::navigate(int p) {
    if (!count()) return;
    cancelAnimation();
    userMoved_ = true;
    if(viewInput)viewInput(true);
    input();
    page_ = std::clamp(p, 0, count() - 1);
    anchor_ = Anchor{page_, 0, 0, 20 * dpi_, 20 * dpi_};
    invalidate(true);
    textForCurrentPage();
}
void PdfSurface::stepPage(int direction) {
    if (!count() || !direction) return;
    if (mode_ == ViewMode::TwoUp) {
        const auto [first, last] = twoUpSpread(page_, count(), coverPage_);
        if (direction > 0) {
            if (last < count()) navigate(last);
        } else {
            if (first > 0) navigate(coverPage_ && first == 1 ? 0 : std::max(0, first - 2));
        }
        return;
    }
    navigate(page_ + (direction > 0 ? 1 : -1));
}
void PdfSurface::select(int p) {
    if (!count()) return;
    cancelAnimation();
    userMoved_ = true;
    input(); page_ = std::clamp(p, 0, count() - 1); invalidate(false);textForCurrentPage();
}
void PdfSurface::clamp() {
    x_ = std::clamp(x_, 0.0, std::max(0.0, layout_.width - width_));
    y_ = std::clamp(y_, 0.0, std::max(0.0, layout_.height - height_));
}
void PdfSurface::pan(double x, double y) {
    if (!count()) return;
    cancelAnimation();
    userMoved_ = true;
    if(viewInput)viewInput(false);
    input(); x_ = x; y_ = y; clamp(); anchor_.reset();
    if (mode_ == ViewMode::Scroll) {
        double best = -1;
        for (const auto& r : layout_.visible(x_, y_, width_, height_)) {
            const double area = std::max(0.0, std::min(r.bottom(), y_ + height_) - std::max(r.y, y_));
            if (area > best) { best = area; page_ = r.page; }
        }
    }
    textForCurrentPage();
    invalidate(false, Update::Interaction);
}
int PdfSurface::hit(double x, double y) const {
    for (const auto& r : layout_.visible(x_, y_, width_, height_))
        if (r.x <= x_ + x && r.right() >= x_ + x && r.y <= y_ + y && r.bottom() >= y_ + y) return r.page;
    return -1;
}
void PdfSurface::rebuild() {
    if (count() && fit_ != Fit::None && mode_ != ViewMode::Grid) {
        const auto [first, last] = mode_ == ViewMode::TwoUp
            ? twoUpSpread(page_, count(), coverPage_)
            : std::pair<int, int>{page_, std::min(page_ + 1, count())};
        double w = sizes_[first].width, h = sizes_[first].height;
        const bool pair = (last - first) == 2;
        if (pair) { w += sizes_[first + 1].width; h = std::max<double>(h, sizes_[first + 1].height); }
        const double sx = (width_ - (pair ? 60 : 40) * dpi_) / w;
        const double sy = (height_ - 40 * dpi_) / h;
        zoom_ = std::clamp((fit_ == Fit::Page ? std::min(sx, sy) : sx) / (BaseScale * dpi_), 0.01, 16.0);
    }
    scale_ = std::max(1.0 / 1024, std::floor(zoom_ * BaseScale * dpi_ * 1024) / 1024);
    layout_.build(sizes_, mode_, page_, width_, height_, scale_, dpi_, coverPage_);
    if (anchor_) {
        if (const auto* r = layout_.find(anchor_->page)) {
            x_ = r->x + r->width * anchor_->rx - anchor_->ax;
            y_ = r->y + r->height * anchor_->ry - anchor_->ay;
        }
        anchor_.reset();
    }
    clamp(); layoutDirty_ = false;
}
void PdfSurface::schedule() {
    desired_.clear();pinned_.clear();visibleBytes_=0;
    if (planDirty_) {
        visiblePlans_.clear();
        for (const auto& page : layout_.visible(x_, y_, width_, height_))
            visiblePlans_.push_back(planPagePixels(page,sizes_[page.page],x_,y_,width_,height_,rotation_));
        planDirty_ = false;
    }
    previewKey_=mode_==ViewMode::Grid?-128:0;
    renderScaleKey_=static_cast<int>(scale_*1024);
    auto add=[&](TileKey key) {
        if(pinned_.insert(key).second) {
            desired_.push_back(key);visibleBytes_+=tilePixelBytes(key,sizes_[key.page]);
        }
    };
    for(const auto& plan:visiblePlans_) {
        if(!failed_.contains(plan.frame.page)) {
            if(!pageComplete(plan,true))add({plan.frame.page,previewKey_,0,0,rotation_});
            for(auto key:plan.tiles)add(key);
        }
    }
    workingSetLimit_=std::max(budget_,visibleBytes_);
    if (!visiblePlans_.empty())
        for (int p : {visiblePlans_.front().frame.page - 1, visiblePlans_.back().frame.page + 1}) {
            const TileKey key{p,previewKey_,0,0,rotation_};
            if(p>=0&&p<count()&&!failed_.contains(p)&&visibleBytes_+tilePixelBytes(key,sizes_[p])<=budget_)add(key);
        }
    trimCache();
    std::vector<TileKey> missing;
    for (const auto& key : desired_) if (!cache_.contains(key)&&missing.size()<256) missing.push_back(key);
    renderer_.request(missing);
}
bool PdfSurface::pageComplete(const PageRenderPlan& plan,bool uploaded) const {
    if(plan.tiles.empty()||failed_.contains(plan.frame.page))return false;
    for(auto key:plan.tiles) {
        auto it=cache_.find(key);
        if(it==cache_.end()||(uploaded&&!it->second.bitmap))return false;
    }
    return true;
}
void PdfSurface::trimCache(bool discardOptional) {
    while(!cache_.empty()&&(discardOptional||cpuBytes_>workingSetLimit_)) {
        auto oldest=cache_.end();
        for(auto it=cache_.begin();it!=cache_.end();++it)
            if(!pinned_.contains(it->first)&&(oldest==cache_.end()||it->second.used<oldest->second.used))oldest=it;
        if(oldest==cache_.end())break;
        cpuBytes_-=oldest->second.tile.pixels.size();
        if(oldest->second.bitmap)gpuBytes_-=oldest->second.tile.pixels.size();
        cache_.erase(oldest);
    }
}
void PdfSurface::cache(RenderResult result) {
    if (cache_.contains(result.key)) return;
    cpuBytes_ += result.pixels.size();
    const auto key = result.key;
    cache_.emplace(key, Item{std::move(result), {}, ++clock_});
    trimCache();
}
void PdfSurface::createDevice() {
    graphics_->ensure();
    deviceEpoch_ = graphics_->epoch;
    check_hresult(graphics_->d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &target_));
    target_->SetDpi(96, 96);
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = width_; desc.Height = height_; desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1; desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2; desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.Scaling = DXGI_SCALING_STRETCH; desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    check_hresult(graphics_->dxgiFactory->CreateSwapChainForComposition(graphics_->d3d.Get(), &desc, nullptr, &swap_));
    check_hresult(panel_.as<ISwapChainPanelNative>()->SetSwapChain(swap_.Get()));
    check_hresult(target_->CreateSolidColorBrush(D2D1::ColorF(0x263547), &brush_));
    target_->CreateEffect(CLSID_D2D1ColorMatrix, &paperEffect_);
    target_->CreateEffect(CLSID_D2D1Blend, &diffBlend_);
    target_->CreateEffect(CLSID_D2D1ColorMatrix, &diffHighlight_);
    createTarget();
}
void PdfSurface::createTarget() {
    target_->SetTarget(nullptr); backBuffer_.Reset();
    diffBeforeBuf_.Reset(); diffAfterBuf_.Reset();
    if (bufferWidth_ || bufferHeight_) {
        graphics_->d3dContext->ClearState(); graphics_->d3dContext->Flush();
        check_hresult(swap_->ResizeBuffers(2, width_, height_, DXGI_FORMAT_B8G8R8A8_UNORM, 0));
    }
    ComPtr<IDXGISurface> surface; check_hresult(swap_->GetBuffer(0, IID_PPV_ARGS(&surface)));
    const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    check_hresult(target_->CreateBitmapFromDxgiSurface(surface.Get(), &properties, &backBuffer_));
    target_->SetTarget(backBuffer_.Get());
    ComPtr<IDXGISwapChain2> scaledSwap;
    check_hresult(swap_.As(&scaledSwap));
    const DXGI_MATRIX_3X2_F matrix{static_cast<float>(1/dpi_),0,0,static_cast<float>(1/dpi_),0,0};
    check_hresult(scaledSwap->SetMatrixTransform(&matrix));
    label_.Reset();
    check_hresult(graphics_->write->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, static_cast<float>(11.5*dpi_), L"en-us", &label_));
    label_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    label_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    bufferWidth_ = width_; bufferHeight_ = height_; bufferDpi_ = dpi_;
}
void PdfSurface::discardDevice() {
    if (panel_ && FAILED(panel_.as<ISwapChainPanelNative>()->SetSwapChain(nullptr)))
        OutputDebugStringW(L"XsfPDF: failed to detach the graphics surface.\n");
    dropGpuBitmaps();
    paperEffect_.Reset(); diffBlend_.Reset(); diffHighlight_.Reset();
    diffBeforeBuf_.Reset(); diffAfterBuf_.Reset();
    label_.Reset(); brush_.Reset(); backBuffer_.Reset(); target_.Reset(); swap_.Reset();
    bufferWidth_ = bufferHeight_ = 0; bufferDpi_ = 0; deviceEpoch_ = 0;
}

void PdfSurface::paintPagesToTarget(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* brush, size_t& uploaded, bool& retry, bool& drew,
                                    bool& nativeAlreadyCached, bool allowEffects, bool drawChrome) {
    const auto rect = [](double x, double y, double w, double h) {
        return D2D1::RectF(static_cast<float>(x), static_cast<float>(y), static_cast<float>(x+w), static_cast<float>(y+h));
    };
    const bool usePaperEffect = allowEffects && paperTheme_ != PaperTheme::Normal && paperEffect_;
    if (usePaperEffect) {
        const auto m = paperColorMatrix(paperTheme_);
        paperEffect_->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, m);
        paperEffect_->SetValue(D2D1_COLORMATRIX_PROP_CLAMP_OUTPUT, TRUE);
    }
    const D2D1_COLOR_F pageFill = allowEffects ? paperBackingColor(paperTheme_) : D2D1::ColorF(0xffffff);

    for (const auto& plan : visiblePlans_) {
        const auto& page = plan.frame;
        const double x = page.x, y = page.y;
        if (drawChrome) {
            // Soft multi-layer elevation shadow strictly outside the page rect (zero interior pixel bleed).
            const double d = dpi_;
            struct ShadowStep { double expand, dy, rad; float alpha; };
            const ShadowStep steps[] = {
                {1.0, 2.0, 2.0, dark_ ? 0.24f : 0.06f},
                {3.0, 5.0, 4.0, dark_ ? 0.18f : 0.045f},
                {6.0, 9.0, 6.0, dark_ ? 0.12f : 0.03f},
                {10.0, 14.0, 9.0, dark_ ? 0.07f : 0.018f}
            };
            const UINT32 shadowRgb = dark_ ? 0x000000 : 0x0f172a;
            for (const auto& st : steps) {
                brush->SetColor(D2D1::ColorF(shadowRgb, st.alpha));
                const auto sr = rect(x - st.expand * d, y + (st.dy - st.expand * 0.5) * d,
                                     page.width + st.expand * 2.0 * d, page.height + st.expand * 2.0 * d);
                dc->FillRoundedRectangle(D2D1::RoundedRect(sr, static_cast<float>(st.rad * d), static_cast<float>(st.rad * d)), brush);
            }
        }
        brush->SetColor(pageFill);
        dc->FillRectangle(rect(x, y, page.width, page.height), brush);
        dc->PushAxisAlignedClip(rect(x, y, page.width, page.height), D2D1_ANTIALIAS_MODE_ALIASED);
        auto draw = [&](TileKey const& key, bool fallback) {
            auto it = cache_.find(key); if (it == cache_.end()) return;
            auto& item = it->second; const auto& tile = item.tile;
            if (!item.bitmap) {
                if (fallback) return;
                if (uploaded >= 4 * MiB) { retry = true; return; }
                if (gpuBytes_ + tile.pixels.size() > workingSetLimit_) {
                    for (auto& [otherKey, other] : cache_) {
                        if (other.bitmap && !pinned_.contains(otherKey)) {
                            gpuBytes_ -= other.tile.pixels.size(); other.bitmap.Reset();
                            if (gpuBytes_ + tile.pixels.size() <= workingSetLimit_) break;
                        }
                    }
                }
                if (gpuBytes_ + tile.pixels.size() > workingSetLimit_) {
                    error_ = L"Not enough graphics memory to display this view at full resolution. No reduced-resolution substitute is used.";
                    chromeDirty_ = true;
                    return;
                }
                check_hresult(dc->CreateBitmap(D2D1::SizeU(tile.width, tile.height), tile.pixels.data(), tile.width*4,
                    D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
                    &item.bitmap));
                gpuBytes_ += tile.pixels.size(); uploaded += tile.pixels.size();
            }
            item.used = ++clock_;
            const D2D1_RECT_F dest = key.preview()
                ? rect(x, y, page.width, page.height)
                : [&]() {
                    const double ratio = (plan.scale / 1024.0) / tile.scale;
                    return rect(x + tile.x * ratio, y + tile.y * ratio, tile.width * ratio, tile.height * ratio);
                }();
            if (usePaperEffect) {
                paperEffect_->SetInput(0, item.bitmap.Get());
                const auto src = D2D1::RectF(0, 0, static_cast<float>(tile.width), static_cast<float>(tile.height));
                D2D1_MATRIX_3X2_F savedTransform;
                dc->GetTransform(&savedTransform);
                const float sx = (dest.right - dest.left) / std::max(1.0f, src.right);
                const float sy = (dest.bottom - dest.top) / std::max(1.0f, src.bottom);
                dc->SetTransform(D2D1::Matrix3x2F::Scale(sx, sy) * D2D1::Matrix3x2F::Translation(dest.left, dest.top) * savedTransform);
                dc->DrawImage(paperEffect_.Get(), D2D1::Point2F(0, 0), src,
                    (fallback || key.preview()) ? D2D1_INTERPOLATION_MODE_LINEAR : D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
                dc->SetTransform(savedTransform);
                if (!key.preview() && !fallback) ++nativeTilesDrawn_;
            } else {
                if (key.preview()) dc->DrawBitmap(item.bitmap.Get(), dest);
                else {
                    dc->DrawBitmap(item.bitmap.Get(), dest,
                        1.0f, fallback ? D2D1_BITMAP_INTERPOLATION_MODE_LINEAR : D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
                    if (!fallback) ++nativeTilesDrawn_;
                }
            }
            ++bitmapDraws_; drew = true;
        };
        if (!pageComplete(plan, true)) {
            nativeAlreadyCached = false;
            const TileKey previewTile{page.page, previewKey_, 0, 0, rotation_};
            if (!cache_.contains(previewTile))
                for (auto const& [key, item] : cache_)
                    if (key.page == page.page && key.rotation == rotation_ && key.preview() && item.bitmap) { draw(key, true); break; }
            draw(previewTile, false);
            double distance = 1e30;
            std::vector<TileKey> nearest;
            for (auto const& [key, item] : cache_)
                if (key.page == page.page && key.rotation == rotation_ && !key.preview() && item.bitmap && key.scale != plan.scale) {
                    const double ratio = (plan.scale / 1024.0) / item.tile.scale;
                    if (x + (item.tile.x + item.tile.width) * ratio <= 0 || x + item.tile.x * ratio >= width_ ||
                        y + (item.tile.y + item.tile.height) * ratio <= 0 || y + item.tile.y * ratio >= height_) continue;
                    const double d = std::max(ratio, 1 / ratio);
                    if (d < distance) { nearest.clear(); distance = d; }
                    if (d == distance && (nearest.empty() || key.scale == nearest.front().scale)) nearest.push_back(key);
                }
            for (auto key : nearest) draw(key, true);
        }
        for (auto key : plan.tiles) draw(key, false);

        if (drawChrome) {
            const double scale = page.width / sizes_[page.page].width;
            const float rad = static_cast<float>(2.5 * dpi_);
            if (const auto* group = matches_.onPage(page.page)) {
                for (const auto& segment : group->segments) {
                    const auto b = rotateTextBox(segment.box, rawSizes_[page.page].width, rawSizes_[page.page].height, rotation_);
                    const bool active = segment.match == matches_.active();
                    const auto rr = D2D1::RoundedRect(rect(x + b.x0 * scale - 1, y + b.y0 * scale - 1,
                        (b.x1 - b.x0) * scale + 2, (b.y1 - b.y0) * scale + 2), rad, rad);
                    brush->SetColor(D2D1::ColorF(active ? 0xf59e0b : 0xfacc15, active ? 0.42f : 0.32f));
                    dc->FillRoundedRectangle(rr, brush);
                    if (active) {
                        brush->SetColor(D2D1::ColorF(0xd97706, 0.85f));
                        dc->DrawRoundedRectangle(rr, brush, static_cast<float>(1.5 * dpi_));
                    }
                }
            }
            // Merge contiguous per-line selection glyph rects to prevent alpha-doubling vertical stripes.
            if (page.page == pageText_.page()) {
                const auto sel = pageText_.selection();
                if (!sel.empty()) {
                    std::vector<D2D1_RECT_F> merged;
                    merged.reserve(16);
                    for (const auto& rawBox : sel) {
                        if (rawBox.character == '\n') continue;
                        const auto b = rotateTextBox(rawBox, rawSizes_[page.page].width, rawSizes_[page.page].height, rotation_);
                        if (b.x1 <= b.x0 || b.y1 <= b.y0) continue;
                        const D2D1_RECT_F r = rect(x + b.x0 * scale, y + b.y0 * scale, (b.x1 - b.x0) * scale, (b.y1 - b.y0) * scale);
                        if (!merged.empty()) {
                            auto& prev = merged.back();
                            const float overlapY = std::min(prev.bottom, r.bottom) - std::max(prev.top, r.top);
                            const float minH = std::min(prev.bottom - prev.top, r.bottom - r.top);
                            const float gapX = std::max(r.left - prev.right, prev.left - r.right);
                            if (overlapY > minH * 0.45f && gapX < static_cast<float>(16.0 * dpi_)) {
                                prev.left = std::min(prev.left, r.left);
                                prev.top = std::min(prev.top, r.top);
                                prev.right = std::max(prev.right, r.right);
                                prev.bottom = std::max(prev.bottom, r.bottom);
                                continue;
                            }
                        }
                        merged.push_back(r);
                    }
                    brush->SetColor(D2D1::ColorF(0x3b82f6, 0.32f));
                    for (const auto& r : merged) {
                        dc->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), brush);
                    }
                }
            }
        }
        dc->PopAxisAlignedClip();
        if (drawChrome) {
            // 1px hairline border strictly outside the page edge (centered 0.5px outward)
            brush->SetColor(D2D1::ColorF(dark_ ? 0xffffff : 0x0f172a, dark_ ? 0.10f : 0.09f));
            dc->DrawRectangle(rect(x - 0.5, y - 0.5, page.width + 1.0, page.height + 1.0), brush, 1.0f);
        }
        if (drawChrome && mode_ == ViewMode::Grid) {
            const auto number = std::to_wstring(page.page + 1);
            const bool selected = page.page == page_;
            const double pillH = 18.0 * dpi_;
            const double pillW = std::min(page.width, std::max(28.0, 14.0 + number.size() * 8.0) * dpi_);
            const double pillX = x + (page.width - pillW) * 0.5;
            const double pillY = y + page.height + 4.0 * dpi_;
            const auto pillRect = rect(pillX, pillY, pillW, pillH);
            const float pr = static_cast<float>(pillH * 0.5);
            if (selected) {
                brush->SetColor(D2D1::ColorF(0x2563eb, 1.0f));
                dc->FillRoundedRectangle(D2D1::RoundedRect(pillRect, pr, pr), brush);
                brush->SetColor(D2D1::ColorF(0xffffff, 1.0f));
            } else {
                brush->SetColor(D2D1::ColorF(dark_ ? 0xffffff : 0x0f172a, dark_ ? 0.08f : 0.06f));
                dc->FillRoundedRectangle(D2D1::RoundedRect(pillRect, pr, pr), brush);
                brush->SetColor(D2D1::ColorF(dark_ ? 0xcbd5e1 : 0x475569, 1.0f));
            }
            dc->DrawTextW(number.c_str(), static_cast<UINT32>(number.size()), label_.Get(), pillRect, brush);
            if (selected) {
                brush->SetColor(D2D1::ColorF(0x3b82f6, 1.0f));
                const float r = static_cast<float>(4.0 * dpi_);
                dc->DrawRoundedRectangle(D2D1::RoundedRect(
                    rect(x - 3.0 * dpi_, y - 3.0 * dpi_, page.width + 6.0 * dpi_, page.height + 6.0 * dpi_), r, r),
                    brush, static_cast<float>(2.0 * dpi_));
            }
        }
    }
    if (drawChrome && snapshotMarquee_) {
        const auto m = *snapshotMarquee_;
        const float fw = static_cast<float>(width_), fh = static_cast<float>(height_);
        brush->SetColor(D2D1::ColorF(0x0f172a, 0.35f));
        dc->FillRectangle(D2D1::RectF(0, 0, fw, m.top), brush);
        dc->FillRectangle(D2D1::RectF(0, m.bottom, fw, fh), brush);
        dc->FillRectangle(D2D1::RectF(0, m.top, m.left, m.bottom), brush);
        dc->FillRectangle(D2D1::RectF(m.right, m.top, fw, m.bottom), brush);
        brush->SetColor(D2D1::ColorF(0x3b82f6, 0.95f));
        dc->DrawRectangle(m, brush, static_cast<float>(2.0 * dpi_));
    }
}

void PdfSurface::paintDifference() {
    auto ensureBuf = [&](ComPtr<ID2D1Bitmap1>& buf) {
        if (buf) {
            const auto sz = buf->GetPixelSize();
            if (static_cast<int>(sz.width) == width_ && static_cast<int>(sz.height) == height_) return;
            buf.Reset();
        }
        const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        check_hresult(target_->CreateBitmap(D2D1::SizeU(width_, height_), nullptr, 0, &props, &buf));
    };
    ensureBuf(diffBeforeBuf_);
    ensureBuf(diffAfterBuf_);

    size_t uploaded = 0; nativeTilesDrawn_ = 0;
    bool retry = false, drew = false, nativeAlreadyCached = !visiblePlans_.empty();

    // Render "Before" partner into offscreen buffer on the shared D2D1Device
    target_->SetTarget(diffBeforeBuf_.Get());
    target_->BeginDraw();
    target_->Clear(D2D1::ColorF(dark_ ? 0x16181c : 0xe9edf3));
    if (diffPartner_) {
        size_t u2 = 0; bool r2 = false, d2 = false, n2 = true;
        diffPartner_->paintPagesToTarget(target_.Get(), brush_.Get(), u2, r2, d2, n2, false, false);
        retry |= r2;
    }
    check_hresult(target_->EndDraw());

    // Render "After" (this surface) into offscreen buffer
    target_->SetTarget(diffAfterBuf_.Get());
    target_->BeginDraw();
    target_->Clear(D2D1::ColorF(dark_ ? 0x16181c : 0xe9edf3));
    paintPagesToTarget(target_.Get(), brush_.Get(), uploaded, retry, drew, nativeAlreadyCached, false, false);
    check_hresult(target_->EndDraw());

    // Composite Difference onto the swap chain back buffer:
    // Soft muted ghost of Before + amplified crimson-coral difference overlay!
    target_->SetTarget(backBuffer_.Get());
    target_->BeginDraw();
    target_->Clear(D2D1::ColorF(dark_ ? 0x16181c : 0xe9edf3));
    target_->DrawBitmap(diffBeforeBuf_.Get(), D2D1::RectF(0, 0, static_cast<float>(width_), static_cast<float>(height_)), 0.35f);
    if (diffBlend_ && diffHighlight_) {
        diffBlend_->SetInput(0, diffBeforeBuf_.Get());
        diffBlend_->SetInput(1, diffAfterBuf_.Get());
        diffBlend_->SetValue(D2D1_BLEND_PROP_MODE, D2D1_BLEND_MODE_DIFFERENCE);
        // Column-mapped D2D1_MATRIX_5X4_F: out_c = sum_r(in_r * m_rc)
        // Map any non-zero RGB delta (dr, dg, db) to vivid crimson-coral (R=2.6, G=0.22, B=0.30, A=3.2).
        const D2D1_MATRIX_5X4_F boost = D2D1::Matrix5x4F(
            2.6f, 0.22f, 0.30f, 3.2f,
            2.6f, 0.22f, 0.30f, 3.2f,
            2.6f, 0.22f, 0.30f, 3.2f,
            0.0f, 0.0f,  0.0f,  0.0f,
            0.0f, 0.0f,  0.0f,  0.0f);
        diffHighlight_->SetInputEffect(0, diffBlend_.Get());
        diffHighlight_->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, boost);
        diffHighlight_->SetValue(D2D1_COLORMATRIX_PROP_CLAMP_OUTPUT, TRUE);
        target_->DrawImage(diffHighlight_.Get());
    }
    check_hresult(target_->EndDraw());

    DXGI_PRESENT_PARAMETERS params{};
    const HRESULT hr = swap_->Present1(0, DXGI_PRESENT_DO_NOT_WAIT, &params);
    occluded_ = (hr == DXGI_STATUS_OCCLUDED);
    const auto submittedAt = scout::InputTiming::Clock::now();
    inputTiming_.finishAttempt(submittedAt, hr == S_OK, nativeAlreadyCached);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) { ++busyPresents_; retry = true; }
    else { check_hresult(hr); if (hr != S_OK) inputTiming_.abandon(); }
    if (hr == S_OK) ++frames_;
    bool crisp = hr == S_OK && drew && !retry && !visiblePlans_.empty();
    if (crisp && !nativeAlreadyCached) for (auto const& plan : visiblePlans_) if (!pageComplete(plan, true)) crisp = false;
    lastFrameCrisp_ = crisp;
    if (retry) invalidate(false, Update::Pixels);
}

void PdfSurface::paint() {
    if (target_ && deviceEpoch_ != graphics_->epoch) discardDevice();
    if (!target_) createDevice();
    else if (bufferWidth_ != width_ || bufferHeight_ != height_ || bufferDpi_ != dpi_) createTarget();
    if (diffPartner_ && diffPartner_->count() && count()) {
        paintDifference();
        return;
    }
    target_->BeginDraw();
    target_->Clear(D2D1::ColorF(dark_ ? 0x16181c : 0xe9edf3));
    size_t uploaded = 0; nativeTilesDrawn_ = 0;
    bool retry = false, drew = false;
    bool nativeAlreadyCached = !visiblePlans_.empty();
    paintPagesToTarget(target_.Get(), brush_.Get(), uploaded, retry, drew, nativeAlreadyCached, true, true);
    check_hresult(target_->EndDraw());
    DXGI_PRESENT_PARAMETERS params{};
    const HRESULT hr = swap_->Present1(0, DXGI_PRESENT_DO_NOT_WAIT, &params);
    occluded_ = (hr == DXGI_STATUS_OCCLUDED);
    const auto submittedAt = scout::InputTiming::Clock::now();
    inputTiming_.finishAttempt(submittedAt, hr == S_OK, nativeAlreadyCached);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) { ++busyPresents_; retry = true; }
    else {
        check_hresult(hr);
        if (hr != S_OK) inputTiming_.abandon();
    }
    if (hr == S_OK) ++frames_;
    bool crisp = hr == S_OK && drew && !retry && !visiblePlans_.empty();
    if (crisp && !nativeAlreadyCached) for (auto const& plan : visiblePlans_) if (!pageComplete(plan, true)) crisp = false;
    lastFrameCrisp_ = crisp;
    if (hr == S_OK && drew && !firstPaint_) {
        firstPaint_ = true;
        firstPaintMs_ = std::chrono::duration<double, std::milli>(submittedAt - opened_).count();
        swap_->GetLastPresentCount(&firstPresentId_);
    }
    if (crisp && !crispPresentId_) {
        swap_->GetLastPresentCount(&crispPresentId_);
        firstCrispSubmitMs_ = std::chrono::duration<double, std::milli>(submittedAt - opened_).count();
    }
    observePresentation();
    if (retry) invalidate(false, Update::Pixels);
}
void PdfSurface::flush() {
    if (stopped_ || (!dirty_ && !animating_) || inactive_) return;
    const auto start = std::chrono::steady_clock::now();
    ++frameAttempts_;
    const bool keepAnimating = stepAnimation();
    dirty_ = false; lastFrameCrisp_ = false;
    if (layoutDirty_) rebuild();
    if (!fileChanged_ && !renderer_.failed()) {
        schedule(); textForCurrentPage(true);
        if (pendingSearch_) {
            renderer_.search(std::move(pendingSearch_->query), searchRequest_, pendingSearch_->start, pendingSearch_->flags);
            pendingSearch_.reset();
        }
    }
    try { paint(); }
    catch (hresult_error const& e) {
        discardDevice();
        if (graphics_) graphics_->discard();
        if ((e.code() == DXGI_ERROR_DEVICE_REMOVED || e.code() == DXGI_ERROR_DEVICE_RESET || e.code() == D2DERR_RECREATE_TARGET) && ++deviceFailures_ <= 3)
            invalidate(false);
        else { inputTiming_.abandon(); chromeDirty_ = true; error_ = L"Graphics recovery stopped after repeated failures. Use Retry. " + std::wstring(e.message()); }
    }
    frameMs_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    maxFrameMs_ = std::max(maxFrameMs_, frameMs_);
    if (keepAnimating) invalidate(false, Update::Interaction);
    if (chromeDirty_) {
        chromeDirty_ = false;
        interactionChromeDirty_ = false;
        ++frameChromeUpdates_;
        if (changed) changed();
    } else if (interactionChromeDirty_) {
        interactionChromeDirty_ = false;
        if (interactionChanged) interactionChanged();
    }
}
std::string PdfSurface::diagnostics() const {
    std::ostringstream out; out << std::fixed << std::setprecision(3);
    size_t missing = 0; for (const auto& key : desired_) if (!cache_.contains(key)) ++missing;
    const auto samples = inputTiming_.summary();
    UINT64 gpuLocal=0,gpuNonlocal=0;
    if(graphics_&&graphics_->d3d) {
        ComPtr<IDXGIDevice> device;if(SUCCEEDED(graphics_->d3d.As(&device))) {
            ComPtr<IDXGIAdapter> adapter;if(SUCCEEDED(device->GetAdapter(&adapter))) {
                ComPtr<IDXGIAdapter3> memory;
                if(SUCCEEDED(adapter.As(&memory))) {
                    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
                    if(SUCCEEDED(memory->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info)))gpuLocal=info.CurrentUsage;
                    if(SUCCEEDED(memory->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL,&info)))gpuNonlocal=info.CurrentUsage;
                }
            }
        }
    }
    out << "\"document\":" << json(path_) << ",\"generation\":" << generation_
        << ",\"mode\":" << json(mode_==ViewMode::Single?L"Single":mode_==ViewMode::Scroll?L"Scroll":mode_==ViewMode::TwoUp?L"Two-up":L"Grid")
        << ",\"pages\":" << count() << ",\"currentPage\":" << page_+1 << ",\"zoom\":" << zoom_
        << ",\"rotation\":" << rotation_ << ",\"coverPage\":" << (coverPage_?"true":"false")
        << ",\"paperTheme\":" << static_cast<int>(paperTheme_)
        << ",\"linksCount\":" << pageText_.links().size()
        << ",\"externalLinksCount\":" << pageText_.externalLinks().size()
        << ",\"annotationsCount\":" << pageText_.annotations().size()
        << ",\"loading\":" << (loading_?"true":"false") << ",\"pendingPaint\":" << ((dirty_||animating_)?"true":"false") << ",\"error\":" << json(error_)
        << ",\"offsetX\":" << x_ << ",\"offsetY\":" << y_ << ",\"viewWidth\":" << width_ << ",\"viewHeight\":" << height_
        << ",\"layoutWidth\":" << layout_.width << ",\"layoutHeight\":" << layout_.height
        << ",\"cacheBytes\":" << cpuBytes_ << ",\"gpuBytes\":" << gpuBytes_
        << ",\"gpuLocalCommittedBytes\":"<<gpuLocal<<",\"gpuNonlocalCommittedBytes\":"<<gpuNonlocal
        << ",\"rendererBytes\":" << renderer_.memory() << ",\"rendererPeakBytes\":" << renderer_.peakMemory()
        << ",\"workerPid\":"<<renderer_.pid()<<",\"workerPrivateBytes\":"<<renderer_.privateBytes()
        << ",\"parsedBytes\":"<<renderer_.parsedBytes()<<",\"displayListHits\":"<<renderer_.listHits()
        << ",\"layoutFullBuilds\":"<<layout_.fullBuilds<<",\"layoutPointUpdates\":"<<layout_.pointUpdates
        << ",\"resolutionLimited\":false,\"renderScale\":"<<renderScaleKey_/1024.0<<",\"requestedScale\":"<<scale_
        << ",\"cacheAllowanceBytes\":"<<budget_<<",\"visibleWorkingSetBytes\":"<<visibleBytes_<<",\"workingSetLimitBytes\":"<<workingSetLimit_
        << ",\"nativeFrameComplete\":"<<(lastFrameCrisp_?"true":"false")<<",\"nativeTilesDrawn\":"<<nativeTilesDrawn_
        << ",\"firstPresentedMs\":"<<firstPresentedMs_<<",\"crispPresentedMs\":"<<crispPresentedMs_
        << ",\"crispSubmitMs\":"<<firstCrispSubmitMs_<<",\"needsPassword\":"<<(needsPassword_?"true":"false")
        << ",\"searchMatches\":"<<matches_.size()<<",\"searchOrdinal\":"<<matches_.active()+1<<",\"searching\":"<<(searching_?"true":"false")
        << ",\"outlineEntries\":"<<outline_.size()<<",\"textCharacters\":"<<pageText_.size()
        << ",\"selectedCharacters\":"<<pageText_.selection().size()<<",\"fileChanged\":"<<(fileChanged_?"true":"false")
        << ",\"firstPaintMs\":" << firstPaintMs_ << ",\"frames\":" << frames_ << ",\"bitmapDraws\":" << bitmapDraws_
        << ",\"frameMs\":" << frameMs_ << ",\"maxFrameMs\":" << maxFrameMs_
        << ",\"frameAttempts\":" << frameAttempts_ << ",\"busyPresents\":" << busyPresents_ << ",\"frameChromeUpdates\":" << frameChromeUpdates_
        << ",\"inputSamples\":" << samples.count << ",\"inputToFrameP95Ms\":" << samples.p95
        << ",\"inputToFrameMaxMs\":" << samples.max << ",\"inputNativeCacheSamples\":" << samples.cached
        << ",\"missingVisibleTiles\":" << missing << ",\"staleTilesRejected\":" << stale_
        << ",\"cancelledRenders\":" << renderer_.cancelled() << ",\"visiblePages\":[";
    bool comma = false;
    for (auto const& p : layout_.visible(x_,y_,width_,height_)) { if(comma)out<<','; comma=true; out<<p.page+1; }
    out << "],\"visibleRects\":[";
    comma=false;
    for(auto const& plan:visiblePlans_) {
        const auto& p=plan.frame;
        if(comma)out<<',';comma=true;
        out<<"{\"page\":"<<p.page+1<<",\"x\":"<<p.x<<",\"y\":"<<p.y
           <<",\"width\":"<<p.width<<",\"height\":"<<p.height<<",\"pixelScale\":"<<plan.scale/1024.0
           <<",\"scaleKey\":"<<plan.scale<<",\"requiredTiles\":"<<plan.tiles.size()<<"}";
    }
    out << "],\"cachedPages\":[";
    std::unordered_set<int> pages; for (auto const& [key,item] : cache_) pages.insert(key.page);
    comma = false; for(int p:pages) { if(comma)out<<','; comma=true; out<<p+1; }
    out << ']'; return out.str();
}
}
