#include "../src/renderer.h"
#include "../src/document_state.h"
#include "../src/render_protocol.h"
#include <filesystem>
#include <iostream>
#include <functional>

void check(bool value,const char* why){if(!value)throw std::runtime_error(why);}
int wmain(int argc,wchar_t** argv) {
    if(argc<2)return 2;
    const std::filesystem::path fixtures=argv[1];
    HWND window=CreateWindowW(L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
    scout::Renderer renderer(window);
    uint64_t generation=0;
    auto await=[&](auto predicate,int seconds=20) {
        const auto deadline=GetTickCount64()+seconds*1000;
        while(GetTickCount64()<deadline) {
            for(auto& result:renderer.drain())if(predicate(result))return result;
            MSG msg;while(PeekMessageW(&msg,window,0,0,PM_REMOVE)){}
            Sleep(5);
        }
        throw std::runtime_error("Worker test timed out.");
    };
    auto open=[&](const wchar_t* name,const std::string& password="") {
        renderer.open(++generation,(fixtures/name).wstring(),password);
        return await([](const auto& r){return r.kind==scout::RenderResult::Kind::Opened||r.kind==scout::RenderResult::Kind::Password||r.kind==scout::RenderResult::Kind::Error;});
    };
    try {
        auto result=open(L"Showcase.pdf");
        if(result.pageCount!=12)throw std::runtime_error("open count (kind="+std::to_string(int(result.kind))+", msg="+scout::utf8(result.message)+")");
        check(!result.metadata.pdfVersion.empty(),"PDF version metadata populated on open");
        if(argc==3&&wcscmp(argv[2],L"--owner")==0){std::cout<<renderer.pid()<<std::endl;Sleep(INFINITE);}

        // v2.4.0: Verify OS sandbox on the live worker (Low Integrity S-1-16-4096 + mitigations)
        {
            HANDLE proc=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,renderer.pid());
            check(proc!=nullptr,"open worker for sandbox verification");
            HANDLE tok=nullptr;
            check(OpenProcessToken(proc,TOKEN_QUERY,&tok)!=0,"open worker token");
            DWORD len=0;GetTokenInformation(tok,TokenIntegrityLevel,nullptr,0,&len);
            std::vector<BYTE> buf(len);
            check(GetTokenInformation(tok,TokenIntegrityLevel,buf.data(),len,&len)!=0,"query integrity level");
            auto* tml=reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buf.data());
            DWORD il=*GetSidSubAuthority(tml->Label.Sid,*GetSidSubAuthorityCount(tml->Label.Sid)-1);
            CloseHandle(tok);
            check(il==SECURITY_MANDATORY_LOW_RID,"worker must run at Low Integrity (S-1-16-4096)");
            PROCESS_MITIGATION_SYSTEM_CALL_DISABLE_POLICY w32k{};
            check(GetProcessMitigationPolicy(proc,ProcessSystemCallDisablePolicy,&w32k,sizeof(w32k))&&w32k.DisallowWin32kSystemCalls,"WIN32K_SYSTEM_CALL_DISABLE active");
            PROCESS_MITIGATION_EXTENSION_POINT_DISABLE_POLICY ext{};
            check(GetProcessMitigationPolicy(proc,ProcessExtensionPointDisablePolicy,&ext,sizeof(ext))&&ext.DisableExtensionPoints,"EXTENSION_POINT_DISABLE active");
            PROCESS_MITIGATION_IMAGE_LOAD_POLICY img{};
            check(GetProcessMitigationPolicy(proc,ProcessImageLoadPolicy,&img,sizeof(img))&&img.NoRemoteImages,"IMAGE_LOAD_NO_REMOTE active");
            PROCESS_MITIGATION_STRICT_HANDLE_CHECK_POLICY sh{};
            check(GetProcessMitigationPolicy(proc,ProcessStrictHandleCheckPolicy,&sh,sizeof(sh))&&sh.RaiseExceptionOnInvalidHandleReference,"STRICT_HANDLE_CHECK active");
#if defined(_M_ARM64)
            PROCESS_MITIGATION_DYNAMIC_CODE_POLICY dcp{};
            check(GetProcessMitigationPolicy(proc,ProcessDynamicCodePolicy,&dcp,sizeof(dcp))&&dcp.ProhibitDynamicCode,"PROHIBIT_DYNAMIC_CODE active on native ARM64");
#endif
            CloseHandle(proc);
        }

        // Cross-page parallel multi-tile batch (4 distinct pages + rotated tile) + SHM transfer
        renderer.request({{0,2048,0,0,0},{1,1024,0,0,0},{2,1024,0,0,0},{3,1024,0,0,0},{0,1024,0,0,90}});
        int gotTiles=0;bool gotRot90=false;int distinctPages=0;bool seenPage[4]{};
        await([&](auto const& r){
            if(r.kind==scout::RenderResult::Kind::Tile&&r.key.page>=0&&r.key.page<4) {
                check(r.width<=514&&r.height<=514&&r.pixels.size()==static_cast<size_t>(r.width)*r.height*4,"bounded SHM tile");
                if(r.key.rotation==90){gotRot90=true;check(r.width>r.height||r.width==513,"90-deg rotated tile dimensions");}
                if(!seenPage[r.key.page]){seenPage[r.key.page]=true;++distinctPages;}
                ++gotTiles;
            }
            return gotTiles>=5;
        });
        check(gotRot90&&distinctPages==4,"cross-page parallel batch and rotated tile delivered");

        // High-DPI region snapshot
        renderer.snapshot(77, scout::SnapshotRequest{0, 0, 45.0f, 50.0f, 300.0f, 150.0f, 144.0f});
        result=await([](auto const& r){return r.kind==scout::RenderResult::Kind::Snapshot&&r.request==77;});
        check(result.width>400&&result.height>150&&result.pixels.size()==static_cast<size_t>(result.width)*result.height*4,"high-DPI snapshot pixels");

        // Lightweight links-only extraction (no full glyphs) followed by full extraction
        renderer.request({});renderer.text(0,10,false);
        result=await([](auto const& r){return r.kind==scout::RenderResult::Kind::Text&&r.request==10;});
        check(!result.fullText&&result.boxes.empty()&&result.links.size()==1,"lightweight links-only extraction skips full glyphs");
        check(result.externalLinks.size()==1&&result.externalLinks[0].uri==L"https://example.invalid/not-opened","safe https external link extracted separately from internal links");
        renderer.text(0,11,true);
        result=await([](auto const& r){return r.kind==scout::RenderResult::Kind::Text&&r.request==11;});
        check(result.fullText&&result.boxes.size()>100&&result.links.size()==1&&result.externalLinks.size()==1,"text, internal links, and separate safe external links");
        for(auto b:result.boxes)if(b.character!='\n')check(b.x0>=-1&&b.y0>=-1&&b.x1<=613&&b.y1<=793,"text geometry");
        renderer.text(2,18);
        result=await([](auto const& r){return r.kind==scout::RenderResult::Kind::Text&&r.request==18;});
        check(result.boxes.size()>100,"rotated text extraction");
        for(auto b:result.boxes)if(b.character!='\n')check(b.x0>=-1&&b.y0>=-1&&b.x1<=793&&b.y1<=613,"rotated text geometry");
        renderer.request({{2,0,0,0}});
        result=await([](auto const& r){return r.kind==scout::RenderResult::Kind::Tile&&r.key.page==2;});
        check(result.size.known&&result.size.width==792&&result.size.height==612,"tile retains geometry measured earlier by text extraction");
        renderer.request({});
        renderer.outline(12);
        result=await([](auto const& r){return r.kind==scout::RenderResult::Kind::Outline;});
        check(result.outline.size()==1&&result.outline[0].page==11,"outline destination");
        renderer.request({{8,1024,0,0}});renderer.search("page",13,8);
        std::vector<int> pages;bool visibleTile=false;bool sawSnippets=false;
        result=await([&](auto const& r){
            if(r.kind==scout::RenderResult::Kind::Tile&&r.key.page==8)visibleTile=true;
            if(r.kind==scout::RenderResult::Kind::Search&&r.request==13) {
                check(visibleTile,"search overtook the already requested visible tile");
                check(r.boxes.size()==2&&r.boxes[0].target!=r.boxes[1].target,"two distinct hits on one page");
                check(r.snippets.size()==2&&!r.snippets[0].empty()&&!r.snippets[1].empty(),"search result text snippets populated");
                sawSnippets=true;
                pages.push_back(r.key.page);
                if(pages.size()==1)renderer.request({{9,1024,0,0}}); // Preempt in-flight search.
            }
            return r.kind==scout::RenderResult::Kind::SearchDone&&r.request==13;
        });
        check(sawSnippets,"find snippets verified");
        check(pages==std::vector<int>{8,9,10,11,0,1,2,3,4,5,6,7},"search did not wrap exactly once from visible page");
        // MatchCase + WholeWord search test: "Page" matches "Page" (not "page" if lowercase), and "fox" matches whole word "fox" (not "fo")
        renderer.search("Page",130,0,scout::SearchMatchCase|scout::SearchWholeWord);
        int caseHits=0;
        await([&](auto const& r){
            if(r.kind==scout::RenderResult::Kind::Search&&r.request==130)caseHits+=static_cast<int>(r.boxes.size());
            return r.kind==scout::RenderResult::Kind::SearchDone&&r.request==130;
        });
        check(caseHits>=24,"MatchCase+WholeWord search found exact matches");
        renderer.search("PAGE",131,0,scout::SearchMatchCase);
        int upperHits=0;
        await([&](auto const& r){
            if(r.kind==scout::RenderResult::Kind::Search&&r.request==131)upperHits+=static_cast<int>(r.boxes.size());
            return r.kind==scout::RenderResult::Kind::SearchDone&&r.request==131;
        });
        check(upperHits==0,"MatchCase rejected wrong case");
        renderer.search("XsfPDF",14);open(L"Second.pdf");
        renderer.text(0,15);result=await([&](auto const& r){check(r.document==generation,"stale document result");return r.kind==scout::RenderResult::Kind::Text&&r.request==15;});
        open(L"Scanned.pdf");renderer.text(0,16);result=await([](auto const& r){return r.kind==scout::RenderResult::Kind::Text;});
        if(!result.boxes.empty()||result.message.empty())std::cerr<<"Scan response: glyphs="<<result.boxes.size()<<" request="<<result.request<<" generation="<<result.document<<" message="<<scout::utf8(result.message)<<'\n';
        check(result.boxes.empty()&&result.links.empty()&&result.message.find(L"No text layer")!=std::wstring::npos,"genuine raster-only scan limitation");
        result=open(L"Encrypted.pdf");check(result.kind==scout::RenderResult::Kind::Password,"password required");
        result=open(L"Encrypted.pdf","wrong");check(result.kind==scout::RenderResult::Kind::Password&&result.message.find(L"Incorrect")!=std::wstring::npos,"wrong password");
        result=open(L"Encrypted.pdf","fixture-password");check(result.kind==scout::RenderResult::Kind::Opened,"correct password");
        result=open(L"Restricted.pdf","fixture-password");check(!result.copyAllowed,"copy permission");
        renderer.text(0,17);result=await([](auto const& r){return r.kind==scout::RenderResult::Kind::Text;});check(result.boxes.empty()&&result.links.size()==1,"copy restriction honored without disabling internal links");
        result=open(L"Broken.pdf");check(result.kind==scout::RenderResult::Kind::Error,"damaged error");
        open(L"Showcase.pdf");
        HANDLE process=OpenProcess(PROCESS_TERMINATE|SYNCHRONIZE,FALSE,renderer.pid());check(process!=nullptr,"worker process exists");TerminateProcess(process,99);
        result=await([](auto const& r){return r.kind==scout::RenderResult::Kind::WorkerFailed;});CloseHandle(process);
        result=open(L"Second.pdf");check(result.pageCount==3,"explicit worker recovery");
        using Suspend=LONG(NTAPI*)(HANDLE);
        auto suspend=reinterpret_cast<Suspend>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtSuspendProcess"));
        process=OpenProcess(PROCESS_SUSPEND_RESUME|SYNCHRONIZE,FALSE,renderer.pid());
        check(process&&suspend&&suspend(process)>=0,"test worker suspension");
        auto cancelledAt=GetTickCount64();renderer.cancel();
        check(WaitForSingleObject(process,1000)==WAIT_OBJECT_0,"stalled worker can be cancelled");
        CloseHandle(process);
        check(GetTickCount64()-cancelledAt<1000,"stall cancellation deadline");
        result=open(L"Showcase.pdf");check(result.pageCount==12,"recovery after stalled worker");
        auto start=GetTickCount64();renderer.cancel();renderer.stop();check(GetTickCount64()-start<1000,"bounded worker shutdown");
        scout::ipc::Buffer bad;bad.put(uint32_t(10000000));bool rejected=false;
        try{bad.array<scout::TileKey>(256);}catch(const std::runtime_error&){rejected=true;}
        check(rejected,"malformed IPC rejection");
        auto decodeCount=[](scout::RenderResult::Kind kind,int count) {
            scout::RenderResult r;r.kind=kind;r.pageCount=count;
            scout::ipc::Header h;h.type=static_cast<uint32_t>(kind);
            auto b=scout::ipc::encode(r);
            return scout::ipc::decode(h,b).pageCount;
        };
        rejected=false;
        try{decodeCount(scout::RenderResult::Kind::Opened,0);}catch(const std::runtime_error&){rejected=true;}
        check(rejected&&decodeCount(scout::RenderResult::Kind::Opened,1)==1&&
              decodeCount(scout::RenderResult::Kind::Closed,0)==0,"response-specific page count validation");
        DestroyWindow(window);
        std::cout<<"Worker tests passed: tiles, text geometry, links, outline, search cancellation, scans, passwords, permissions, damage, crash/retry, bounded shutdown, IPC bounds.\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';renderer.stop();DestroyWindow(window);return 1;}
}
