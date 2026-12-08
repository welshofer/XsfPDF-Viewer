#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <stdexcept>

namespace scout::ipc {
constexpr uint32_t TileSlotCount = 12;
constexpr uint32_t TileSlotBytes = 514 * 514 * 4;
constexpr uint32_t TileSlotStride = 1060864; // 4096-aligned >= TileSlotBytes
constexpr uint32_t TileHeaderBytes = 4096;
constexpr uint32_t TileRingTotalBytes = TileHeaderBytes + TileSlotCount * TileSlotStride;

struct TileRingHeader {
    volatile LONG slotState[TileSlotCount]; // 0 = Free, 1 = Occupied
};

class TileRing {
public:
    TileRing() = default;
    ~TileRing() { close(); }
    TileRing(const TileRing&) = delete;
    TileRing& operator=(const TileRing&) = delete;

    void create() {
        close();
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, TileRingTotalBytes, nullptr);
        if (!mapping_) throw std::runtime_error("Could not create tile shared memory.");
        freeEvent_ = CreateEventW(&sa, FALSE, FALSE, nullptr);
        if (!freeEvent_) { close(); throw std::runtime_error("Could not create tile ring event."); }
        base_ = static_cast<unsigned char*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, TileRingTotalBytes));
        if (!base_) { close(); throw std::runtime_error("Could not map tile shared memory."); }
        std::memset(base_, 0, sizeof(TileRingHeader));
    }

    bool attach(HANDLE mapping, HANDLE freeEvent) {
        close();
        if (!mapping || mapping == INVALID_HANDLE_VALUE || !freeEvent || freeEvent == INVALID_HANDLE_VALUE) return false;
        mapping_ = mapping;
        freeEvent_ = freeEvent;
        base_ = static_cast<unsigned char*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, TileRingTotalBytes));
        if (!base_) { close(); return false; }
        return true;
    }

    void close() {
        if (base_) { UnmapViewOfFile(base_); base_ = nullptr; }
        if (freeEvent_) { CloseHandle(freeEvent_); freeEvent_ = nullptr; }
        if (mapping_) { CloseHandle(mapping_); mapping_ = nullptr; }
        cursor_ = 0;
    }

    bool valid() const { return base_ != nullptr && freeEvent_ != nullptr; }
    HANDLE mappingHandle() const { return mapping_; }
    HANDLE eventHandle() const { return freeEvent_; }

    bool claimSlot(uint32_t& outSlot, const std::atomic<bool>& stop) {
        if (!valid()) return false;
        auto* hdr = reinterpret_cast<TileRingHeader*>(base_);
        while (!stop.load(std::memory_order_relaxed)) {
            for (uint32_t i = 0; i < TileSlotCount; ++i) {
                const uint32_t slot = (cursor_ + i) % TileSlotCount;
                if (InterlockedCompareExchange(&hdr->slotState[slot], 1, 0) == 0) {
                    cursor_ = (slot + 1) % TileSlotCount;
                    outSlot = slot;
                    return true;
                }
            }
            WaitForSingleObject(freeEvent_, 20);
        }
        return false;
    }

    void writeSlot(uint32_t slot, const void* pixels, size_t bytes) {
        if (!valid() || slot >= TileSlotCount || bytes > TileSlotBytes)
            throw std::runtime_error("Invalid shared-memory tile write.");
        if (bytes) std::memcpy(slotPtr(slot), pixels, bytes);
    }

    void readAndRelease(uint32_t slot, void* dst, size_t bytes) {
        if (!valid() || slot >= TileSlotCount || bytes > TileSlotBytes)
            throw std::runtime_error("Invalid shared-memory tile slot.");
        if (bytes) std::memcpy(dst, slotPtr(slot), bytes);
        auto* hdr = reinterpret_cast<TileRingHeader*>(base_);
        InterlockedExchange(&hdr->slotState[slot], 0);
        SetEvent(freeEvent_);
    }

private:
    unsigned char* slotPtr(uint32_t slot) const {
        return base_ + TileHeaderBytes + static_cast<size_t>(slot) * TileSlotStride;
    }
    HANDLE mapping_ = nullptr;
    HANDLE freeEvent_ = nullptr;
    unsigned char* base_ = nullptr;
    uint32_t cursor_ = 0;
};
}
