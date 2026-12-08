#pragma once
#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace scout {
struct PrimaryWindowSlot {
    DWORD pid = 0;
    uint64_t hwnd = 0;
};

class SingleInstance {
public:
    static constexpr ULONG_PTR OpenTabData = 6;
    static constexpr ULONG_PTR ActivateData = 7;

    // Holds a short-lived startup mutex across tryHandoff -> window creation -> registerPrimary
    // so simultaneous Explorer opens do not race into duplicate windows.
    class StartupGate {
    public:
        StartupGate() = default;
        ~StartupGate() { release(); }
        StartupGate(const StartupGate&) = delete;
        StartupGate& operator=(const StartupGate&) = delete;

        bool acquire(DWORD timeoutMs = 5000) {
            release();
            mutex_ = CreateMutexW(nullptr, FALSE, L"Local\\XsfPDF.Startup.Mutex.v1");
            if (!mutex_) return false;
            const DWORD wait = WaitForSingleObject(mutex_, timeoutMs);
            if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
                CloseHandle(mutex_);
                mutex_ = nullptr;
                return false;
            }
            held_ = true;
            return true;
        }
        void release() {
            if (held_ && mutex_) ReleaseMutex(mutex_);
            held_ = false;
            if (mutex_) { CloseHandle(mutex_); mutex_ = nullptr; }
        }
    private:
        HANDLE mutex_ = nullptr;
        bool held_ = false;
    };

    SingleInstance() = default;
    ~SingleInstance() { unregister(); }
    SingleInstance(const SingleInstance&) = delete;
    SingleInstance& operator=(const SingleInstance&) = delete;

    static bool tryHandoff(const std::vector<std::wstring>& paths) {
        HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\XsfPDF.PrimaryWindow.Mutex.v1");
        if (!mutex) return false;
        const DWORD wait = WaitForSingleObject(mutex, 3000);
        if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
            CloseHandle(mutex);
            return false;
        }
        bool handedOff = false;
        HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, L"Local\\XsfPDF.PrimaryWindow.v1");
        if (mapping) {
            if (auto* slot = static_cast<const PrimaryWindowSlot*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(PrimaryWindowSlot)))) {
                HWND target = reinterpret_cast<HWND>(static_cast<uintptr_t>(slot->hwnd));
                DWORD ownerPid = 0;
                if (slot->pid && target && IsWindow(target) && GetWindowThreadProcessId(target, &ownerPid) && ownerPid == slot->pid) {
                    AllowSetForegroundWindow(ownerPid);
                    if (paths.empty()) {
                        wchar_t empty[1]{};
                        COPYDATASTRUCT cds{ActivateData, sizeof(empty), empty};
                        DWORD_PTR result = 0;
                        handedOff = SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
                            SMTO_ABORTIFHUNG, 4000, &result) != 0 && result != 0;
                    } else {
                        bool anySent = false;
                        for (const auto& p : paths) {
                            std::error_code ec;
                            auto full = std::filesystem::absolute(p, ec).lexically_normal().wstring();
                            if (ec) full = p;
                            if (full.size() > 32760) continue;
                            COPYDATASTRUCT cds{OpenTabData, static_cast<DWORD>((full.size() + 1) * sizeof(wchar_t)),
                                const_cast<wchar_t*>(full.c_str())};
                            DWORD_PTR result = 0;
                            if (SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds),
                                    SMTO_ABORTIFHUNG, 4000, &result) != 0 && result != 0)
                                anySent = true;
                        }
                        handedOff = anySent;
                    }
                }
                UnmapViewOfFile(slot);
            }
            CloseHandle(mapping);
        }
        ReleaseMutex(mutex);
        CloseHandle(mutex);
        return handedOff;
    }

    void registerPrimary(HWND hwnd) {
        unregister();
        if (!hwnd) return;
        mutex_ = CreateMutexW(nullptr, FALSE, L"Local\\XsfPDF.PrimaryWindow.Mutex.v1");
        if (!mutex_) return;
        const DWORD wait = WaitForSingleObject(mutex_, 3000);
        if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
            CloseHandle(mutex_); mutex_ = nullptr; return;
        }
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(PrimaryWindowSlot), L"Local\\XsfPDF.PrimaryWindow.v1");
        if (mapping_) {
            slot_ = static_cast<PrimaryWindowSlot*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(PrimaryWindowSlot)));
            if (slot_) {
                slot_->pid = GetCurrentProcessId();
                slot_->hwnd = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(hwnd));
            }
        }
        ReleaseMutex(mutex_);
    }

    void unregister() {
        if (mutex_) {
            const DWORD wait = WaitForSingleObject(mutex_, 1000);
            if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED) {
                if (slot_ && slot_->pid == GetCurrentProcessId()) {
                    slot_->pid = 0;
                    slot_->hwnd = 0;
                }
                ReleaseMutex(mutex_);
            }
        }
        if (slot_) { UnmapViewOfFile(slot_); slot_ = nullptr; }
        if (mapping_) { CloseHandle(mapping_); mapping_ = nullptr; }
        if (mutex_) { CloseHandle(mutex_); mutex_ = nullptr; }
    }

private:
    HANDLE mutex_ = nullptr;
    HANDLE mapping_ = nullptr;
    PrimaryWindowSlot* slot_ = nullptr;
};
}
