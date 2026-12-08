#include "renderer.h"
#include <mupdf/pdf.h>
#include "pdf_stream.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <limits>
#include <unordered_map>
#include <utility>

namespace scout {
namespace {
thread_local int tlsAllocationTag = 0;

fz_matrix rotationMatrix(int degrees, float rawW, float rawH) {
    switch (normalizeRotation(degrees)) {
    case 90: return {0, 1, -1, 0, rawH, 0};
    case 180: return {-1, 0, 0, -1, rawW, rawH};
    case 270: return {0, -1, 1, 0, 0, rawW};
    default: return fz_identity;
    }
}

void appendUtf32(std::wstring& out, uint32_t c) {
    if (!c || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) c = 0xfffd;
    if (c <= 0xffff) out += static_cast<wchar_t>(c);
    else {
        c -= 0x10000;
        out += static_cast<wchar_t>(0xd800 + (c >> 10));
        out += static_cast<wchar_t>(0xdc00 + (c & 1023));
    }
}

bool isSearchWordChar(uint32_t c) {
    if (c == '\r' || c == '\n' || c == '\t' || c == ' ') return false;
    if (c == '_' || c == '\'' || c == 0x2019) return true;
    if (c <= 0xFFFF) return std::iswalnum(static_cast<wint_t>(c)) != 0;
    return true;
}

uint32_t foldChar(uint32_t c, bool matchCase) {
    if (matchCase) return c;
    if (c >= 'A' && c <= 'Z') return c + ('a' - 'A');
    if (c <= 0xFFFF) return static_cast<uint32_t>(std::towlower(static_cast<wint_t>(c)));
    return c;
}

struct FlatChar {
    uint32_t c = 0;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    int lineId = -1;
    bool hasPos = false;
};

struct FlatLine {
    float minY = 1e30f, maxY = -1e30f;
    int first = 0, last = 0;
};

struct FlatPageText {
    std::vector<FlatChar> chars;
    std::vector<FlatLine> lines;
};

FlatPageText flattenTextPage(fz_stext_page* text, fz_rect origin) {
    FlatPageText out;
    if (!text) return out;
    out.chars.reserve(1024);
    auto pushSpace = [&] {
        if (!out.chars.empty() && out.chars.back().c != ' ')
            out.chars.push_back({' ', 0, 0, 0, 0, -1, false});
    };
    int lineId = 0;
    for (auto* block = text->first_block; block; block = block->next) {
        if (block->type != FZ_STEXT_BLOCK_TEXT) continue;
        for (auto* line = block->u.t.first_line; line; line = line->next) {
            FlatLine fl{};
            fl.first = static_cast<int>(out.chars.size());
            for (auto* ch = line->first_char; ch; ch = ch->next) {
                uint32_t c = static_cast<uint32_t>(ch->c);
                if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
                    pushSpace();
                } else {
                    const auto b = fz_rect_from_quad(ch->quad);
                    const float x0 = b.x0 - origin.x0, y0 = b.y0 - origin.y0;
                    const float x1 = b.x1 - origin.x0, y1 = b.y1 - origin.y0;
                    out.chars.push_back({c, x0, y0, x1, y1, lineId, true});
                    fl.minY = std::min(fl.minY, y0);
                    fl.maxY = std::max(fl.maxY, y1);
                }
            }
            fl.last = static_cast<int>(out.chars.size());
            if (fl.last > fl.first && fl.minY <= fl.maxY) {
                out.lines.push_back(fl);
                ++lineId;
            }
            pushSpace();
        }
    }
    while (!out.chars.empty() && out.chars.back().c == ' ') out.chars.pop_back();
    return out;
}

std::wstring formatSnippetRange(const std::vector<FlatChar>& flat, int bestStart, int bestEnd) {
    const int n = static_cast<int>(flat.size());
    if (bestStart < 0 || bestEnd < bestStart || bestStart >= n) return {};
    int start = std::max(0, bestStart - 20);
    int end = std::min(n, std::max(bestStart + 48, bestEnd + 24));
    if (start > 0) {
        for (int k = start; k < std::min(bestStart, start + 10); ++k) {
            if (flat[k].c == ' ') { start = k + 1; break; }
        }
    }
    if (end < n) {
        for (int k = end; k > std::max(bestEnd + 1, end - 10); --k) {
            if (flat[k - 1].c == ' ') { end = k - 1; break; }
        }
    }
    while (start < end && flat[start].c == ' ') ++start;
    while (end > start && flat[end - 1].c == ' ') --end;
    std::wstring out;
    if (start > 0) out += L'\x2026';
    for (int i = start; i < end && out.size() < 96; ++i) appendUtf32(out, flat[i].c);
    if (end < n) out += L'\x2026';
    return out;
}

int findNearestCharIndexed(const FlatPageText& fp, float tx, float ty) {
    if (fp.chars.empty()) return -1;
    // Scan lines first (typically 20-80 lines vs thousands of chars), searching only candidate lines near ty.
    float bestLineDy = 1e30f;
    for (const auto& l : fp.lines) {
        const float dy = ty < l.minY ? (l.minY - ty) : (ty > l.maxY ? (ty - l.maxY) : 0.0f);
        if (dy < bestLineDy) bestLineDy = dy;
    }
    const float band = bestLineDy + 16.0f;
    int best = -1;
    float bestDist = 1e30f;
    for (const auto& l : fp.lines) {
        const float dy = ty < l.minY ? (l.minY - ty) : (ty > l.maxY ? (ty - l.maxY) : 0.0f);
        if (dy > band) continue;
        for (int i = l.first; i < l.last; ++i) {
            const auto& fc = fp.chars[i];
            if (!fc.hasPos) continue;
            const float dx = (fc.x0 + fc.x1) * 0.5f - tx;
            const float cy = (fc.y0 + fc.y1) * 0.5f - ty;
            const float d = dx * dx + cy * cy;
            if (d < bestDist) { bestDist = d; best = i; }
        }
    }
    return best;
}

std::vector<std::wstring> buildSearchSnippets(fz_stext_page* text, fz_rect origin, const std::vector<TextBox>& boxes, int hitCount) {
    std::vector<std::wstring> snippets;
    if (!text || hitCount <= 0 || boxes.empty()) return snippets;
    const auto fp = flattenTextPage(text, origin);
    if (fp.chars.empty()) return snippets;

    snippets.resize(static_cast<size_t>(hitCount));
    std::vector<int> firstBox(static_cast<size_t>(hitCount), -1);
    std::vector<int> lastBox(static_cast<size_t>(hitCount), -1);
    for (int i = 0; i < static_cast<int>(boxes.size()); ++i) {
        const int m = boxes[i].target;
        if (m >= 0 && m < hitCount) {
            if (firstBox[m] < 0) firstBox[m] = i;
            lastBox[m] = i;
        }
    }
    for (int m = 0; m < hitCount; ++m) {
        if (firstBox[m] < 0) continue;
        const auto& b0 = boxes[firstBox[m]];
        const auto& b1 = boxes[lastBox[m]];
        const int bestStart = findNearestCharIndexed(fp, (b0.x0 + b0.x1) * 0.5f, (b0.y0 + b0.y1) * 0.5f);
        if (bestStart < 0) continue;
        int bestEnd = bestStart;
        if (lastBox[m] != firstBox[m]) {
            const int candidateEnd = findNearestCharIndexed(fp, (b1.x0 + b1.x1) * 0.5f, (b1.y0 + b1.y1) * 0.5f);
            if (candidateEnd >= bestStart) bestEnd = candidateEnd;
        }
        snippets[m] = formatSnippetRange(fp.chars, bestStart, bestEnd);
    }
    return snippets;
}

std::vector<uint32_t> normalizeQueryUtf32(const std::string& utf8Query, bool matchCase) {
    const std::wstring w = wide(utf8Query);
    std::vector<uint32_t> out;
    out.reserve(w.size());
    for (size_t i = 0; i < w.size(); ++i) {
        uint32_t c = w[i];
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < w.size() && w[i + 1] >= 0xDC00 && w[i + 1] <= 0xDFFF) {
            c = 0x10000 + (((c - 0xD800) << 10) | (w[i + 1] - 0xDC00));
            ++i;
        }
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
        } else {
            out.push_back(foldChar(c, matchCase));
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}
}

