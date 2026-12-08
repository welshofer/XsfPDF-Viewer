#include "browser.h"
#include <algorithm>
#include <shlwapi.h>
#include "renderer.h"

namespace scout {
std::wstring systemError(DWORD error) {
    wchar_t* text = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, error, 0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
    std::wstring message = text ? text : L"Windows error " + std::to_wstring(error);
    LocalFree(text);
    while (!message.empty() && (message.back() == L'\r' || message.back() == L'\n')) message.pop_back();
    return message;
}
std::wstring joinPath(const std::wstring& folder, const std::wstring& name) {
    return folder + (folder.empty() || folder.back() == L'\\' ? L"" : L"\\") + name;
}
BrowserWorker::BrowserWorker(HWND window) : window_(window), thread_(&BrowserWorker::run, this) {}
BrowserWorker::~BrowserWorker() { stop(); }
void BrowserWorker::enumerate(uint64_t node, uint64_t selection, uint64_t revision, const std::wstring& path) {
    std::lock_guard lock(mutex_);
    if (selection) selectedGeneration_ = selection;
    for (auto it = jobs_.begin(); it != jobs_.end();) {
        if (it->node == node || (selection && it->selection)) {
            FolderResult cancelled;
            cancelled.node = it->node; cancelled.selection = it->selection; cancelled.revision = it->revision;
            cancelled.cancelled = true;
            results_.push_back(std::move(cancelled));
            it = jobs_.erase(it);
        } else ++it;
    }
    if (!results_.empty()) PostMessageW(window_, BrowseMessage, 0, 0);
    Job job{node, selection, revision, path};
    if (selection) jobs_.push_front(std::move(job)); else jobs_.push_back(std::move(job));
    wake_.notify_one();
}
std::vector<FolderResult> BrowserWorker::drain() {
    std::lock_guard lock(mutex_);
    std::vector<FolderResult> out;
    out.swap(results_);
    wake_.notify_one();
    return out;
}
void BrowserWorker::stop() {
    stopping_ = true;
    wake_.notify_one();
    if (thread_.joinable()) {
        CancelSynchronousIo(thread_.native_handle());
        thread_.join();
    }
}
FolderResult BrowserWorker::scan(const Job& job) {
    FolderResult result;
    result.node = job.node;
    result.selection = job.selection;
    result.revision = job.revision;
    result.path = job.path;
    WIN32_FIND_DATAW data{};
    const auto pattern = joinPath(job.path, L"*");
    HANDLE find = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND) result.error = systemError(error);
        return result;
    }
    struct FindGuard {
        HANDLE handle;
        ~FindGuard() { FindClose(handle); }
    } guard{find};
    DWORD error = ERROR_SUCCESS;
    do {
        if (stopping_ || (job.selection && job.selection != selectedGeneration_)) {
            result.cancelled = true;
            return result;
        }
        if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0) continue;
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) result.folders.emplace_back(data.cFileName);
        else if (_wcsicmp(PathFindExtensionW(data.cFileName), L".pdf") == 0)
            result.files.push_back({data.cFileName,
                (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow,
                (static_cast<uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime});
        if (result.folders.size() + result.files.size() >= 100000) {
            result.error = L"This folder exceeds the 100,000-entry browsing limit. Open a smaller subfolder.";
            break;
        }
    } while (FindNextFileW(find, &data) || (error = GetLastError(), false));
    if (error && error != ERROR_NO_MORE_FILES) result.error = systemError(error);
    std::sort(result.folders.begin(), result.folders.end(),
        [](const auto& a, const auto& b) { return StrCmpLogicalW(a.c_str(), b.c_str()) < 0; });
    std::sort(result.files.begin(), result.files.end(),
        [](const auto& a, const auto& b) { return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0; });
    return result;
}
void BrowserWorker::run() {
    for (;;) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return stopping_ || (!jobs_.empty() && results_.size() < 8); });
            if (stopping_) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        FolderResult result;
        try { result = scan(job); }
        catch (const std::exception& ex) {
            result.node = job.node; result.selection = job.selection; result.path = job.path;
            result.revision = job.revision;
            result.error = L"Could not enumerate folder: " + wide(ex.what());
        }
        {
            std::lock_guard lock(mutex_);
            if (stopping_) return;
            results_.push_back(std::move(result));
        }
        PostMessageW(window_, BrowseMessage, 0, 0);
    }
}
}
