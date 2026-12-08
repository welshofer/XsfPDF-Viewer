#pragma once
#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace scout {
constexpr UINT BrowseMessage = WM_APP + 2;
struct FileEntry { std::wstring name; uint64_t bytes = 0; uint64_t modified = 0; };
struct FolderResult {
    uint64_t node = 0, selection = 0, revision = 0;
    std::wstring path, error;
    bool cancelled = false;
    std::vector<std::wstring> folders;
    std::vector<FileEntry> files;
};
class BrowserWorker {
public:
    explicit BrowserWorker(HWND window);
    ~BrowserWorker();
    void enumerate(uint64_t node, uint64_t selection, uint64_t revision, const std::wstring& path);
    std::vector<FolderResult> drain();
    void stop();
private:
    struct Job { uint64_t node, selection, revision; std::wstring path; };
    FolderResult scan(const Job&);
    void run();
    HWND window_;
    std::atomic<bool> stopping_{false};
    std::atomic<uint64_t> selectedGeneration_{0};
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::vector<FolderResult> results_;
    std::thread thread_;
};
std::wstring systemError(DWORD error);
std::wstring joinPath(const std::wstring& folder, const std::wstring& name);
}
