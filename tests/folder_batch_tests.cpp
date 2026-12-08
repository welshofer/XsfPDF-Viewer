#include "../src/browser.h"
#include "../src/folder_batch.h"
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs=std::filesystem;
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
int wmain() {
    try {
        const auto root=fs::temp_directory_path()/(L"XsfPDF-folder-batch-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
        require(fs::create_directory(root),"could not create isolated fixture");
        struct Cleanup{fs::path path;~Cleanup(){std::error_code ec;fs::remove_all(path,ec);}}cleanup{root};
        for(int i=1;i<=10000;++i)fs::create_directory(root/(L"Folder "+std::to_wstring(i)));
        std::ofstream(root/L"Read now.PdF")<<"%PDF-1.4\n";
        std::ofstream(root/L"Not indexed.txt")<<"ignored";

        scout::BrowserWorker worker(nullptr);
        worker.enumerate(7,1,1,root.wstring());
        std::vector<scout::FolderResult> results;
        const auto deadline=GetTickCount64()+30000;
        while((results=worker.drain()).empty()&&GetTickCount64()<deadline)Sleep(2);
        require(results.size()==1&&!results[0].cancelled&&results[0].error.empty(),"folder scan failed");
        auto& result=results[0];scout::FolderTicket ticket{result.node,result.revision,result.selection};
        require(ticket.current(1,7,1),"wrong scan ticket");
        require(result.files.size()==1&&result.files.front().name==L"Read now.PdF","PDF list unavailable before tree population");
        scout::FolderBatch batch{std::move(result.folders)};
        size_t added=0,slices=0;
        auto append=[&](auto const& name){require(name==L"Folder "+std::to_wstring(++added),"duplicate, missing or unsorted child");};
        require(!batch.appendSlice(append)&&added>0&&added<10000,"first turn monopolized the tree");++slices;
        require(!ticket.current(2,7,1)&&!ticket.current(1,8,2)&&!ticket.current(1,7,3),"stale refresh, selection or revisit accepted");
        scout::FolderTicket resumed{7,2,3};
        while(resumed.current(2,7,3)){++slices;if(batch.appendSlice(append))break;}
        require(added==10000&&slices>1,"partial population did not resume to completion");
        require(scout::FolderTicket{9,4,0}.current(4,7,3),"independent expansion lost with selection");
        std::cout<<"10000 actual subfolders, 1 PDF available before tree work, "<<slices
                 <<" bounded slices, no lost/duplicated children after revisiting.\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
