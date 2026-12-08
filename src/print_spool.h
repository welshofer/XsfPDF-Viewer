#pragma once
#include "print_plan.h"
#include <concepts>

namespace scout {
// Source: the authenticated worker. Sink: one printer DC, owned by the spool thread.
template<class Source, class Sink, class Progress>
void spoolPrintedPages(Source& source, Sink& sink, const std::vector<PrintRange>& selection, int pageCount,
                       PrintSizing sizing, PrintPermission permission, Progress progress,
                       uint32_t copies = 1, bool collate = false, int viewRotation = 0) {
    auto ranges=printRanges(selection,pageCount);
    auto sequence=expandPrintPages(ranges,copies,collate);
    if (permission == PrintPermission::None) throw std::runtime_error("Printing is not permitted by this PDF.");
    source.check();
    const auto metrics=sink.metrics();
    bool started=false;
    const auto total=static_cast<uint32_t>(sequence.size());
    uint32_t index=0;
    try {
        for (uint32_t page : sequence) {
            source.check();
            ++index;
            if constexpr (std::invocable<Progress, uint32_t, uint32_t, uint32_t>)
                progress(page, index, total);
            else
                progress(page);
            // Confirm geometry, permissions and the file identity before StartDoc (not just before output).
            const auto idx=static_cast<int>(page)-1;
            auto plan=planPrintedPage(source.measure(idx),idx,metrics,sizing,permission,viewRotation);
            source.check();
            if (!started) { sink.beginDocument(); started=true; }
            source.check();
            sink.beginPage();
            for (auto b=plan.band; b.y<b.rasterHeight; b.y+=b.height) {
                b.height=std::min(plan.rows,b.rasterHeight-b.y);
                source.check();
                auto pixels=source.raster(b);
                source.check();
                const int top=plan.deviceY(b.y), bottom=plan.deviceY(b.y+b.height);
                sink.writeBand(b,pixels,top,metrics.width,bottom-top);
            }
            source.check();
            sink.endPage();
        }
        source.check();
        sink.endDocument();
    } catch (...) {
        if (started) sink.abortDocument();
        throw;
    }
}
}
