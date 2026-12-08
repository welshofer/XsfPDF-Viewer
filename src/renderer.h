#pragma once
#include <windows.h>
#include "render_types.h"
#include "file_identity.h"
#ifdef XSF_RENDER_WORKER
#include <mupdf/fitz.h>
#include <array>
#include <functional>
#else
#include "print_channel.h"
#include "tile_shm.h"
#endif
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#include "layout.h"

namespace scout {
#ifdef XSF_RENDER_WORKER
class Renderer {
public:
    explicit Renderer(std::function<void()> onResult = {});
    ~Renderer();
    void open(uint64_t generation, const std::wstring& path, const std::string& password = {});
    void openHandle(uint64_t generation, HANDLE file, const std::string& password = {});
    void request(const std::vector<TileKey>& keys);
    std::vector<RenderResult> drain();
    void stop();
    void text(int page,uint64_t request,bool fullText=true);
    void outline(uint64_t request);
    void search(std::string query,uint64_t request,int startPage=0,uint32_t flags=0);
    void snapshot(uint64_t request,const SnapshotRequest& req);
    void trim();
    void budget(size_t bytes);
    void print(uint64_t ticket, PrintOperation operation, const PrintBand& band);
    size_t memory() const { return allocated_.load(); }
    size_t peakMemory() const { return peak_.load(); }
    uint64_t rendered() const { return rendered_.load(); }
    uint64_t cancelled() const { return cancelled_.load(); }
private:
    struct OpenJob { uint64_t document=0; std::wstring path; HANDLE file=INVALID_HANDLE_VALUE; std::string password; };
    struct TextJob { int page=0; uint64_t request=0; bool fullText=true; };
    struct SnapshotJob { uint64_t request=0; SnapshotRequest req; };
    struct ActiveTile { TileKey key; fz_cookie cookie{}; };
    struct BatchItem { fz_display_list* dl=nullptr; fz_rect pageBox{}; PageSize rawSize{}; bool ready=false; };
    struct alignas(max_align_t) Allocation { size_t size; int tag; };
    static void* allocate(void*, size_t);
    static void* reallocate(void*, void*, size_t);
    static void release(void*, void*);
    static void lockMuPdf(void*, int);
    static void unlockMuPdf(void*, int);
    static void logMessage(void*, const char*);
    static void closeJobHandle(std::optional<OpenJob>& job);
    void run();
    void poolLoop(fz_context* ctx);
    void load(OpenJob&);
    void closeDocument();
    bool bounds(int page, PageSize& size);
    bool displayList(int page);
    void renderOne(fz_context* ctx, fz_display_list* dl, fz_rect pageBox, PageSize rawSize, const TileKey& key, fz_cookie& cookie);
    void renderBatch(const std::vector<TileKey>& keys);
    void renderSnapshot(const SnapshotJob& job);
    void extract(int page,uint64_t request,bool fullText);
    void readOutline(uint64_t request);
    void searchPage(int page,const std::string& query,uint64_t request,uint32_t flags);
    fz_stext_page* textPage(int page);
    void trimCaches();
    void publish(RenderResult result);
    void publishLocked(RenderResult result);
    void cancelLocked();
    struct PrintJob { uint64_t ticket; PrintOperation operation; PrintBand band; };
    void renderPrint(const PrintJob& job);
    void releasePrint();
    bool current(uint64_t generation);
    std::function<void()> onResult_;
    std::array<std::mutex, FZ_LOCK_MAX> fzLocks_;
    std::thread thread_;
    std::vector<std::thread> pool_;
    std::mutex mutex_, poolMutex_;
    std::condition_variable wake_, poolWake_, batchDone_;
    bool stopping_ = false, poolStopping_ = false;
    uint64_t requestedDocument_ = 0, document_ = 0;
    std::optional<OpenJob> openJob_;
    std::deque<TileKey> requests_;
    std::vector<TileKey> wanted_;
    std::deque<RenderResult> results_;
    std::vector<ActiveTile> activeTiles_;
    std::vector<BatchItem> batchItems_;
    bool cookieActive_ = false;
    fz_cookie cookie_{};
    uint64_t batchToken_ = 0;
    size_t batchCount_ = 0;
    std::atomic<size_t> batchNext_{0};
    size_t batchActiveThreads_ = 0;
    fz_context* context_ = nullptr;
    fz_document* pdf_ = nullptr;
    FileIdentity loadedFile_;
    PrintPermission printPermission_=PrintPermission::None;
    std::optional<PrintJob> printJob_;
    std::optional<SnapshotJob> snapshotJob_;
    uint64_t activePrint_=0, printOwner_=0;
    fz_display_list* printList_=nullptr;
    fz_rect printBox_{};
    int printPage_=-1;
    fz_display_list* list_ = nullptr;
    int listPage_ = -1, pageCount_ = 0;
    struct ListEntry { int page; fz_display_list* list; uint64_t used; };
    std::vector<ListEntry> lists_;
    fz_stext_page* text_=nullptr;
    int textPage_=-1;
    std::atomic<size_t> parsedBytes_{0},textBytes_{0};
    uint64_t cacheClock_=0,listHits_=0;
    std::deque<TextJob> textJobs_;
    std::optional<uint64_t> outlineJob_;
    std::string searchQuery_;
    uint64_t searchRequest_=0;
    uint32_t searchFlags_=0;
    int searchStart_=0,searchVisited_=0;
    std::atomic<bool> trim_{false};
    std::atomic<size_t> parsedLimit_{16*MiB};
    std::atomic<size_t> allocationLimit_{RenderMemoryLimit};
    std::vector<fz_rect> boxes_;
    std::vector<bool> known_;
    std::atomic<size_t> allocated_{0}, peak_{0};
    std::atomic<uint64_t> rendered_{0}, cancelled_{0};
};
#else
class Renderer {
public:
    explicit Renderer(HWND window);
    ~Renderer();
    void prewarm();
    void open(uint64_t,const std::wstring&,const std::string& password={});
    void request(const std::vector<TileKey>&);
    void text(int page,uint64_t request,bool fullText=true);
    void outline(uint64_t request);
    void search(std::string query,uint64_t request,int startPage=0,uint32_t flags=0);
    void snapshot(uint64_t request,const SnapshotRequest& req);
    void trim();
    void budget(size_t bytes);
    void cancel();
    std::shared_ptr<PrintChannel> beginPrint(uint64_t generation);
    void stop();
    std::vector<RenderResult> drain();
    size_t memory() const { return allocated_; }
    size_t peakMemory() const { return peak_; }
    uint64_t rendered() const { return rendered_; }
    uint64_t cancelled() const { return cancelled_; }
    DWORD pid() const { return pid_; }
    uint64_t lastResponse() const { return responseAt_; }
    size_t privateBytes() const;
    size_t parsedBytes() const { return parsedBytes_; }
    uint64_t listHits() const { return listHits_; }
    bool failed() const { return failed_; }
private:
    struct Command {
        uint32_t type=0;
        uint64_t document=0,request=0;
        int page=0;
        uint32_t flags=0;
        bool fullText=true;
        std::wstring path;
        std::string secret;
        std::vector<TileKey> keys;
        PrintBand printBand;
        SnapshotRequest snapshotReq;
    };
    void enqueue(Command);
    void run();
    void read();
    void startProcess();
    void endProcess();
    void failure(const std::wstring&);
    void releasePrintPin();
    std::shared_ptr<PrintChannel> printChannel();
    HWND window_;
    std::mutex mutex_,processMutex_;
    std::condition_variable wake_,space_;
    std::deque<Command> commands_;
    std::deque<RenderResult> results_;
    std::thread writer_,reader_;
    std::atomic<bool> stopping_{false},failed_{false},ending_{false};
    std::atomic<uint64_t> generation_{0},responseAt_{0};
    std::atomic<size_t> allocated_{0},peak_{0},parsedBytes_{0};
    std::atomic<uint64_t> rendered_{0},cancelled_{0},listHits_{0};
    std::atomic<DWORD> pid_{0};
    HANDLE process_=nullptr,job_=nullptr,input_=nullptr,output_=nullptr;
    ipc::TileRing shm_;
    std::wstring openPath_;
    FileIdentity openIdentity_;
    HANDLE printPin_=INVALID_HANDLE_VALUE;
    uint64_t printPinTicket_=0;
    std::vector<TileKey> wanted_;
    std::shared_ptr<PrintChannel> print_;
    uint64_t nextPrint_=0;
};
#endif
}
