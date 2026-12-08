#include "../src/document_state.h"
#include <iostream>
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
int wmain(int argc,wchar_t** argv) {
    if(argc!=2)return 2;
    const std::filesystem::path file=argv[1];
    try {
        auto restored=[](size_t active,const char* rows) {
            std::istringstream input(std::to_string(active)+"\n"+rows);
            return scout::readSession(input,[](auto const& path){return path!=L"missing";});
        };
        auto session=restored(1,"missing A B");
        require(session.paths==std::vector<std::wstring>{L"A",L"B"} && session.active==0,"restore remaps surviving active row");
        require(restored(2,"missing A B").active==1 && restored(1,"A B").active==1,"restore retains non-first survivor");
        require(restored(1,"A missing B").active==0 && restored(0,"missing").paths.empty(),"restore fallback for missing active row");
        const auto prefs=file.wstring()+L".prefs";
        std::error_code ec;std::filesystem::remove(file,ec);std::filesystem::remove(prefs,ec);
        scout::ReadingHistory a(file),b(file);
        scout::ReadingState state;state.identity={1,2,300,4};state.page=17;state.mode=3;state.zoom=1.5;state.rx=.2;state.ry=.4;state.rotation=90;
        a.put(L"generated-a.pdf",state);a.save();
        state.page=8;state.rotation=270;b.put(L"generated-b.pdf",state);b.save();
        scout::ReadingHistory merged(file);
        require(merged.get(L"generated-a.pdf",state.identity)->page==17&&merged.get(L"generated-a.pdf",state.identity)->rotation==90,"multi-window history merge retained A and rotation");
        require(merged.get(L"generated-b.pdf",state.identity)->page==8&&merged.get(L"generated-b.pdf",state.identity)->rotation==270,"multi-window history merge retained B and rotation");
        auto modified=state.identity;modified.modified++;
        require(!merged.get(L"generated-a.pdf",modified),"changed file history invalidated");
        for(int i=0;i<100;++i){state.page=i;merged.put(L"generated-"+std::to_wstring(i)+L".pdf",state);}
        merged.save();scout::ReadingHistory bounded(file);
        require(!bounded.get(L"generated-0.pdf",state.identity),"old history bounded");
        require(bounded.get(L"generated-99.pdf",state.identity)->page==99,"latest history retained");
        auto recent=bounded.recent();
        require(recent.size()==3&&recent[0].state.page==99&&recent[2].state.page==97,"recent list missing/order wrong");
        state.page=59;bounded.put(L"generated-98.pdf",state);recent=bounded.recent();
        require(recent[0].path==L"generated-98.pdf"&&recent[0].state.page==59&&recent[2].path==L"generated-97.pdf","revisit should replace and promote, not duplicate");
        bounded.setHidden(true);bounded.save();merged.refresh();
        require(merged.hidden()&&merged.recent().empty()&&merged.get(L"generated-98.pdf",state.identity)->page==59,"Hide should persist without deleting the reading position");
        merged.put(L"pending.pdf",state);bounded.clear();merged.save();
        scout::ReadingHistory empty(file);require(empty.hidden()&&empty.recent().empty()&&!empty.get(L"pending.pdf",state.identity),"stale save revived cleared history or ignored Hide");
        require(!empty.get(L"generated-99.pdf",state.identity),"clear history persisted");
        empty.setHidden(false);merged.refresh();require(!merged.hidden(),"Show did not propagate");

        const auto sample=file.wstring()+L".pdf";std::ofstream{std::filesystem::path(sample)}<<"fixture";
        HANDLE h=CreateFileW(sample.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
        require(h!=INVALID_HANDLE_VALUE,"fixture creation failed");state.identity=scout::identity(h);CloseHandle(h);
        using History=scout::ReadingHistory;
        History::Entry entry{sample,state};
        require(History::check(entry)==History::Availability::Same,"one-click resume unavailable for matching file");
        std::ofstream{std::filesystem::path(sample),std::ios::app}<<" updated";
        require(History::check(entry)==History::Availability::Changed,"changed file accepted");
        std::filesystem::remove(sample);require(History::check(entry)==History::Availability::Unavailable,"missing file accepted");

        // v2.4.0: window geometry clamping
        RECT work{0, 0, 1920, 1040};
        auto offscreen = scout::clampWindowGeometry({3000, -500, 1000, 700, false, true}, work, 640, 480);
        require(offscreen.x == 920 && offscreen.y == 0 && offscreen.width == 1000 && offscreen.height == 700, "off-screen window clamped into work area");
        auto tiny = scout::clampWindowGeometry({100, 100, 200, 150, true, true}, work, 640, 480);
        require(tiny.width == 640 && tiny.height == 480 && tiny.maximized, "undersized window clamped to min size and kept maximized flag");
        auto huge = scout::clampWindowGeometry({-100, -100, 4000, 3000, false, true}, work, 640, 480);
        require(huge.x == 0 && huge.y == 0 && huge.width == 1920 && huge.height == 1040, "oversized window clamped to monitor work area");

        // v2.4.0: event-driven DocumentWatch (modify, rename, remove)
        const auto watchDir = file.parent_path() / L"watch-test-dir";
        std::filesystem::remove_all(watchDir, ec);
        std::filesystem::create_directories(watchDir);
        const auto watched = watchDir / L"watched.pdf";
        const auto renamed = watchDir / L"renamed.pdf";
        { std::ofstream out(watched); out << "initial pdf bytes"; }
        HWND msgWin = CreateWindowW(L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
        {
            scout::DocumentWatch watch(msgWin);
            auto waitWatch = [&](auto pred, const char* why) {
                const auto deadline = GetTickCount64() + 5000;
                while (GetTickCount64() < deadline) {
                    for (auto& r : watch.drain()) if (pred(r)) return r;
                    Sleep(15);
                }
                throw std::runtime_error(why);
            };
            watch.watch(watched.wstring(), 1);
            auto init = waitWatch([](const auto& r){ return r.generation == 1 && !r.changed && r.identity.valid(); }, "DocumentWatch initial identity");
            { std::ofstream out(watched, std::ios::app); out << " modified"; }
            waitWatch([](const auto& r){ return r.generation == 1 && r.changed && r.message.find(L"changed") != std::wstring::npos; }, "event-driven modify detection");

            watch.watch(watched.wstring(), 2);
            waitWatch([](const auto& r){ return r.generation == 2 && !r.changed && r.identity.valid(); }, "DocumentWatch gen 2 identity");
            std::filesystem::rename(watched, renamed);
            auto ren = waitWatch([](const auto& r){ return r.generation == 2 && r.changed && r.message.find(L"renamed") != std::wstring::npos; }, "event-driven rename detection");
            require(std::filesystem::path(ren.path).filename() == L"renamed.pdf", "rename reported new path");

            watch.watch(renamed.wstring(), 3);
            waitWatch([](const auto& r){ return r.generation == 3 && !r.changed && r.identity.valid(); }, "DocumentWatch gen 3 identity");
            std::filesystem::remove(renamed);
            waitWatch([](const auto& r){ return r.generation == 3 && r.changed && r.message.find(L"removed") != std::wstring::npos; }, "event-driven remove detection");
        }
        DestroyWindow(msgWin);
        std::filesystem::remove_all(watchDir, ec);
        std::filesystem::remove(file);std::filesystem::remove(prefs);
        std::cout<<"Reading-state tests passed: latest three, revisit order, bounded merge, shared Hide/Show/Clear, unchanged/changed/missing checks, window geometry clamp, and event-driven DocumentWatch.\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
