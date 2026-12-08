#pragma once
#include "render_types.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

namespace scout {
// A single background spooler pulls one band at a time from the open worker.
// close() disconnects the sender under this lock, so the spooler may safely
// outlive the window/Renderer if a printer driver blocks in Windows.
class PrintChannel {
public:
    using Send = std::function<void(PrintOperation, const PrintBand&)>;
    PrintChannel(uint64_t id, Send send) : ticket(id), send_(std::move(send)) {}
    const uint64_t ticket;
    bool closed() const { return closed_.load(); }
    void check() {
        if (closed()) { std::lock_guard lock(mutex_); throw std::runtime_error(reason_); }
    }
    void close(std::string reason) {
        std::lock_guard lock(mutex_);
        if (!send_) return;
        auto send=std::exchange(send_,{});
        reason_=std::move(reason); closed_=true; reply_.reset(); wake_.notify_all();
        send(PrintOperation::Release, {});
    }
    void deliver(RenderResult result) {
        std::lock_guard lock(mutex_);
        if (!closed_ && waiting_ && result.request == ticket) {
            reply_=std::move(result); wake_.notify_one();
        }
    }
    PageSize measure(int page) {
        PrintBand band; band.page=page;
        auto r=get(PrintOperation::Measure,band);
        if (r.kind != RenderResult::Kind::PrintGeometry || r.key.page != page || !r.size.known)
            throw std::runtime_error("Mismatched print page geometry from renderer.");
        return r.size;
    }
    std::vector<unsigned char> raster(const PrintBand& band) {
        auto r=get(PrintOperation::Draw,band);
        if (r.kind != RenderResult::Kind::PrintPixels || r.key.page != band.page || r.y != band.y ||
            r.width != band.width || r.height != band.height || !validPrintBandSize(r.width,r.height) ||
            r.pixels.size() != size_t(r.width)*r.height*4)
            throw std::runtime_error("Mismatched print band from renderer.");
        return std::move(r.pixels);
    }
private:
    RenderResult get(PrintOperation op, const PrintBand& band) {
        std::unique_lock lock(mutex_);
        if (!send_) throw std::runtime_error(reason_);
        if (waiting_) throw std::logic_error("A print raster request is already in flight.");
        waiting_=true;
        send_(op,band);
        bool ready=wake_.wait_for(lock,std::chrono::seconds(60),[&]{return closed_ || reply_.has_value();});
        waiting_=false;
        if (!ready) throw std::runtime_error("The PDF worker timed out while printing.");
        if (closed_) throw std::runtime_error(reason_);
        auto r=std::move(*reply_); reply_.reset();
        if (r.kind == RenderResult::Kind::PrintError) throw std::runtime_error(utf8(r.message));
        return r;
    }
    Send send_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::atomic<bool> closed_{false};
    bool waiting_=false;
    std::string reason_;
    std::optional<RenderResult> reply_;
};
}
