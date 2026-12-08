#pragma once
#include <chrono>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace scout {
struct FolderTicket {
    uint64_t node, revision, selection;
    bool current(uint64_t revisionNow,uint64_t selectedNode,uint64_t selectionNow) const {
        return revision==revisionNow && (!selection||(node==selectedNode&&selection==selectionNow));
    }
};

// Keep the cursor with the immutable scan, not the current selection. A collapsed
// or reselected node can continue a partial list without duplicating its prefix.
struct FolderBatch {
    std::vector<std::wstring> names;
    size_t next=0;
    template<class Append> bool appendSlice(Append append) {
        using Clock=std::chrono::steady_clock;
        const auto until=Clock::now()+std::chrono::milliseconds(4);
        for(unsigned n=0;next<names.size()&&n<64;++n) {
            append(names[next++]);
            if(Clock::now()>=until)break;
        }
        return next==names.size();
    }
};
}
