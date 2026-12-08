#include "renderer.h"
#include "render_protocol.h"
#include <filesystem>
#include <psapi.h>
#include <sddl.h>

namespace scout {
namespace {
HANDLE createLowIntegrityToken() {
    HANDLE current = nullptr, restricted = nullptr;
    PSID lowSid = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(),
            TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID,
            &current)) return nullptr;
    const BOOL created = CreateRestrictedToken(current, DISABLE_MAX_PRIVILEGE, 0, nullptr, 0, nullptr, 0, nullptr, &restricted);
    CloseHandle(current);
    if (!created || !restricted) return nullptr;
    if (!ConvertStringSidToSidW(L"S-1-16-4096", &lowSid)) {
        CloseHandle(restricted);
        return nullptr;
    }
    TOKEN_MANDATORY_LABEL label{};
    label.Label.Attributes = SE_GROUP_INTEGRITY;
    label.Label.Sid = lowSid;
    const BOOL ok = SetTokenInformation(restricted, TokenIntegrityLevel, &label,
        static_cast<DWORD>(sizeof(label) + GetLengthSid(lowSid)));
    LocalFree(lowSid);
    if (!ok) {
        CloseHandle(restricted);
        return nullptr;
    }
    return restricted;
}
bool runningEmulatedOnArm64() {
#if defined(_M_AMD64)
    USHORT processMachine = IMAGE_FILE_MACHINE_UNKNOWN, nativeMachine = IMAGE_FILE_MACHINE_UNKNOWN;
    if (IsWow64Process2(GetCurrentProcess(), &processMachine, &nativeMachine))
        return nativeMachine == IMAGE_FILE_MACHINE_ARM64;
#endif
    return false;
}
bool runningOnArm64Host() {
#if defined(_M_ARM64)
    return true;
#else
    return runningEmulatedOnArm64();
#endif
}
}
Renderer::Renderer(HWND window):window_(window) {writer_=std::thread(&Renderer::run,this);}
Renderer::~Renderer(){stop();}
void Renderer::enqueue(Command c) {
    std::lock_guard lock(mutex_);
    if(stopping_)return;
    for(auto it=commands_.begin();it!=commands_.end();) {
        const bool sameReplaceable = (it->type==c.type && c.type!=ipc::Text);
        const bool sameTextJob = (c.type==ipc::Text && it->type==ipc::Text &&
            ((c.fullText && it->fullText) || (!c.fullText && !it->fullText && it->page==c.page)));
        if(sameReplaceable||sameTextJob||c.type==ipc::Open){
            if(!it->secret.empty())SecureZeroMemory(it->secret.data(),it->secret.size());
            it=commands_.erase(it);
        }else ++it;
    }
    commands_.push_back(std::move(c));wake_.notify_one();
}
void Renderer::prewarm() {
    Command c;c.type=ipc::Prewarm;c.document=generation_;enqueue(std::move(c));
}
void Renderer::open(uint64_t generation,const std::wstring& path,const std::string& password) {
    if(auto p=printChannel())p->close("Print cancelled because the open document changed.");
    releasePrintPin();
    generation_=generation;
    responseAt_=GetTickCount64();
    {std::lock_guard lock(mutex_);results_.clear();wanted_.clear();space_.notify_all();}
    Command c;c.type=ipc::Open;c.document=generation;c.path=path;c.secret=password;enqueue(std::move(c));
}
void Renderer::request(const std::vector<TileKey>& keys) {
    {std::lock_guard lock(mutex_);if(wanted_==keys)return;if(wanted_.empty()&&!keys.empty())responseAt_=GetTickCount64();wanted_=keys;}
    Command c;c.type=ipc::View;c.document=generation_;c.keys=keys;enqueue(std::move(c));
}
void Renderer::text(int page,uint64_t request,bool fullText){Command c;c.type=ipc::Text;c.page=page;c.request=request;c.fullText=fullText;c.document=generation_;enqueue(std::move(c));}
void Renderer::outline(uint64_t request){Command c;c.type=ipc::Outline;c.request=request;c.document=generation_;enqueue(std::move(c));}
void Renderer::search(std::string query,uint64_t request,int startPage,uint32_t flags){responseAt_=GetTickCount64();Command c;c.type=ipc::Search;c.secret=std::move(query);c.page=startPage;c.flags=flags;c.request=request;c.document=generation_;enqueue(std::move(c));}
void Renderer::snapshot(uint64_t request,const SnapshotRequest& req){responseAt_=GetTickCount64();Command c;c.type=ipc::Snapshot;c.request=request;c.snapshotReq=req;c.document=generation_;enqueue(std::move(c));}
void Renderer::trim(){Command c;c.type=ipc::Trim;c.document=generation_;enqueue(std::move(c));}
void Renderer::budget(size_t bytes){Command c;c.type=ipc::Budget;c.document=generation_;c.request=bytes;enqueue(std::move(c));}
void Renderer::releasePrintPin() {
    std::lock_guard lock(processMutex_);
    if(printPin_!=INVALID_HANDLE_VALUE){CloseHandle(printPin_);printPin_=INVALID_HANDLE_VALUE;}
    printPinTicket_=0;
}
std::shared_ptr<PrintChannel> Renderer::printChannel() {
    std::lock_guard lock(mutex_);return print_;
}
std::shared_ptr<PrintChannel> Renderer::beginPrint(uint64_t generation) {
    if(auto prior=printChannel())prior->close("Print job replaced.");
    releasePrintPin();
    std::lock_guard lock(mutex_);
    if(stopping_||failed_||!pid_||generation!=generation_)throw std::runtime_error("Reopen the document before printing.");
    const uint64_t ticket=++nextPrint_;
    print_=std::make_shared<PrintChannel>(ticket,[this,generation,ticket](PrintOperation op,const PrintBand& band) {
        if(op==PrintOperation::Release)releasePrintPin();
        Command c;c.document=generation;c.request=ticket;c.printBand=band;
        c.type=op==PrintOperation::Measure?ipc::PrintPageInfo:op==PrintOperation::Draw?ipc::PrintPageBand:ipc::PrintRelease;
        enqueue(std::move(c));
    });
    return print_;
}
void Renderer::cancel() {
    failed_=true;
    if(auto p=printChannel())p->close("Print cancelled because the document closed, changed, or stopped.");
    releasePrintPin();
    std::lock_guard lock(processMutex_);
    if(job_)TerminateJobObject(job_,ERROR_CANCELLED);
}
void Renderer::stop() {
    if(stopping_.exchange(true))return;
    cancel();wake_.notify_all();space_.notify_all();
    if(writer_.joinable()) {CancelSynchronousIo(writer_.native_handle());writer_.join();}
}
std::vector<RenderResult> Renderer::drain() {
    std::lock_guard lock(mutex_);std::vector<RenderResult> out;
    while(!results_.empty()){out.push_back(std::move(results_.front()));results_.pop_front();}
    space_.notify_one();return out;
}
void Renderer::failure(const std::wstring& message) {
    if(stopping_||ending_||failed_.exchange(true))return;
    if(auto p=printChannel())p->close("The PDF worker disconnected during printing.");
    releasePrintPin();
    RenderResult r;r.kind=RenderResult::Kind::WorkerFailed;r.document=generation_;r.message=message;
    {std::lock_guard lock(mutex_);results_.clear();results_.push_back(std::move(r));}
    PostMessageW(window_,RenderMessage,0,0);
}
void Renderer::startProcess() {
    SECURITY_ATTRIBUTES security{sizeof(security),nullptr,TRUE};
    HANDLE childIn=nullptr,childOut=nullptr,token=nullptr;
    std::lock_guard lock(processMutex_);
    auto fail=[](){throw std::runtime_error("Could not start the renderer process (Windows error "+std::to_string(GetLastError())+").");};
    try {
        job_=CreateJobObjectW(nullptr,nullptr);if(!job_)fail();
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        limits.BasicLimitInformation.ActiveProcessLimit=1;
        if(!SetInformationJobObject(job_,JobObjectExtendedLimitInformation,&limits,sizeof(limits)))fail();
        if(!CreatePipe(&childIn,&input_,&security,65536)||!CreatePipe(&output_,&childOut,&security,65536))fail();
        if(!SetHandleInformation(input_,HANDLE_FLAG_INHERIT,0)||!SetHandleInformation(output_,HANDLE_FLAG_INHERIT,0))fail();
        shm_.create();
        token=createLowIntegrityToken();if(!token)fail();
        const bool emulatedArm64=runningEmulatedOnArm64();
        const bool arm64Host=runningOnArm64Host();
        const bool useChildPolicyAttr=!arm64Host;
        const DWORD attrCount=useChildPolicyAttr?3:2;
        SIZE_T bytes=0;InitializeProcThreadAttributeList(nullptr,attrCount,0,&bytes);
        std::vector<unsigned char> storage(bytes);
        auto* attributes=reinterpret_cast<PPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if(!InitializeProcThreadAttributeList(attributes,attrCount,0,&bytes))fail();
        HANDLE handles[]{childIn,childOut,shm_.mappingHandle(),shm_.eventHandle()};
        DWORD64 mitigation=
            PROCESS_CREATION_MITIGATION_POLICY_WIN32K_SYSTEM_CALL_DISABLE_ALWAYS_ON|
            PROCESS_CREATION_MITIGATION_POLICY_EXTENSION_POINT_DISABLE_ALWAYS_ON|
            PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_REMOTE_ALWAYS_ON|
            PROCESS_CREATION_MITIGATION_POLICY_STRICT_HANDLE_CHECKS_ALWAYS_ON;
        if(!emulatedArm64)
            mitigation|=PROCESS_CREATION_MITIGATION_POLICY_PROHIBIT_DYNAMIC_CODE_ALWAYS_ON;
        DWORD childPolicy=PROCESS_CREATION_CHILD_PROCESS_RESTRICTED;
        bool ok=
            UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles,sizeof(handles),nullptr,nullptr)!=0&&
            UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY,&mitigation,sizeof(mitigation),nullptr,nullptr)!=0;
        if(ok&&useChildPolicyAttr)
            ok=UpdateProcThreadAttribute(attributes,0,PROC_THREAD_ATTRIBUTE_CHILD_PROCESS_POLICY,&childPolicy,sizeof(childPolicy),nullptr,nullptr)!=0;
        if(!ok){DeleteProcThreadAttributeList(attributes);fail();}
        wchar_t exe[32768]{};GetModuleFileNameW(nullptr,exe,32768);
        const auto worker=(std::filesystem::path(exe).parent_path()/L"XsfPDF.Renderer.exe").wstring();
        std::wstring command=L"\""+worker+L"\" "+
            std::to_wstring(reinterpret_cast<uintptr_t>(childIn))+L" "+
            std::to_wstring(reinterpret_cast<uintptr_t>(childOut))+L" "+
            std::to_wstring(reinterpret_cast<uintptr_t>(shm_.mappingHandle()))+L" "+
            std::to_wstring(reinterpret_cast<uintptr_t>(shm_.eventHandle()));
        STARTUPINFOEXW startup{};startup.StartupInfo.cb=sizeof(startup);startup.lpAttributeList=attributes;
        PROCESS_INFORMATION pi{};
        const bool created=CreateProcessAsUserW(token,worker.c_str(),command.data(),nullptr,nullptr,TRUE,
            CREATE_NO_WINDOW|CREATE_SUSPENDED|EXTENDED_STARTUPINFO_PRESENT,nullptr,nullptr,&startup.StartupInfo,&pi)!=0;
        DeleteProcThreadAttributeList(attributes);
        CloseHandle(token);token=nullptr;
        if(!created)fail();
        process_=pi.hProcess;
        if(!AssignProcessToJobObject(job_,process_)){TerminateProcess(process_,1);CloseHandle(pi.hThread);fail();}
        ResumeThread(pi.hThread);CloseHandle(pi.hThread);pid_=pi.dwProcessId;
        CloseHandle(childIn);childIn=nullptr;CloseHandle(childOut);childOut=nullptr;
        failed_=false;ending_=false;responseAt_=GetTickCount64();
        reader_=std::thread(&Renderer::read,this);
    }catch(...) {
        if(token)CloseHandle(token);
        if(childIn)CloseHandle(childIn);if(childOut)CloseHandle(childOut);
        if(process_){TerminateProcess(process_,1);CloseHandle(process_);process_=nullptr;}
        if(input_){CloseHandle(input_);input_=nullptr;}if(output_){CloseHandle(output_);output_=nullptr;}
        if(job_){CloseHandle(job_);job_=nullptr;}shm_.close();pid_=0;throw;
    }
}
void Renderer::endProcess() {
    ending_=true;
    {std::lock_guard lock(processMutex_);if(job_)TerminateJobObject(job_,0);}
    space_.notify_all();
    if(reader_.joinable()){CancelSynchronousIo(reader_.native_handle());reader_.join();}
    std::lock_guard lock(processMutex_);
    if(printPin_!=INVALID_HANDLE_VALUE){CloseHandle(printPin_);printPin_=INVALID_HANDLE_VALUE;}
    printPinTicket_=0;openPath_.clear();openIdentity_={};
    for(auto* h:{&input_,&output_,&process_,&job_})if(*h){CloseHandle(*h);*h=nullptr;}
    shm_.close();
    pid_=0;allocated_=0;ending_=false;
}
size_t Renderer::privateBytes() const {
    HANDLE h=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid_);
    if(!h)return 0;
    PROCESS_MEMORY_COUNTERS_EX p{sizeof(p)};GetProcessMemoryInfo(h,reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&p),sizeof(p));CloseHandle(h);return p.PrivateUsage;
}
void Renderer::read() {
    try {
        for(;;) {
            ipc::Header h;ipc::Buffer b;
            if(!ipc::receive(output_,h,b))break;
            auto r=ipc::decode(h,b);
            if(h.flags&ipc::FlagShmTile) {
                shm_.readAndRelease(h.shmSlot,r.pixels.data(),r.pixels.size());
            } else if(!r.pixels.empty()) {
                if(!ipc::readAll(output_,r.pixels.data(),r.pixels.size()))break;
            }
            responseAt_=GetTickCount64();allocated_=r.memory;peak_=r.peak;rendered_=r.rendered;cancelled_=r.cancelled;parsedBytes_=r.parsedBytes;listHits_=r.listHits;
            if(r.document!=generation_)continue;
            if(r.kind==RenderResult::Kind::PrintPixels||r.kind==RenderResult::Kind::PrintGeometry||r.kind==RenderResult::Kind::PrintError) {
                if(r.kind==RenderResult::Kind::PrintError)releasePrintPin();
                if(auto p=printChannel())p->deliver(std::move(r));
                continue;
            }
            std::unique_lock lock(mutex_);
            space_.wait(lock,[&]{return stopping_||ending_||results_.size()<12;});
            if(stopping_||ending_)return;
            if(r.document!=generation_)continue;
            results_.push_back(std::move(r));lock.unlock();PostMessageW(window_,RenderMessage,0,0);
        }
        failure(L"The PDF renderer stopped. Retry to restart it, or cancel this document.");
    }catch(const std::exception& e){failure(L"Renderer communication failed: "+wide(e.what()));}
}
void Renderer::run() {
    for(;;) {
        Command c;
        {std::unique_lock lock(mutex_);wake_.wait(lock,[&]{return stopping_||!commands_.empty();});if(stopping_)break;c=std::move(commands_.front());commands_.pop_front();}
        try {
            if(c.type==ipc::Prewarm) {
                if(!process_&&!failed_)startProcess();
                continue;
            }
            if(c.type==ipc::Open&&(failed_||!process_)){endProcess();if(!c.path.empty())startProcess();}
            if(!process_||failed_){if(!c.secret.empty())SecureZeroMemory(c.secret.data(),c.secret.size());continue;}
            ipc::Buffer b;
            bool skipSend=false;
            switch(c.type) {
            case ipc::Open: {
                releasePrintPin();
                uint64_t workerHandle=0;
                if(c.path.empty()) {
                    std::lock_guard lock(processMutex_);
                    openPath_.clear();openIdentity_={};
                } else {
                    HANDLE local=CreateFileW(c.path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                        nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
                    if(local==INVALID_HANDLE_VALUE) {
                        const DWORD err=GetLastError();
                        {std::lock_guard lock(processMutex_);openPath_.clear();openIdentity_={};}
                        ipc::Buffer closeBuf;closeBuf.put(uint64_t(0));closeBuf.string(std::string{});
                        ipc::Header closeHdr;closeHdr.type=ipc::Open;closeHdr.generation=c.document;
                        ipc::send(input_,closeHdr,closeBuf);
                        RenderResult errRes;errRes.kind=RenderResult::Kind::Error;errRes.document=c.document;
                        errRes.message=L"Could not open PDF (Windows error "+std::to_wstring(err)+L").";
                        if(c.document==generation_) {
                            std::lock_guard lock(mutex_);
                            results_.push_back(std::move(errRes));
                            PostMessageW(window_,RenderMessage,0,0);
                        }
                        skipSend=true;
                        break;
                    }
                    const auto id=identity(local);
                    HANDLE dup=nullptr;
                    const BOOL duplicated=DuplicateHandle(GetCurrentProcess(),local,process_,&dup,0,FALSE,DUPLICATE_SAME_ACCESS);
                    const DWORD dupErr=GetLastError();
                    CloseHandle(local);
                    if(!duplicated||!dup) {
                        throw std::runtime_error("Could not transfer read-only PDF handle to sandboxed renderer (Windows error "+std::to_string(dupErr)+").");
                    }
                    {std::lock_guard lock(processMutex_);openPath_=c.path;openIdentity_=id;}
                    workerHandle=static_cast<uint64_t>(reinterpret_cast<uintptr_t>(dup));
                }
                if(!skipSend){b.put(workerHandle);b.string(c.secret);}
                break;
            }
            case ipc::View:b.array(c.keys);break;
            case ipc::Text:b.put(c.page);b.put(uint8_t(c.fullText?1:0));break;
            case ipc::Snapshot:b.put(c.snapshotReq);break;
            case ipc::PrintPageInfo:
            case ipc::PrintPageBand: {
                bool pinOk=true;
                {
                    std::lock_guard lock(processMutex_);
                    if(printPinTicket_!=c.request) {
                        if(printPin_!=INVALID_HANDLE_VALUE){CloseHandle(printPin_);printPin_=INVALID_HANDLE_VALUE;}
                        printPinTicket_=0;
                        if(openPath_.empty()||!openIdentity_.valid()) {
                            pinOk=false;
                        } else {
                            printPin_=CreateFileW(openPath_.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
                            if(printPin_==INVALID_HANDLE_VALUE||identity(printPin_)!=openIdentity_) {
                                if(printPin_!=INVALID_HANDLE_VALUE){CloseHandle(printPin_);printPin_=INVALID_HANDLE_VALUE;}
                                pinOk=false;
                            } else {
                                printPinTicket_=c.request;
                            }
                        }
                    }
                }
                if(!pinOk) {
                    RenderResult err;err.kind=RenderResult::Kind::PrintError;err.document=c.document;err.request=c.request;
                    err.message=L"The original PDF changed or cannot be held read-only. Reopen it before printing.";
                    if(auto p=printChannel())p->deliver(std::move(err));
                    skipSend=true;
                    break;
                }
                if(c.type==ipc::PrintPageInfo)b.put(c.printBand.page);
                else b.put(c.printBand);
                break;
            }
            case ipc::PrintRelease:
                releasePrintPin();
                break;
            case ipc::Search:b.string(c.secret);b.put(c.page);b.put(c.flags);break;
            }
            if(!skipSend) {
                ipc::Header h;h.type=c.type;h.generation=c.document;h.request=c.request;
                bool ok=ipc::send(input_,h,b);
                b.erase();if(!c.secret.empty())SecureZeroMemory(c.secret.data(),c.secret.size());
                if(!ok)failure(L"Renderer communication interrupted. Retry or cancel.");
            }
        }catch(const std::exception& e){failure(wide(e.what()));}
        if(!c.secret.empty())SecureZeroMemory(c.secret.data(),c.secret.size());
    }
    endProcess();
}
}