void* Renderer::allocate(void* user, size_t size) {
    auto& self = *static_cast<Renderer*>(user);
    const size_t limit = self.allocationLimit_.load(std::memory_order_relaxed);
    size_t current = self.allocated_.load(std::memory_order_relaxed);
    for (;;) {
        if (size > limit || current > limit - size) return nullptr;
        if (self.allocated_.compare_exchange_weak(current, current + size, std::memory_order_relaxed)) break;
    }
    auto* block = static_cast<Allocation*>(std::malloc(sizeof(Allocation) + size));
    if (!block) { self.allocated_.fetch_sub(size, std::memory_order_relaxed); return nullptr; }
    block->size = size;
    block->tag = tlsAllocationTag;
    if (block->tag == 1) self.parsedBytes_.fetch_add(size, std::memory_order_relaxed);
    if (block->tag == 2) self.textBytes_.fetch_add(size, std::memory_order_relaxed);
    const size_t used = current + size;
    size_t peak = self.peak_.load(std::memory_order_relaxed);
    while (used > peak && !self.peak_.compare_exchange_weak(peak, used, std::memory_order_relaxed)) {}
    return block + 1;
}
void Renderer::release(void* user, void* p) {
    if (!p) return;
    auto* block = static_cast<Allocation*>(p) - 1;
    auto& self = *static_cast<Renderer*>(user);
    self.allocated_.fetch_sub(block->size, std::memory_order_relaxed);
    if (block->tag == 1) self.parsedBytes_.fetch_sub(block->size, std::memory_order_relaxed);
    if (block->tag == 2) self.textBytes_.fetch_sub(block->size, std::memory_order_relaxed);
    std::free(block);
}
void* Renderer::reallocate(void* user, void* p, size_t size) {
    if (!p) return allocate(user, size);
    if (!size) { release(user, p); return nullptr; }
    auto& self = *static_cast<Renderer*>(user);
    auto* block = static_cast<Allocation*>(p) - 1;
    const auto oldSize = block->size;
    const int tag = block->tag;
    const size_t limit = self.allocationLimit_.load(std::memory_order_relaxed);
    if (size > oldSize) {
        const size_t grow = size - oldSize;
        size_t current = self.allocated_.load(std::memory_order_relaxed);
        for (;;) {
            if (grow > limit || current > limit - grow) return nullptr;
            if (self.allocated_.compare_exchange_weak(current, current + grow, std::memory_order_relaxed)) break;
        }
        auto* resized = static_cast<Allocation*>(std::realloc(block, sizeof(Allocation) + size));
        if (!resized) { self.allocated_.fetch_sub(grow, std::memory_order_relaxed); return nullptr; }
        resized->size = size;
        if (tag == 1) self.parsedBytes_.fetch_add(grow, std::memory_order_relaxed);
        if (tag == 2) self.textBytes_.fetch_add(grow, std::memory_order_relaxed);
        const size_t used = current + grow;
        size_t peak = self.peak_.load(std::memory_order_relaxed);
        while (used > peak && !self.peak_.compare_exchange_weak(peak, used, std::memory_order_relaxed)) {}
        return resized + 1;
    }
    auto* resized = static_cast<Allocation*>(std::realloc(block, sizeof(Allocation) + size));
    if (!resized) return nullptr;
    resized->size = size;
    const size_t shrink = oldSize - size;
    if (shrink) {
        self.allocated_.fetch_sub(shrink, std::memory_order_relaxed);
        if (tag == 1) self.parsedBytes_.fetch_sub(shrink, std::memory_order_relaxed);
        if (tag == 2) self.textBytes_.fetch_sub(shrink, std::memory_order_relaxed);
    }
    return resized + 1;
}
void Renderer::lockMuPdf(void* user, int lock) {
    static_cast<Renderer*>(user)->fzLocks_[lock].lock();
}
void Renderer::unlockMuPdf(void* user, int lock) {
    static_cast<Renderer*>(user)->fzLocks_[lock].unlock();
}
void Renderer::logMessage(void*, const char* text) {
    OutputDebugStringA("XsfPDF/MuPDF: ");
    OutputDebugStringA(text);
    OutputDebugStringA("\n");
}
void Renderer::closeJobHandle(std::optional<OpenJob>& job) {
    if (job && job->file != INVALID_HANDLE_VALUE) {
        CloseHandle(job->file);
        job->file = INVALID_HANDLE_VALUE;
    }
}

