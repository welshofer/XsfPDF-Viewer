#pragma once
#include "render_types.h"
#include "file_identity.h"
#include <atomic>
#include <mutex>
#include <thread>
#include <functional>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <iomanip>
#include <unordered_set>
namespace scout {
struct RestoredSession {
    std::vector<std::wstring> paths;
    size_t active=0;
};
template<class Available>
RestoredSession readSession(std::istream& in,Available available) {
    RestoredSession result;
    size_t selected=0;
    if(!(in>>selected))return result;
    std::string raw;
    for(size_t row=0;row<16 && (in>>std::quoted(raw));++row) {
        auto path=wide(raw);
        if(path.empty()||!available(path))continue;
        if(row==selected)result.active=result.paths.size();
        result.paths.push_back(std::move(path));
    }
    return result;
}
struct WindowGeometry {
    int x = 0, y = 0, width = 0, height = 0;
    bool maximized = false, valid = false;
};
inline WindowGeometry clampWindowGeometry(WindowGeometry desired, RECT work, int minWidth, int minHeight) {
    const int workW = std::max(1, static_cast<int>(work.right - work.left));
    const int workH = std::max(1, static_cast<int>(work.bottom - work.top));
    const int w = std::clamp(desired.width, std::min(minWidth, workW), workW);
    const int h = std::clamp(desired.height, std::min(minHeight, workH), workH);
    const int x = std::clamp(desired.x, static_cast<int>(work.left), static_cast<int>(work.right) - w);
    const int y = std::clamp(desired.y, static_cast<int>(work.top), static_cast<int>(work.bottom) - h);
    return {x, y, w, h, desired.maximized, true};
}
struct WatchResult { uint64_t generation=0;FileIdentity identity;std::wstring path,message;bool changed=false; };
class DocumentWatch {
public:
    DocumentWatch(HWND hwnd):hwnd_(hwnd) {
        event_=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!event_)throw std::runtime_error("File monitor event creation failed.");
        thread_=std::thread([this]{run();});
    }
    ~DocumentWatch(){stop_=true;SetEvent(event_);if(thread_.joinable()){CancelSynchronousIo(thread_.native_handle());thread_.join();}CloseHandle(event_);}
    void watch(std::wstring path,uint64_t generation) {std::lock_guard lock(mutex_);path_=std::move(path);generation_=generation;revision_++;results_.clear();SetEvent(event_);}
    std::vector<WatchResult> drain(){std::lock_guard lock(mutex_);std::vector<WatchResult> out;out.swap(results_);return out;}
private:
    void emit(WatchResult r) {
        std::lock_guard lock(mutex_);if(r.generation!=generation_)return;
        if(results_.size()<4)results_.push_back(std::move(r));
        PostMessageW(hwnd_,WM_APP+5,0,0);
    }
    static bool matchesWatchedName(const unsigned char* buffer,DWORD bytes,const std::wstring& fileName) {
        if(!bytes)return true; // Overflow: re-verify watched file state.
        size_t offset=0;
        while(offset+sizeof(FILE_NOTIFY_INFORMATION)<=bytes) {
            const auto* info=reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(buffer+offset);
            const size_t chars=info->FileNameLength/sizeof(wchar_t);
            const size_t nameEnd=offset+offsetof(FILE_NOTIFY_INFORMATION,FileName)+info->FileNameLength;
            if(nameEnd>bytes)return true;
            if(chars==fileName.size()&&_wcsnicmp(info->FileName,fileName.c_str(),chars)==0)return true;
            // Handle relative paths (e.g. if a provider prepends a prefix) by checking trailing filename too.
            if(chars>fileName.size()&&(info->FileName[chars-fileName.size()-1]==L'\\'||info->FileName[chars-fileName.size()-1]==L'/')&&
               _wcsnicmp(info->FileName+(chars-fileName.size()),fileName.c_str(),fileName.size())==0)return true;
            if(!info->NextEntryOffset)break;
            offset+=info->NextEntryOffset;
        }
        return false;
    }
    void run() {
        uint64_t revision=0,generation=0;std::wstring path,fileName;
        HANDLE original=INVALID_HANDLE_VALUE,dir=INVALID_HANDLE_VALUE;
        HANDLE ioEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        if(!ioEvent)return;
        FileIdentity known;bool notified=false,ioPending=false,fallbackPoll=false,recheckPending=false;
        OVERLAPPED ov{};
        std::vector<unsigned char> notifyBuf(16384);
        // Omit FILE_NOTIFY_CHANGE_ATTRIBUTES: OneDrive placeholder sync and AV metadata
        // churn change attributes without modifying the PDF's content, size, or name.
        constexpr DWORD notifyFilter=FILE_NOTIFY_CHANGE_FILE_NAME|FILE_NOTIFY_CHANGE_SIZE|
            FILE_NOTIFY_CHANGE_LAST_WRITE|FILE_NOTIFY_CHANGE_CREATION;
        ULONGLONG transientSince=0;

        auto cancelDir=[&] {
            if(ioPending&&dir!=INVALID_HANDLE_VALUE) {
                CancelIoEx(dir,&ov);
                DWORD transferred=0;
                GetOverlappedResult(dir,&ov,&transferred,TRUE);
            }
            ioPending=false;
            if(dir!=INVALID_HANDLE_VALUE){CloseHandle(dir);dir=INVALID_HANDLE_VALUE;}
        };
        auto closeOriginal=[&] {
            if(original!=INVALID_HANDLE_VALUE){CloseHandle(original);original=INVALID_HANDLE_VALUE;}
        };
        auto isOriginalDeleted=[&]() -> bool {
            if(original==INVALID_HANDLE_VALUE)return false;
            FILE_STANDARD_INFO info{};
            if(GetFileInformationByHandleEx(original,FileStandardInfo,&info,sizeof(info))) {
                return info.DeletePending!=FALSE||info.NumberOfLinks==0;
            }
            return false;
        };
        auto verifyState=[&]() -> bool {
            if(path.empty()||notified)return false;
            if(known.valid()&&isOriginalDeleted()) {
                // Classic DeleteFileW marks DeletePending while open handles exist; check if a
                // replacement file already occupies the path before reporting removal.
                HANDLE replacement=CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
                if(replacement!=INVALID_HANDLE_VALUE) {
                    auto current=identity(replacement);
                    CloseHandle(replacement);
                    if(current.valid()&&current==known) {
                        recheckPending=true;
                        return false;
                    }
                    if(current.valid()&&current!=known) {
                        notified=true;
                        emit({generation,current,path,L"The PDF changed on disk. Reload to view the new file.",true});
                        return true;
                    }
                }
                notified=true;
                emit({generation,known,path,L"The PDF was removed or is no longer accessible. Retry when it is available.",true});
                return true;
            }
            HANDLE file=CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
            if(file!=INVALID_HANDLE_VALUE) {
                transientSince=0;
                auto current=identity(file);
                if(!current.valid()) {
                    CloseHandle(file);notified=true;
                    emit({generation,{},path,L"Could not read the file identity; reading history is unavailable for this file.",false});
                    return true;
                }
                if(!known.valid()) {
                    known=current;original=file;
                    emit({generation,known,path,L"",false});
                    return false;
                }
                CloseHandle(file);
                if(current!=known) {
                    // OneDrive Cloud Files placeholder conversion quantizes NTFS 100ns write times
                    // to whole-second granularity without modifying the file's ID or size.
                    const uint64_t diff=current.modified>known.modified?current.modified-known.modified:known.modified-current.modified;
                    const DWORD attrs=GetFileAttributesW(path.c_str());
                    const bool oneDriveQuantize=
                        current.volume==known.volume&&current.id==known.id&&current.size==known.size&&
                        attrs!=INVALID_FILE_ATTRIBUTES&&(attrs&FILE_ATTRIBUTE_REPARSE_POINT)!=0&&
                        (current.modified%10000000ULL)==0&&diff<=20000000ULL;
                    if(oneDriveQuantize) {
                        known=current;
                        return false;
                    }
                    notified=true;
                    emit({generation,current,path,L"The PDF changed on disk. Reload to view the new file.",true});
                    return true;
                }
                return false;
            }
            if(known.valid()) {
                const DWORD err=GetLastError();
                std::wstring renamed(32768,0);
                DWORD n=GetFinalPathNameByHandleW(original,renamed.data(),static_cast<DWORD>(renamed.size()),FILE_NAME_NORMALIZED);
                renamed.resize(n&&n<renamed.size()?n:0);
                if(renamed.rfind(L"\\\\?\\",0)==0)renamed.erase(0,4);
                if(!renamed.empty()&&_wcsicmp(renamed.c_str(),path.c_str())!=0) {
                    HANDLE moved=CreateFileW(renamed.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
                    const bool same=moved!=INVALID_HANDLE_VALUE&&identity(moved).id==known.id;
                    if(moved!=INVALID_HANDLE_VALUE)CloseHandle(moved);
                    if(same){notified=true;emit({generation,known,renamed,L"The PDF was renamed or moved. Reload to follow it.",true});return true;}
                }
                // If our open handle is still linked at the exact same path (not deleted, not renamed),
                // the file was NOT removed — OneDrive Cloud Files / AV is temporarily blocking new opens.
                // Never emit a false removal while the live handle proves the file is still intact there.
                const bool stillAtSamePath=
                    original!=INVALID_HANDLE_VALUE&&!isOriginalDeleted()&&
                    !renamed.empty()&&_wcsicmp(renamed.c_str(),path.c_str())==0;
                if(stillAtSamePath) {
                    const auto origId=identity(original);
                    if(origId.valid()&&origId.volume==known.volume&&origId.id==known.id&&origId.size==known.size) {
                        recheckPending=true;
                        return false;
                    }
                }
                const ULONGLONG now=GetTickCount64();
                if(!transientSince)transientSince=now;
                const bool cloudOrLock=
                    err==ERROR_SHARING_VIOLATION||err==ERROR_LOCK_VIOLATION||
                    err==ERROR_CANT_ACCESS_FILE||err==ERROR_ACCESS_DENIED||
                    (err>=362&&err<=405);
                const ULONGLONG graceMs=cloudOrLock?5000ULL:250ULL;
                if(now-transientSince<graceMs) {
                    recheckPending=true;
                    return false;
                }
                notified=true;emit({generation,known,path,L"The PDF was removed or is no longer accessible. Retry when it is available.",true});
                return true;
            }
            return false;
        };
        auto armWatch=[&] {
            if(ioPending||dir==INVALID_HANDLE_VALUE||notified)return;
            ResetEvent(ioEvent);
            ov={};ov.hEvent=ioEvent;
            if(ReadDirectoryChangesW(dir,notifyBuf.data(),static_cast<DWORD>(notifyBuf.size()),FALSE,notifyFilter,nullptr,&ov,nullptr)) {
                ioPending=true;
            } else {
                cancelDir();
                fallbackPoll=true;
            }
        };

        while(!stop_) {
            bool changedWatch=false;
            {
                std::lock_guard lock(mutex_);
                if(revision!=revision_) {
                    revision=revision_;generation=generation_;path=path_;changedWatch=true;
                }
            }
            if(changedWatch) {
                cancelDir();closeOriginal();
                known={};notified=false;fallbackPoll=false;recheckPending=false;transientSince=0;fileName.clear();
                if(!path.empty()) {
                    const std::filesystem::path fsPath(path);
                    fileName=fsPath.filename().wstring();
                    const auto parent=fsPath.parent_path().wstring();
                    verifyState();
                    if(!notified&&known.valid()&&!parent.empty()) {
                        dir=CreateFileW(parent.c_str(),FILE_LIST_DIRECTORY,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                            nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OVERLAPPED,nullptr);
                        if(dir!=INVALID_HANDLE_VALUE) {
                            armWatch();
                            // Close any race between initial CreateFileW and ReadDirectoryChangesW arming.
                            if(verifyState())cancelDir();
                        } else {
                            fallbackPoll=true;
                        }
                    } else if(!notified) {
                        fallbackPoll=true;
                    }
                }
            }
            if(path.empty()||notified) {
                cancelDir();
                WaitForSingleObject(event_,INFINITE);
                continue;
            }
            if(ioPending) {
                HANDLE handles[2]{event_,ioEvent};
                // Classic DeleteFileW on an open handle marks DeletePending without emitting a
                // directory removal event until all handles close; check the open handle at a
                // low idle cadence without calling CreateFileW unless DeletePending/metadata changed.
                const DWORD timeout=recheckPending?150:1500;
                const DWORD wait=WaitForMultipleObjects(2,handles,FALSE,timeout);
                if(wait==WAIT_OBJECT_0)continue;
                if(wait==WAIT_TIMEOUT) {
                    if(recheckPending) {
                        recheckPending=false;
                        if(verifyState())cancelDir();
                    } else if(known.valid()&&(isOriginalDeleted()||(original!=INVALID_HANDLE_VALUE&&identity(original)!=known))) {
                        if(verifyState())cancelDir();
                    }
                    continue;
                }
                if(wait==WAIT_OBJECT_0+1) {
                    DWORD bytes=0;
                    const bool ok=GetOverlappedResult(dir,&ov,&bytes,FALSE)!=0;
                    ioPending=false;
                    const bool relevant=!ok||matchesWatchedName(notifyBuf.data(),bytes,fileName);
                    if(!ok) {
                        // Directory handle invalidated (e.g. parent removed/renamed or SMB hiccup).
                        cancelDir();
                        if(!verifyState())fallbackPoll=true;
                    } else {
                        armWatch();
                        if(relevant) {
                            if(verifyState())cancelDir();
                            else recheckPending=true; // Catch delayed mtime/size flush after an in-place write event.
                        }
                    }
                    continue;
                }
            }
            if(fallbackPoll) {
                const DWORD wait=WaitForSingleObject(event_,1000);
                if(wait==WAIT_TIMEOUT)verifyState();
            }
        }
        cancelDir();closeOriginal();CloseHandle(ioEvent);
    }
    HWND hwnd_;HANDLE event_;std::thread thread_;std::atomic<bool> stop_{false};
    std::mutex mutex_;std::wstring path_;uint64_t generation_=0,revision_=0;std::vector<WatchResult> results_;
};
struct ReadingState {
    FileIdentity identity;
    int page=0,mode=0,fit=1;
    double zoom=1,rx=0,ry=0;
    int rotation=0;
    bool operator==(const ReadingState&) const = default;
};
class ReadingHistory {
public:
    struct Entry {
        std::wstring path;ReadingState state;
        bool operator==(const Entry&) const = default;
    };
    explicit ReadingHistory(std::filesystem::path file,bool readNow=true):file_(std::move(file)){if(readNow)refresh();}
    std::vector<Entry> recent() const {
        std::vector<Entry> recent;
        if(!hidden_)for(auto it=items_.rbegin();it!=items_.rend()&&recent.size()<3;++it)
            if(it->state.identity.valid())recent.push_back(*it);
        return recent;
    }
    enum class Availability { Same, Changed, Unavailable };
    static Availability check(const Entry& entry) {
        HANDLE file=CreateFileW(entry.path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                                nullptr,OPEN_EXISTING,0,nullptr);
        if(file==INVALID_HANDLE_VALUE)return Availability::Unavailable;
        const auto id=identity(file);CloseHandle(file);
        if(!id.valid())return Availability::Unavailable;
        return id==entry.state.identity?Availability::Same:Availability::Changed;
    }
    std::optional<ReadingState> get(const std::wstring& path,FileIdentity id) const {
        if(!id.valid())return {};
        for(auto it=items_.rbegin();it!=items_.rend();++it)if(it->path==path&&it->state.identity==id)return it->state;return {};
    }
    void put(const std::wstring& path,ReadingState state) {
        if(!state.identity.valid()||path.empty())return;
        items_.erase(std::remove_if(items_.begin(),items_.end(),[&](const auto& e){return e.path==path;}),items_.end());
        items_.push_back({path,state});
        size_t bytes=0;for(auto const& entry:items_)bytes+=recordBound(entry.path);
        dirty_.insert(path);
        while(items_.size()>64||bytes>480*1024) {
            bytes-=recordBound(items_.front().path);dirty_.erase(items_.front().path);items_.erase(items_.begin());
        }
    }
    bool hidden() const {return hidden_;}
    void setHidden(bool hidden) {
        Guard lock{acquire()};mergeLatest();writeControl(hidden,clearSerial_);hidden_=hidden;
    }
    void clear() {
        Guard lock{acquire()};readControl();
        writeControl(hidden_,clearSerial_+1);++clearSerial_;
        write(file_,[](auto&){});
        items_.clear();dirty_.clear();
    }
    void refresh() {Guard lock{acquire()};mergeLatest();}
    void save() {
        Guard lock{acquire()};mergeLatest();
        if(dirty_.empty())return;
        write(file_,[&](auto& out){
            for(auto const& e:items_) {
                auto const& s=e.state;auto id=s.identity;
                out<<std::quoted(utf8(e.path))<<' '<<id.volume<<' '<<id.id<<' '<<id.size<<' '<<id.modified<<' '
                   <<s.page<<' '<<s.mode<<' '<<s.fit<<' '<<std::setprecision(17)<<s.zoom<<' '<<s.rx<<' '<<s.ry<<' '<<normalizeRotation(s.rotation)<<'\n';
            }
        });
        dirty_.clear();
    }
private:
    static size_t recordBound(const std::wstring& path) {
        const auto text=utf8(path);
        return text.size()+std::count(text.begin(),text.end(),'\\')+std::count(text.begin(),text.end(),'"')+256;
    }
    struct Guard{HANDLE h;~Guard(){ReleaseMutex(h);CloseHandle(h);}};
    HANDLE acquire() const {
        const auto mutexName=L"Local\\XsfPDF.History."+std::to_wstring(std::hash<std::wstring>{}(file_.wstring()));
        HANDLE mutex=CreateMutexW(nullptr,FALSE,mutexName.c_str());
        if(!mutex)throw std::runtime_error("Could not lock reading history.");
        const auto wait=WaitForSingleObject(mutex,100);
        if(wait!=WAIT_OBJECT_0&&wait!=WAIT_ABANDONED){CloseHandle(mutex);throw std::runtime_error("Another viewer is saving history. Try again.");}
        return mutex;
    }
    void mergeLatest() {
        ReadingHistory merged(file_,false);merged.readControl();merged.load();
        // A window that had unsaved positions before another window cleared the
        // history must not resurrect them when it next saves or closes.
        if(clearSerial_==merged.clearSerial_) {
            for(auto const& entry:items_)if(dirty_.contains(entry.path))merged.put(entry.path,entry.state);
        }
        items_=std::move(merged.items_);dirty_=std::move(merged.dirty_);
        hidden_=merged.hidden_;clearSerial_=merged.clearSerial_;
    }
    template<class Contents> static void write(const std::filesystem::path& file,Contents contents) {
        std::error_code ec;std::filesystem::create_directories(file.parent_path(),ec);
        if(ec)throw std::runtime_error("Could not create the local reading-history folder.");
        auto temporary=file;temporary+=L".tmp."+std::to_wstring(GetCurrentProcessId());
        std::ofstream out(temporary,std::ios::trunc);
        contents(out);out.close();
        if(!out||!MoveFileExW(temporary.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
            std::filesystem::remove(temporary,ec);
            throw std::runtime_error("Could not save reading history.");
        }
    }
    std::filesystem::path controlFile() const {auto path=file_;path+=L".prefs";return path;}
    void writeControl(bool hidden,uint64_t serial) {
        write(controlFile(),[&](auto& out){out<<hidden<<' '<<serial<<'\n';});
    }
    void readControl() {
        const auto path=controlFile();std::error_code ec;
        if(!std::filesystem::exists(path,ec)&&!ec){hidden_=false;clearSerial_=0;return;}
        if(std::filesystem::file_size(path,ec)>64||ec)throw std::runtime_error("Reading-history privacy preferences could not be read.");
        std::ifstream in(path);bool hidden;uint64_t serial;
        if(!(in>>hidden>>serial))throw std::runtime_error("Reading-history privacy preferences are invalid.");
        hidden_=hidden;clearSerial_=serial;
    }
    void load() {
        std::error_code ec;if(!std::filesystem::exists(file_,ec))return;
        if(std::filesystem::file_size(file_,ec)>512*1024||ec)throw std::runtime_error("Reading history is invalid or too large. Clear history to reset it.");
        std::ifstream in(file_);std::string line;
        while(std::getline(in,line)) {
            if(!line.empty()&&line.back()=='\r')line.pop_back();
            if(line.empty())continue;
            std::istringstream row(line);
            std::string path;ReadingState s;
            if(!(row>>std::quoted(path)>>s.identity.volume>>s.identity.id>>s.identity.size>>s.identity.modified>>s.page>>s.mode>>s.fit>>s.zoom>>s.rx>>s.ry))
                throw std::runtime_error("Reading history could not be read.");
            int rot=0;
            if(row>>rot) {
                if(rot!=0&&rot!=90&&rot!=180&&rot!=270)throw std::runtime_error("Reading history contains invalid rotation.");
                s.rotation=rot;
            }
            if(path.size()>32768||s.page<0||s.mode<0||s.mode>3||s.fit<0||s.fit>2||!std::isfinite(s.zoom)||s.zoom<0.01||s.zoom>16||!std::isfinite(s.rx)||!std::isfinite(s.ry)||items_.size()>=64)
                throw std::runtime_error("Reading history contains invalid entries.");
            items_.push_back({wide(path),s});
        }
    }
    std::filesystem::path file_;std::vector<Entry> items_;
    std::unordered_set<std::wstring> dirty_;uint64_t clearSerial_=0;bool hidden_=false;
};
}
