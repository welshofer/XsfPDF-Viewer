#include "renderer.h"
#include "render_protocol.h"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

int wmain(int argc,wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX);
    if(argc!=5)return 2;
    HANDLE input=reinterpret_cast<HANDLE>(_wcstoui64(argv[1],nullptr,10));
    HANDLE output=reinterpret_cast<HANDLE>(_wcstoui64(argv[2],nullptr,10));
    HANDLE shmHandle=reinterpret_cast<HANDLE>(_wcstoui64(argv[3],nullptr,10));
    HANDLE shmEvent=reinterpret_cast<HANDLE>(_wcstoui64(argv[4],nullptr,10));
    scout::ipc::TileRing ring;
    if(!ring.attach(shmHandle,shmEvent))return 3;

    std::mutex drainMutex;
    std::condition_variable drainWake;
    bool hasResults=false;
    std::atomic<bool> stopping{false};

    scout::Renderer engine([&] {
        {
            std::lock_guard lock(drainMutex);
            hasResults=true;
        }
        drainWake.notify_one();
    });

    std::thread commands([&] {
        uint64_t generation=0;
        try {
            for(;;) {
                scout::ipc::Header h;scout::ipc::Buffer b;
                if(!scout::ipc::receive(input,h,b)||h.pixelBytes)break;
                if(h.type==scout::ipc::Prewarm)continue;
                if(h.type==scout::ipc::Open) {
                    generation=h.generation;
                    const auto rawHandle=b.get<uint64_t>();
                    auto password=b.string<char>();
                    HANDLE file=rawHandle?reinterpret_cast<HANDLE>(static_cast<uintptr_t>(rawHandle)):INVALID_HANDLE_VALUE;
                    engine.openHandle(generation,file,password);
                    if(!password.empty())SecureZeroMemory(password.data(),password.size());b.erase();
                }else if(h.generation==generation)switch(h.type) {
                case scout::ipc::View: {
                    auto keys=b.array<scout::TileKey>(256);
                    for(auto k:keys)if(k.page<0||k.page>=200000||k.scale<-384||k.scale>262144||k.x<0||k.y<0||
                        (k.rotation!=0&&k.rotation!=90&&k.rotation!=180&&k.rotation!=270))
                        throw std::runtime_error("Invalid render request.");
                    engine.request(keys);break;
                }
                case scout::ipc::Text: {
                    const int page=b.get<int>();
                    const bool fullText=b.cursor<b.data.size()?b.get<uint8_t>()!=0:true;
                    engine.text(page,h.request,fullText);break;
                }
                case scout::ipc::Outline:engine.outline(h.request);break;
                case scout::ipc::Search: {
                    auto query=b.string<char>();
                    const int start=b.cursor==b.data.size()?0:b.get<int>();
                    const uint32_t flags=b.cursor==b.data.size()?0:b.get<uint32_t>();
                    if(start<0||start>=200000||flags>3||b.cursor!=b.data.size())throw std::runtime_error("Invalid search parameters.");
                    engine.search(std::move(query),h.request,start,flags);break;
                }
                case scout::ipc::Snapshot: {
                    const auto req=b.get<scout::SnapshotRequest>();
                    if(req.page<0||req.page>=200000||
                       (req.rotation!=0&&req.rotation!=90&&req.rotation!=180&&req.rotation!=270)||
                       !std::isfinite(req.x0)||!std::isfinite(req.y0)||!std::isfinite(req.x1)||!std::isfinite(req.y1)||!std::isfinite(req.dpi)||
                       b.cursor!=b.data.size())
                        throw std::runtime_error("Invalid snapshot request.");
                    engine.snapshot(h.request,req);break;
                }
                case scout::ipc::Trim:engine.trim();break;
                case scout::ipc::Budget:engine.budget(static_cast<size_t>(h.request));break;
                case scout::ipc::PrintPageInfo:case scout::ipc::PrintPageBand:case scout::ipc::PrintRelease: {
                    if(!h.request)throw std::runtime_error("Missing print job ID.");
                    auto op=h.type==scout::ipc::PrintPageInfo?scout::PrintOperation::Measure:
                            h.type==scout::ipc::PrintPageBand?scout::PrintOperation::Draw:scout::PrintOperation::Release;
                    scout::PrintBand band;
                    if(op==scout::PrintOperation::Measure)band.page=b.get<int>();
                    else if(op==scout::PrintOperation::Draw)band=b.get<scout::PrintBand>();
                    if(b.cursor!=b.data.size())throw std::runtime_error("Invalid print command payload.");
                    engine.print(h.request,op,band);break;
                }
                default:throw std::runtime_error("Invalid renderer command.");
                }
            }
        }catch(const std::exception&){ExitProcess(2);}
        stopping=true;
        ExitProcess(0);
    });

    try {
        for(;;) {
            {
                std::unique_lock lock(drainMutex);
                drainWake.wait(lock,[&]{return hasResults||stopping.load(std::memory_order_relaxed);});
                if(stopping.load(std::memory_order_relaxed))break;
                hasResults=false;
            }
            for(auto& result:engine.drain()) {
                auto body=scout::ipc::encode(result);
                scout::ipc::Header header;
                header.type=static_cast<uint32_t>(result.kind);
                header.generation=result.document;
                header.request=result.request;
                if(result.kind==scout::RenderResult::Kind::Tile&&!result.pixels.empty()&&
                   result.pixels.size()<=scout::ipc::TileSlotBytes) {
                    uint32_t slot=0;
                    if(!ring.claimSlot(slot,stopping))ExitProcess(0);
                    ring.writeSlot(slot,result.pixels.data(),result.pixels.size());
                    header.flags=scout::ipc::FlagShmTile;
                    header.shmSlot=slot;
                    header.pixelBytes=static_cast<uint32_t>(result.pixels.size());
                    if(!scout::ipc::send(output,header,body))ExitProcess(0);
                } else {
                    if(!scout::ipc::send(output,header,body,result.pixels))ExitProcess(0);
                }
            }
        }
    }catch(const std::exception&){ExitProcess(2);}
    ExitProcess(0);
}