Renderer::Renderer(std::function<void()> onResult) : onResult_(std::move(onResult)) {
    thread_ = std::thread(&Renderer::run, this);
}
Renderer::~Renderer() { stop(); }
void Renderer::cancelLocked() {
    if (cookieActive_) InterlockedExchange(reinterpret_cast<volatile LONG*>(&cookie_.abort), 1);
    for (auto& tile : activeTiles_)
        InterlockedExchange(reinterpret_cast<volatile LONG*>(&tile.cookie.abort), 1);
}
void Renderer::open(uint64_t generation, const std::wstring& path, const std::string& password) {
    std::lock_guard lock(mutex_);
    closeJobHandle(openJob_);
    requestedDocument_ = generation;
    openJob_ = OpenJob{generation, path, INVALID_HANDLE_VALUE, password};
    printJob_.reset();
    snapshotJob_.reset();
    requests_.clear();
    wanted_.clear();
    results_.clear();
    textJobs_.clear();outlineJob_.reset();searchQuery_.clear();searchFlags_=0;++searchRequest_;
    cancelLocked();
    wake_.notify_one();
}
void Renderer::openHandle(uint64_t generation, HANDLE file, const std::string& password) {
    std::lock_guard lock(mutex_);
    closeJobHandle(openJob_);
    requestedDocument_ = generation;
    openJob_ = OpenJob{generation, {}, file, password};
    printJob_.reset();
    snapshotJob_.reset();
    requests_.clear();
    wanted_.clear();
    results_.clear();
    textJobs_.clear();outlineJob_.reset();searchQuery_.clear();searchFlags_=0;++searchRequest_;
    cancelLocked();
    wake_.notify_one();
}
void Renderer::request(const std::vector<TileKey>& keys) {
    std::lock_guard lock(mutex_);
    bool anyActiveAborted = false;
    for (const auto& tile : activeTiles_) if (tile.cookie.abort) anyActiveAborted = true;
    if (wanted_ == keys && !anyActiveAborted) return;
    wanted_ = keys;
    requests_.clear();
    for (const auto& k : keys) {
        const bool queuedResult = std::any_of(results_.begin(), results_.end(),
            [&](const auto& r) { return r.kind == RenderResult::Kind::Tile && r.key == k; });
        const bool inFlight = std::any_of(activeTiles_.begin(), activeTiles_.end(),
            [&](const auto& tile) { return tile.key == k && !tile.cookie.abort; });
        if (!inFlight && !queuedResult) requests_.push_back(k);
    }
    for (auto& tile : activeTiles_) {
        if (std::find(keys.begin(), keys.end(), tile.key) == keys.end())
            InterlockedExchange(reinterpret_cast<volatile LONG*>(&tile.cookie.abort), 1);
    }
    if (activeTiles_.empty() && !activePrint_ && cookieActive_ && !keys.empty()) cancelLocked();
    wake_.notify_one();
}
std::vector<RenderResult> Renderer::drain() {
    std::lock_guard lock(mutex_);
    std::vector<RenderResult> out;
    out.reserve(results_.size());
    while (!results_.empty()) { out.push_back(std::move(results_.front())); results_.pop_front(); }
    wake_.notify_one();
    return out;
}
void Renderer::stop() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        closeJobHandle(openJob_);
        openJob_.reset();
        cancelLocked();
        wake_.notify_one();
    }
    if (thread_.joinable()) thread_.join();
}
bool Renderer::current(uint64_t id) {
    std::lock_guard lock(mutex_);
    return !stopping_ && id == requestedDocument_;
}
void Renderer::publish(RenderResult result) {
    std::lock_guard lock(mutex_);
    publishLocked(std::move(result));
}
void Renderer::publishLocked(RenderResult result) {
    if (stopping_ || result.document != requestedDocument_) return;
    if (result.kind == RenderResult::Kind::Tile &&
        std::find(wanted_.begin(), wanted_.end(), result.key) == wanted_.end()) {
        ++cancelled_;
        return;
    }
    result.memory=allocated_;result.peak=peak_;result.rendered=rendered_;result.cancelled=cancelled_;
    result.parsedBytes=parsedBytes_;result.listHits=listHits_;
    results_.push_back(std::move(result));
    if (onResult_) onResult_();
}
void Renderer::closeDocument() {
    releasePrint();printPermission_=PrintPermission::None;loadedFile_={};
    for(auto& e:lists_)fz_drop_display_list(context_,e.list);
    lists_.clear();list_=nullptr;listPage_=-1;
    fz_drop_stext_page(context_,text_);text_=nullptr;textPage_=-1;
    fz_drop_document(context_, pdf_); pdf_ = nullptr;
    pageCount_ = 0;
    std::vector<fz_rect>().swap(boxes_);
    std::vector<bool>().swap(known_);
    fz_empty_store(context_);
}
void Renderer::text(int page,uint64_t request,bool fullText) {
    std::lock_guard lock(mutex_);
    if(fullText) {
        // Full text extraction takes priority; replace any prior full-text job, keeping lightweight link jobs only if different page.
        std::erase_if(textJobs_,[page](const TextJob& j){return j.fullText||j.page==page;});
        textJobs_.push_front({page,request,true});
    } else {
        std::erase_if(textJobs_,[page](const TextJob& j){return !j.fullText&&j.page==page;});
        while(textJobs_.size()>=8)textJobs_.pop_back();
        textJobs_.push_back({page,request,false});
    }
    wake_.notify_one();
}
void Renderer::outline(uint64_t request) {std::lock_guard lock(mutex_);outlineJob_=request;wake_.notify_one();}
void Renderer::search(std::string query,uint64_t request,int startPage,uint32_t flags) {
    std::lock_guard lock(mutex_);searchQuery_=std::move(query);searchRequest_=request;searchStart_=startPage;searchFlags_=flags;searchVisited_=0;
    if(activeTiles_.empty()&&!activePrint_)cancelLocked();wake_.notify_one();
}
void Renderer::snapshot(uint64_t request,const SnapshotRequest& req) {
    std::lock_guard lock(mutex_);snapshotJob_=SnapshotJob{request,req};wake_.notify_one();
}
void Renderer::trim() {std::lock_guard lock(mutex_);trim_=true;wake_.notify_one();}
void Renderer::budget(size_t bytes){
    bytes=std::clamp<size_t>(bytes,4*MiB,PixelCacheLimit);
    parsedLimit_=std::clamp<size_t>(bytes/2,2*MiB,16*MiB);
    allocationLimit_=std::clamp<size_t>(RenderMemoryLimit*bytes/PixelCacheLimit,48*MiB,RenderMemoryLimit);trim();
}
void Renderer::trimCaches() {
    list_=nullptr;listPage_=-1;
    while(!lists_.empty()&&(lists_.size()>8||parsedBytes_>parsedLimit_||trim_)) {
        auto oldest=std::min_element(lists_.begin(),lists_.end(),[](const auto& a,const auto& b){return a.used<b.used;});
        fz_drop_display_list(context_,oldest->list);lists_.erase(oldest);
    }
    if(textBytes_>std::min<size_t>(4*MiB,parsedLimit_/2)||trim_){fz_drop_stext_page(context_,text_);text_=nullptr;textPage_=-1;}
    if(trim_)fz_empty_store(context_);
}
void Renderer::load(OpenJob& job) {
    closeDocument();
    document_ = job.document;
    RenderResult out;
    out.document = document_;
    if (job.file == INVALID_HANDLE_VALUE && job.path.empty()) {
        out.kind = RenderResult::Kind::Closed;
        publish(std::move(out));
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    fz_stream* stream = nullptr;
    fz_var(stream);
    fz_try(context_) {
        if (job.file != INVALID_HANDLE_VALUE) {
            HANDLE file = std::exchange(job.file, INVALID_HANDLE_VALUE);
            stream = openSharedPdfHandle(context_, file);
        } else {
            stream = openSharedPdf(context_, job.path.c_str());
        }
        loadedFile_=identity(static_cast<SharedFileStream*>(stream->state)->file);
        pdf_ = reinterpret_cast<fz_document*>(pdf_open_document_with_stream(context_, stream));
        if (fz_needs_password(context_, pdf_) && !fz_authenticate_password(context_, pdf_, job.password.c_str())) {
            out.kind=RenderResult::Kind::Password;
            fz_throw(context_, FZ_ERROR_ARGUMENT, job.password.empty()?"Enter the PDF password.":"Incorrect password. Try again or cancel.");
        }
        pageCount_ = fz_count_pages(context_, pdf_);
        if (pageCount_ <= 0) fz_throw(context_, FZ_ERROR_FORMAT, "The PDF contains no pages.");
        if (pageCount_ > 200000) fz_throw(context_, FZ_ERROR_LIMIT, "The PDF exceeds the 200,000 page metadata limit.");
        out.copyAllowed=fz_has_permission(context_,pdf_,FZ_PERMISSION_COPY)!=0;
        if(fz_has_permission(context_,pdf_,FZ_PERMISSION_PRINT)) {
            auto* doc=reinterpret_cast<pdf_document*>(pdf_);
            const bool unrestricted=fz_has_permission(context_,pdf_,FZ_PERMISSION_PRINT_HQ)||
                (doc->crypt && pdf_crypt_revision(context_,doc->crypt)<3);
            printPermission_=unrestricted?PrintPermission::Full:PrintPermission::Reduced;
        }
        out.printPermission=printPermission_;
        auto readMeta=[&](const char* key) -> std::wstring {
            char buf[1024]{};
            if(fz_lookup_metadata(context_,pdf_,key,buf,sizeof(buf))>0) {
                auto value=wide(buf);
                if(value.size()>512)value.resize(512);
                return value;
            }
            return {};
        };
        out.metadata.title=readMeta(FZ_META_INFO_TITLE);
        out.metadata.author=readMeta(FZ_META_INFO_AUTHOR);
        out.metadata.subject=readMeta(FZ_META_INFO_SUBJECT);
        out.metadata.creator=readMeta(FZ_META_INFO_CREATOR);
        out.metadata.producer=readMeta(FZ_META_INFO_PRODUCER);
        out.metadata.pdfVersion=readMeta(FZ_META_FORMAT);
    }
    fz_always(context_) { fz_drop_stream(context_, stream); }
    fz_catch(context_) { out.message = wide(fz_caught_message(context_)); }
    if (!out.message.empty()) { closeDocument(); publish(std::move(out)); return; }
    if (!current(document_)) { closeDocument(); return; }
    boxes_.resize(pageCount_);
    known_.assign(pageCount_, false);
    out.kind = RenderResult::Kind::Opened;
    out.pageCount = pageCount_;
    if (!bounds(0, out.size)) { closeDocument(); return; }
    out.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    publish(std::move(out));
}
bool Renderer::bounds(int page, PageSize& size) {
    if (page < 0 || page >= pageCount_) return false;
    if (!known_[page]) {
        fz_page* p = nullptr;
        int success = 1;
        fz_var(p);
        fz_var(success);
        fz_try(context_) {
            p = fz_load_page(context_, pdf_, page);
            boxes_[page] = fz_bound_page(context_, p);
            const auto b = boxes_[page];
            if (!std::isfinite(b.x0) || !std::isfinite(b.y0) || !std::isfinite(b.x1) ||
                !std::isfinite(b.y1) || b.x1 <= b.x0 || b.y1 <= b.y0 ||
                b.x1 - b.x0 > 1000000 || b.y1 - b.y0 > 1000000)
                fz_throw(context_, FZ_ERROR_LIMIT, "Invalid or excessively large page dimensions.");
            known_[page] = true;
        }
        fz_always(context_) { fz_drop_page(context_, p); }
        fz_catch(context_) {
            success = 0;
            RenderResult error;
            error.document = document_;
            error.key.page = page;
            error.message = L"Page " + std::to_wstring(page + 1) + L": " + wide(fz_caught_message(context_));
            publish(std::move(error));
        }
        if (!success) return false;
    }
    const auto b = boxes_[page];
    size = {b.x1 - b.x0, b.y1 - b.y0, true};
    return true;
}
bool Renderer::displayList(int page) {
    for(auto& e:lists_)if(e.page==page){list_=e.list;listPage_=page;e.used=++cacheClock_;++listHits_;return true;}
    trimCaches();list_=nullptr;listPage_=-1;
    fz_page* p = nullptr;
    fz_device* dev = nullptr;
    int success = 1;
    fz_var(p);
    fz_var(dev);
    fz_var(success);
    tlsAllocationTag=1;
    fz_try(context_) {
        p = fz_load_page(context_, pdf_, page);
        list_ = fz_new_display_list(context_, boxes_[page]);
        dev = fz_new_list_device(context_, list_);
        fz_run_page(context_, p, dev, fz_identity, &cookie_);
        fz_close_device(context_, dev);
    }
    fz_always(context_) { fz_drop_device(context_, dev); fz_drop_page(context_, p); }
    fz_catch(context_) {
        success = 0;
        RenderResult error;
        error.document = document_;
        error.key.page = page;
        error.message = L"Page " + std::to_wstring(page + 1) + L": " + wide(fz_caught_message(context_));
        publish(std::move(error));
    }
    tlsAllocationTag=0;
    if (!success || cookie_.abort) {
        fz_drop_display_list(context_, list_); list_ = nullptr;
        return false;
    }
    listPage_ = page;
    lists_.push_back({page,list_,++cacheClock_});
    return true;
}
fz_stext_page* Renderer::textPage(int page) {
    if(text_&&textPage_==page)return text_;
    fz_drop_stext_page(context_,text_);text_=nullptr;textPage_=-1;
    PageSize size;if(!bounds(page,size)||!displayList(page))return nullptr;
    tlsAllocationTag=2;
    fz_device* device=nullptr;fz_var(device);
    fz_try(context_) {
        fz_stext_options options{};
        text_=fz_new_stext_page(context_,fz_bound_display_list(context_,list_));
        device=fz_new_stext_device(context_,text_,&options);
        fz_run_display_list(context_,list_,device,fz_identity,fz_infinite_rect,&cookie_);
        fz_close_device(context_,device);
    }
    fz_always(context_) {tlsAllocationTag=0;fz_drop_device(context_,device);}
    fz_catch(context_) {fz_drop_stext_page(context_,text_);text_=nullptr;fz_rethrow(context_);}
    if(cookie_.abort){fz_drop_stext_page(context_,text_);text_=nullptr;return nullptr;}
    textPage_=page;return text_;
}
void Renderer::extract(int page,uint64_t request,bool fullText) {
    RenderResult r;r.document=document_;r.request=request;r.key.page=page;r.kind=RenderResult::Kind::Text;r.fullText=fullText;
    fz_link* links=nullptr;fz_page* p=nullptr;pdf_page* pp=nullptr;fz_var(links);fz_var(p);fz_var(pp);
    fz_try(context_) {
        r.copyAllowed=fz_has_permission(context_,pdf_,FZ_PERMISSION_COPY)!=0;
        if(!bounds(page,r.size))fz_throw(context_,FZ_ERROR_ARGUMENT,"Could not read the page geometry.");
        const auto origin=boxes_[page];
        if(fullText) {
            auto text=r.copyAllowed?textPage(page):nullptr;
            if(r.copyAllowed&&!text&&!cookie_.abort)fz_throw(context_,FZ_ERROR_FORMAT,"The page text could not be read.");
            if(text) {
                for(auto block=text->first_block;block;block=block->next)if(block->type==FZ_STEXT_BLOCK_TEXT)
                    for(auto line=block->u.t.first_line;line;line=line->next) {
                        for(auto ch=line->first_char;ch;ch=ch->next) {
                            if(r.boxes.size()>=50000)fz_throw(context_,FZ_ERROR_LIMIT,"Page exceeds the 50,000-character selection limit.");
                            const auto b=fz_rect_from_quad(ch->quad);
                            r.boxes.push_back({b.x0-origin.x0,b.y0-origin.y0,b.x1-origin.x0,b.y1-origin.y0,static_cast<uint32_t>(ch->c),-1});
                        }
                        if(r.boxes.size()>=50000)fz_throw(context_,FZ_ERROR_LIMIT,"Page exceeds the 50,000-character selection limit.");
                        r.boxes.push_back({0,0,0,0,'\n',-1});
                    }
            }
        }
        p=fz_load_page(context_,pdf_,page);links=fz_load_links(context_,p);
        for(auto link=links;link;link=link->next) {
            if(!link->uri)continue;
            const auto b=link->rect;
            if(link->uri[0]=='#') {
                if(r.links.size()>=4096)continue;
                float x=0,y=0;auto dest=fz_resolve_link(context_,pdf_,link->uri,&x,&y);
                const int target=fz_page_number_from_location(context_,pdf_,dest);
                if(target>=0&&target<pageCount_)r.links.push_back({b.x0-origin.x0,b.y0-origin.y0,b.x1-origin.x0,b.y1-origin.y0,0,target});
            } else if(r.externalLinks.size()<512) {
                auto uri=wide(link->uri);
                if(isSafeExternalUrl(uri)) {
                    r.externalLinks.push_back({b.x0-origin.x0,b.y0-origin.y0,b.x1-origin.x0,b.y1-origin.y0,std::move(uri)});
                }
            }
        }
        pp=pdf_load_page(context_,reinterpret_cast<pdf_document*>(pdf_),page);
        if(pp) {
            for(pdf_annot* a=pdf_first_annot(context_,pp);a&&r.annotations.size()<256;a=pdf_next_annot(context_,a)) {
                const auto type=pdf_annot_type(context_,a);
                if(type==PDF_ANNOT_LINK||type==PDF_ANNOT_WIDGET||type==PDF_ANNOT_POPUP)continue;
                const int flags=pdf_annot_flags(context_,a);
                if(flags&(PDF_ANNOT_IS_HIDDEN|PDF_ANNOT_IS_NO_VIEW))continue;
                const char* rawContents=pdf_annot_contents(context_,a);
                if(!rawContents||!*rawContents)continue;
                std::wstring contents=wide(rawContents);
                if(contents.size()>1024)contents.resize(1024);
                std::wstring author;
                if(pdf_annot_has_author(context_,a)) {
                    if(const char* rawAuthor=pdf_annot_author(context_,a);rawAuthor&&*rawAuthor) {
                        author=wide(rawAuthor);
                        if(author.size()>256)author.resize(256);
                    }
                }
                const auto ab=pdf_bound_annot(context_,a);
                if(std::isfinite(ab.x0)&&std::isfinite(ab.y0)&&std::isfinite(ab.x1)&&std::isfinite(ab.y1)&&ab.x1>ab.x0&&ab.y1>ab.y0) {
                    r.annotations.push_back({ab.x0-origin.x0,ab.y0-origin.y0,ab.x1-origin.x0,ab.y1-origin.y0,std::move(author),std::move(contents)});
                }
            }
        }
        if(fullText) {
            if(!r.copyAllowed)r.message=L"This PDF does not permit text copying.";
            else if(r.boxes.empty())r.message=L"No text layer on this page. OCR is not provided.";
        }
    }
    fz_always(context_){pdf_drop_page(context_,pp);fz_drop_link(context_,links);fz_drop_page(context_,p);}
    fz_catch(context_){r.message=wide(fz_caught_message(context_));r.boxes.clear();r.links.clear();r.externalLinks.clear();r.annotations.clear();}
    if(!cookie_.abort)publish(std::move(r));
    if(fullText)trimCaches();
}
void Renderer::readOutline(uint64_t request) {
    RenderResult r;r.document=document_;r.request=request;r.kind=RenderResult::Kind::Outline;
    fz_outline* root=nullptr;fz_var(root);
    std::vector<std::pair<fz_outline*,int>> todo;
    fz_try(context_) {
        root=fz_load_outline(context_,pdf_);
        if(root)todo.emplace_back(root,0);
        while(!todo.empty()&&r.outline.size()<4096) {
            auto [entry,depth]=todo.back();todo.pop_back();
            int page=-1;
            if(entry->uri&&entry->uri[0]=='#') {float x=0,y=0;page=fz_page_number_from_location(context_,pdf_,fz_resolve_link(context_,pdf_,entry->uri,&x,&y));}
            r.outline.push_back({wide(entry->title?entry->title:""),page,depth});
            if(entry->next)todo.emplace_back(entry->next,depth);
            if(entry->down&&depth<32)todo.emplace_back(entry->down,depth+1);
        }
        if(!todo.empty())r.message=L"Outline truncated at 4,096 entries or 32 levels.";
    }
    fz_always(context_){fz_drop_outline(context_,root);}
    fz_catch(context_){r.message=wide(fz_caught_message(context_));}
    publish(std::move(r));
}
void Renderer::searchPage(int page,const std::string& query,uint64_t request,uint32_t flags) {
    RenderResult r;r.document=document_;r.request=request;r.key.page=page;r.kind=RenderResult::Kind::Search;
    fz_try(context_) {
        auto text=textPage(page);
        if(text&&!cookie_.abort) {
            if(flags==0) {
                struct Hits {TextBox* boxes;fz_cookie& cookie;fz_rect origin;int number,count;};
                TextBox boxes[1024];
                Hits hits{boxes,cookie_,boxes_[page],0,0};
                fz_search_stext_page_cb(context_,text,query.c_str(),[](fz_context*,void* opaque,int n,fz_quad* quads) {
                    auto& h=*static_cast<Hits*>(opaque);
                    for(int i=0;i<n&&!h.cookie.abort&&h.count<1024;++i) {
                        const auto b=fz_rect_from_quad(quads[i]);
                        h.boxes[h.count++]={b.x0-h.origin.x0,b.y0-h.origin.y0,b.x1-h.origin.x0,b.y1-h.origin.y0,0,h.number};
                    }
                    ++h.number;return h.cookie.abort||h.count>=1024?1:0;
                },&hits);
                r.boxes.assign(boxes,boxes+hits.count);
                if(hits.count>0&&!cookie_.abort)r.snippets=buildSearchSnippets(text,boxes_[page],r.boxes,hits.number);
                if(hits.count==1024)r.message=L"Page search results limited to 1,024 highlight segments.";
            } else {
                const bool matchCase=(flags&SearchMatchCase)!=0;
                const bool wholeWord=(flags&SearchWholeWord)!=0;
                const auto needle=normalizeQueryUtf32(query,matchCase);
                const auto fp=flattenTextPage(text,boxes_[page]);
                const int n=static_cast<int>(fp.chars.size());
                const int m=static_cast<int>(needle.size());
                if(m>0&&n>=m) {
                    int hitIndex=0;
                    for(int i=0;i<=n-m&&!cookie_.abort&&r.boxes.size()<1024;++i) {
                        bool matched=true;
                        for(int j=0;j<m;++j) {
                            if(foldChar(fp.chars[i+j].c,matchCase)!=needle[j]){matched=false;break;}
                        }
                        if(!matched)continue;
                        if(wholeWord) {
                            if(i>0&&isSearchWordChar(fp.chars[i-1].c))continue;
                            if(i+m<n&&isSearchWordChar(fp.chars[i+m].c))continue;
                        }
                        // Merge contiguous characters on each line into clean segment rects.
                        int curLine=-2;
                        TextBox seg{};
                        bool hasSeg=false;
                        for(int j=0;j<m&&r.boxes.size()<1024;++j) {
                            const auto& fc=fp.chars[i+j];
                            if(!fc.hasPos)continue;
                            if(!hasSeg||fc.lineId!=curLine) {
                                if(hasSeg)r.boxes.push_back(seg);
                                seg={fc.x0,fc.y0,fc.x1,fc.y1,0,hitIndex};
                                curLine=fc.lineId;hasSeg=true;
                            } else {
                                seg.x0=std::min(seg.x0,fc.x0);seg.y0=std::min(seg.y0,fc.y0);
                                seg.x1=std::max(seg.x1,fc.x1);seg.y1=std::max(seg.y1,fc.y1);
                            }
                        }
                        if(hasSeg&&r.boxes.size()<1024) {
                            r.boxes.push_back(seg);
                            r.snippets.push_back(formatSnippetRange(fp.chars,i,i+m-1));
                            ++hitIndex;
                        }
                        i+=m-1;
                    }
                    if(r.boxes.size()>=1024)r.message=L"Page search results limited to 1,024 highlight segments.";
                }
            }
        }
    }
    fz_catch(context_){r.message=L"Search skipped page "+std::to_wstring(page+1)+L": "+wide(fz_caught_message(context_));}
    {
        std::lock_guard lock(mutex_);
        if(!cookie_.abort&&request==searchRequest_&&document_==requestedDocument_) {
            ++searchVisited_;publishLocked(std::move(r));
        }
    }
    trimCaches();
}
void Renderer::renderOne(fz_context* ctx, fz_display_list* dl, fz_rect pageBox, PageSize rawSize, const TileKey& key, fz_cookie& cookie) {
    if (cookie.abort || !current(document_)) { ++cancelled_; return; }
    const PageSize effSize = rotatedSize(rawSize, key.rotation);
    RenderResult out;
    out.kind = RenderResult::Kind::Tile;
    out.document = document_;
    out.key = key;
    out.size = rawSize;
    out.scale = key.preview() ? static_cast<double>(key.scale<0?std::clamp(-key.scale,32,PreviewSize):PreviewSize) / std::max(effSize.width, effSize.height)
                             : static_cast<double>(key.scale) / 1024.0;
    const auto scale = static_cast<float>(out.scale);
    const int pageWidth = static_cast<int>(std::ceil(effSize.width * scale));
    const int pageHeight = static_cast<int>(std::ceil(effSize.height * scale));
    fz_irect box = key.preview() ? fz_irect{0, 0, pageWidth, pageHeight}
        : fz_irect{std::max(0, key.x - 1), std::max(0, key.y - 1),
                   std::min(pageWidth, key.x + TileSize + 1), std::min(pageHeight, key.y + TileSize + 1)};
    if (box.x1 <= box.x0 || box.y1 <= box.y0) return;
    out.x = box.x0; out.y = box.y0;
    out.width = box.x1 - box.x0; out.height = box.y1 - box.y0;
    out.pixels.resize(static_cast<size_t>(out.width) * out.height * 4);
    fz_pixmap* pixmap = nullptr;
    fz_device* dev = nullptr;
    fz_matrix transform = fz_translate(-pageBox.x0, -pageBox.y0);
    if (normalizeRotation(key.rotation) != 0)
        transform = fz_concat(transform, rotationMatrix(key.rotation, rawSize.width, rawSize.height));
    transform = fz_concat(transform, fz_scale(scale, scale));
    int success = 1;
    fz_var(pixmap);
    fz_var(dev);
    fz_var(success);
    fz_try(ctx) {
        pixmap = fz_new_pixmap_with_bbox_and_data(ctx, fz_device_bgr(ctx), box, nullptr, 1, out.pixels.data());
        fz_clear_pixmap_with_value(ctx, pixmap, 255);
        dev = fz_new_draw_device(ctx, fz_identity, pixmap);
        fz_run_display_list(ctx, dl, dev, transform, fz_rect_from_irect(box), &cookie);
        fz_close_device(ctx, dev);
    }
    fz_always(ctx) { fz_drop_device(ctx, dev); fz_drop_pixmap(ctx, pixmap); }
    fz_catch(ctx) { success = 0; out.message = wide(fz_caught_message(ctx)); }
    if (cookie.abort || !current(document_)) { ++cancelled_; return; }
    if (!success || cookie.errors || cookie.incomplete) {
        out.kind = RenderResult::Kind::Error;
        if (out.message.empty()) out.message = L"MuPDF reported incomplete page rendering. The file may be damaged.";
        out.pixels.clear();
    } else ++rendered_;
    publish(std::move(out));
}
void Renderer::renderSnapshot(const SnapshotJob& job) {
    RenderResult out;
    out.kind = RenderResult::Kind::Snapshot;
    out.document = document_;
    out.request = job.request;
    const auto& req = job.req;
    out.key.page = req.page;
    out.key.rotation = normalizeRotation(req.rotation);
    PageSize rawSize;
    if (!bounds(req.page, rawSize) || !displayList(req.page)) {
        out.message = L"Could not prepare the page for snapshot.";
        publish(std::move(out));
        return;
    }
    const PageSize effSize = rotatedSize(rawSize, req.rotation);
    const auto rx = rotateBox(TextBox{req.x0, req.y0, req.x1, req.y1, 0, -1}, rawSize.width, rawSize.height, req.rotation);
    const float x0 = std::clamp(rx.x0, 0.0f, effSize.width);
    const float y0 = std::clamp(rx.y0, 0.0f, effSize.height);
    const float x1 = std::clamp(rx.x1, 0.0f, effSize.width);
    const float y1 = std::clamp(rx.y1, 0.0f, effSize.height);
    if (x1 - x0 < 1.0f || y1 - y0 < 1.0f) {
        out.message = L"Selected snapshot region is too small.";
        publish(std::move(out));
        return;
    }
    double scale = std::clamp(static_cast<double>(req.dpi), 72.0, 300.0) / 72.0;
    const double maxDim = 2048.0;
    if ((x1 - x0) * scale > maxDim) scale = maxDim / (x1 - x0);
    if ((y1 - y0) * scale > maxDim) scale = maxDim / (y1 - y0);
    const int px0 = static_cast<int>(std::floor(x0 * scale));
    const int py0 = static_cast<int>(std::floor(y0 * scale));
    const int px1 = std::max(px0 + 1, static_cast<int>(std::ceil(x1 * scale)));
    const int py1 = std::max(py0 + 1, static_cast<int>(std::ceil(y1 * scale)));
    const int w = std::min(2048, px1 - px0);
    const int h = std::min(2048, py1 - py0);
    out.width = w; out.height = h; out.scale = scale; out.size = rawSize;
    out.pixels.resize(static_cast<size_t>(w) * h * 4);
    const fz_irect box{px0, py0, px0 + w, py0 + h};
    fz_matrix transform = fz_translate(-boxes_[req.page].x0, -boxes_[req.page].y0);
    if (normalizeRotation(req.rotation) != 0)
        transform = fz_concat(transform, rotationMatrix(req.rotation, rawSize.width, rawSize.height));
    transform = fz_concat(transform, fz_scale(static_cast<float>(scale), static_cast<float>(scale)));
    fz_pixmap* pixmap = nullptr;
    fz_device* dev = nullptr;
    fz_var(pixmap); fz_var(dev);
    fz_try(context_) {
        pixmap = fz_new_pixmap_with_bbox_and_data(context_, fz_device_bgr(context_), box, nullptr, 1, out.pixels.data());
        fz_clear_pixmap_with_value(context_, pixmap, 255);
        dev = fz_new_draw_device(context_, fz_identity, pixmap);
        fz_run_display_list(context_, list_, dev, transform, fz_rect_from_irect(box), &cookie_);
        fz_close_device(context_, dev);
    }
    fz_always(context_) { fz_drop_device(context_, dev); fz_drop_pixmap(context_, pixmap); }
    fz_catch(context_) { out.message = wide(fz_caught_message(context_)); out.pixels.clear(); }
    if (!cookie_.abort && current(document_)) publish(std::move(out));
}
void Renderer::poolLoop(fz_context* ctx) {
    uint64_t seenToken = 0;
    for (;;) {
        {
            std::unique_lock lock(poolMutex_);
            poolWake_.wait(lock, [&] { return poolStopping_ || batchToken_ != seenToken; });
            if (poolStopping_) break;
            seenToken = batchToken_;
        }
        for (;;) {
            const size_t idx = batchNext_.fetch_add(1, std::memory_order_relaxed);
            if (idx >= batchCount_) break;
            if (batchItems_[idx].ready)
                renderOne(ctx, batchItems_[idx].dl, batchItems_[idx].pageBox, batchItems_[idx].rawSize, activeTiles_[idx].key, activeTiles_[idx].cookie);
        }
        {
            std::lock_guard lock(poolMutex_);
            if (--batchActiveThreads_ == 0) batchDone_.notify_one();
        }
    }
    fz_drop_context(ctx);
}
void Renderer::renderBatch(const std::vector<TileKey>& keys) {
    if (keys.empty()) return;
    // Prepare finalized immutable display lists for every page represented in this wave,
    // allowing Page Grid, Two-Up, and Continuous Scroll to rasterize across pages in parallel.
    batchItems_.assign(keys.size(), {});
    std::unordered_map<int, std::pair<fz_display_list*, PageSize>> prepared;
    size_t readyCount = 0;
    for (size_t i = 0; i < keys.size(); ++i) {
        if (cookie_.abort || !current(document_)) break;
        const int page = keys[i].page;
        auto it = prepared.find(page);
        if (it == prepared.end()) {
            PageSize rawSize;
            const bool hadBounds = page >= 0 && page < pageCount_ && known_[page];
            if (!bounds(page, rawSize)) { prepared.emplace(page, std::make_pair(nullptr, PageSize{})); continue; }
            if (!hadBounds) {
                RenderResult geometry;
                geometry.kind = RenderResult::Kind::Bounds;
                geometry.document = document_;
                geometry.key = keys[i];
                geometry.size = rawSize;
                publish(std::move(geometry));
            }
            if (!displayList(page)) { prepared.emplace(page, std::make_pair(nullptr, rawSize)); continue; }
            it = prepared.emplace(page, std::make_pair(fz_keep_display_list(context_, list_), rawSize)).first;
        }
        if (it->second.first) {
            batchItems_[i] = {it->second.first, boxes_[page], it->second.second, true};
            ++readyCount;
        }
    }
    auto releasePrepared = [&] {
        for (auto& [p, entry] : prepared) if (entry.first) fz_drop_display_list(context_, entry.first);
        batchItems_.clear();
    };
    if (readyCount == 0 || cookie_.abort || !current(document_)) {
        releasePrepared();
        return;
    }
    if (readyCount == 1 || pool_.empty()) {
        for (size_t i = 0; i < keys.size(); ++i) {
            if (batchItems_[i].ready)
                renderOne(context_, batchItems_[i].dl, batchItems_[i].pageBox, batchItems_[i].rawSize, activeTiles_[i].key, activeTiles_[i].cookie);
        }
        releasePrepared();
        return;
    }
    {
        std::lock_guard lock(poolMutex_);
        batchCount_ = keys.size();
        batchNext_.store(0, std::memory_order_relaxed);
        batchActiveThreads_ = pool_.size() + 1;
        ++batchToken_;
    }
    poolWake_.notify_all();
    for (;;) {
        const size_t idx = batchNext_.fetch_add(1, std::memory_order_relaxed);
        if (idx >= batchCount_) break;
        if (batchItems_[idx].ready)
            renderOne(context_, batchItems_[idx].dl, batchItems_[idx].pageBox, batchItems_[idx].rawSize, activeTiles_[idx].key, activeTiles_[idx].cookie);
    }
    {
        std::unique_lock lock(poolMutex_);
        if (--batchActiveThreads_ > 0)
            batchDone_.wait(lock, [&] { return batchActiveThreads_ == 0; });
        batchCount_ = 0;
    }
    releasePrepared();
}
void Renderer::run() {
    const fz_alloc_context allocator{this, allocate, reallocate, release};
    const fz_locks_context locks{this, lockMuPdf, unlockMuPdf};
    context_ = fz_new_context(&allocator, &locks, 48 * MiB);
    if (!context_) {
        std::unique_lock lock(mutex_);
        wake_.wait(lock, [&] { return stopping_ || openJob_.has_value(); });
        const uint64_t id = requestedDocument_;
        lock.unlock();
        RenderResult error;
        error.document = id;
        error.message = L"Could not allocate the MuPDF renderer.";
        publish(std::move(error));
        return;
    }
    fz_set_warning_callback(context_, logMessage, this);
    fz_set_error_callback(context_, logMessage, this);

    const unsigned hw = std::thread::hardware_concurrency();
    const size_t poolWorkers = static_cast<size_t>(std::clamp<int>(static_cast<int>(hw ? hw / 2 : 2), 2, 4) - 1);
    for (size_t i = 0; i < poolWorkers; ++i) {
        fz_context* cloned = fz_clone_context(context_);
        if (cloned) pool_.emplace_back(&Renderer::poolLoop, this, cloned);
    }

    for (;;) {
        std::optional<OpenJob> open;
        std::vector<TileKey> batchKeys;
        std::optional<PrintJob> printing;
        std::optional<SnapshotJob> snapshot;
        std::optional<TextJob> textJob;std::optional<uint64_t> outlineJob;
        std::string query;uint64_t request=0;uint32_t sFlags=0;int page=0;bool trim=false;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return stopping_ || openJob_ || (results_.size()<12&&(printJob_||snapshotJob_||!requests_.empty()||!textJobs_.empty()||outlineJob_||!searchQuery_.empty()||trim_)); });
            if (stopping_) break;
            if (openJob_) { open = std::move(openJob_); openJob_.reset(); }
            else if(printJob_) {
                printing=printJob_;printJob_.reset();activePrint_=printing->ticket;
            }
            else if(snapshotJob_) {
                snapshot=snapshotJob_;snapshotJob_.reset();
            }
            else if(!requests_.empty()) {
                const size_t maxWave = pool_.size() + 1;
                const int targetPage = requests_.front().page;
                batchKeys.push_back(requests_.front());
                requests_.pop_front();
                // Prefer same-page tiles first so single-page zooms share one display list,
                // then fill remaining worker slots with adjacent visible pages (Grid / Two-Up).
                for (auto it = requests_.begin(); it != requests_.end() && batchKeys.size() < maxWave; ) {
                    if (it->page == targetPage) {
                        batchKeys.push_back(*it);
                        it = requests_.erase(it);
                    } else {
                        ++it;
                    }
                }
                while (!requests_.empty() && batchKeys.size() < maxWave) {
                    batchKeys.push_back(requests_.front());
                    requests_.pop_front();
                }
                activeTiles_.clear();
                activeTiles_.reserve(batchKeys.size());
                for (const auto& k : batchKeys) activeTiles_.push_back({k, {}});
            }else if(trim_)trim=true;
            else if(!textJobs_.empty()){textJob=textJobs_.front();textJobs_.pop_front();}
            else if(outlineJob_){outlineJob=outlineJob_;outlineJob_.reset();}
            else if(!searchQuery_.empty()) {
                if(!pdf_||searchVisited_>=pageCount_) {
                    searchQuery_.clear();
                    RenderResult done;done.kind=RenderResult::Kind::SearchDone;done.document=document_;done.request=searchRequest_;
                    publishLocked(std::move(done));continue;
                }
                query=searchQuery_;request=searchRequest_;sFlags=searchFlags_;
                page=(std::clamp(searchStart_,0,pageCount_-1)+searchVisited_)%pageCount_;
            }
            cookie_={};cookieActive_=printing.has_value()||snapshot.has_value()||!batchKeys.empty()||textJob.has_value()||!query.empty();
        }
        try {
            if (open) {load(*open);closeJobHandle(open);if(!open->password.empty())SecureZeroMemory(open->password.data(),open->password.size());}
            else if (printing) renderPrint(*printing);
            else if (snapshot && pdf_) renderSnapshot(*snapshot);
            else if (!batchKeys.empty() && pdf_) renderBatch(batchKeys);
            else {
                if(trim){
                    trimCaches();{std::lock_guard lock(mutex_);trim_=false;}
                    RenderResult stats;stats.kind=RenderResult::Kind::Stats;stats.document=document_;publish(std::move(stats));
                }
                else if(pdf_&&textJob) {
                    extract(textJob->page,textJob->request,textJob->fullText);
                    if(cookie_.abort) {std::lock_guard lock(mutex_);if(!openJob_&&textJobs_.empty())textJobs_.push_back(*textJob);}
                }
                else if(pdf_&&outlineJob)readOutline(*outlineJob);
                else if(pdf_&&!query.empty())searchPage(page,query,request,sFlags);
            }
        } catch (const std::exception& ex) {
            RenderResult error;
            error.document = document_;
            if(printing){error.kind=RenderResult::Kind::PrintError;error.request=printing->ticket;releasePrint();}
            else if(snapshot){error.kind=RenderResult::Kind::Snapshot;error.request=snapshot->request;}
            error.message = L"Renderer resource failure: " + wide(ex.what());
            std::lock_guard lock(mutex_);
            if(query.empty())publishLocked(std::move(error));
            else if(request==searchRequest_){
                searchQuery_.clear();error.kind=RenderResult::Kind::SearchDone;error.request=request;publishLocked(std::move(error));
            }
        }
        {
            std::lock_guard lock(mutex_);
            cookieActive_ = false;
            activePrint_=0;
            activeTiles_.clear();
        }
    }
    {
        std::lock_guard lock(poolMutex_);
        poolStopping_ = true;
    }
    poolWake_.notify_all();
    for (auto& t : pool_) if (t.joinable()) t.join();
    pool_.clear();
    closeDocument();
    fz_drop_context(context_);
    context_ = nullptr;
}
}
