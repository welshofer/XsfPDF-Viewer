#include "../src/print_gdi.h"
#include "../src/print_spool.h"
#include "../src/renderer.h"
#include "../src/render_protocol.h"
#include <filesystem>
#include <iostream>

namespace {
using namespace scout;
void check(bool pass,const char* why) { if (!pass) throw std::runtime_error(why); }
template<class Fn> void rejects(Fn fn,const char* why) {
    try { fn(); } catch (const std::runtime_error&) { return; }
    throw std::runtime_error(why);
}
void planning() {
    auto ranges=printRanges({{7,9},{2,4},{3,6}},10);
    check(ranges.size()==1 && ranges[0].first==2 && ranges[0].last==9,"range normalization");
    for (auto r : {PrintRange{0,1},{5,4},{1,11}}) rejects([&]{printRanges({r},10);},"invalid range accepted");
    rejects([]{printRanges({},5);},"no selected range accepted");
    PrinterMetrics d{600,300,4800,3000,5100,3300,100,200};
    auto plan=planPrintedPage({612,792,true},0,d,PrintSizing::Actual,PrintPermission::Full);
    auto& b=plan.band;
    check(!b.rotate && std::abs(b.scaleX*72-600)<1e-8 && std::abs(b.scaleY*72-300)<1e-8,"actual size anisotropic printer");
    check(std::abs(b.offsetX+100)<1e-7 && std::abs(b.offsetY+200)<1e-7,"hardware offsets for actual size");
    auto fit=planPrintedPage({792,612,true},0,d,PrintSizing::Fit,PrintPermission::Full);
    check(fit.band.rotate && std::abs(fit.band.offsetY)<1e-8 && fit.band.offsetX>0,"rotate and center inside printable area");
    check(fit.rows*fit.band.width*4<=MaxPrintBandBytes && fit.band.width==4800 && fit.band.rasterHeight==3000,"bounded native DPI print band");
    auto low=planPrintedPage({144,144,true},0,d,PrintSizing::Fit,PrintPermission::Reduced);
    check(low.band.scaleX*72<=150 && low.band.scaleY*72<=150 && low.band.width<=1200 && low.band.rasterHeight<=1500,"reduced print quality on enlarged page");
    int rows=0,edge=0;
    while (rows<low.band.rasterHeight) {
        check(low.deviceY(rows)==edge,"band continuity");
        rows+=std::min(low.rows,low.band.rasterHeight-rows);
        auto next=low.deviceY(rows); check(next>edge,"empty band"); edge=next;
    }
    check(edge==d.height,"final band edge");
    d.top=301; rejects([&]{planPrintedPage({612,792,true},0,d,PrintSizing::Fit,PrintPermission::Full);},"invalid printer margins");
    rejects([] {
        ipc::Header h; RenderResult r;r.kind=RenderResult::Kind::PrintPixels;r.width=2000;r.height=200;
        auto body=ipc::encode(r);h.type=uint32_t(r.kind);h.pixelBytes=1600000;ipc::decode(h,body);
    },"oversized print result accepted");

    // v2.4.0: software copies + collate ordering + view rotation in print plan
    auto collated = expandPrintPages({{1, 3}}, 2, true);
    check(collated == std::vector<uint32_t>{1, 2, 3, 1, 2, 3}, "collated copy order");
    auto uncollated = expandPrintPages({{1, 3}}, 2, false);
    check(uncollated == std::vector<uint32_t>{1, 1, 2, 2, 3, 3}, "uncollated copy order");
    rejects([]{ expandPrintPages({{1, 1}}, 0, false); }, "zero copies accepted");
    PrinterMetrics portraitPaper{600, 600, 4800, 6000, 5100, 6600, 150, 300};
    auto rot180 = planPrintedPage({612, 792, true}, 0, portraitPaper, PrintSizing::Fit, PrintPermission::Full, 180);
    check(rot180.band.rotate == 2, "180-deg view rotation propagated to print band");
    auto rot90 = planPrintedPage({612, 792, true}, 0, portraitPaper, PrintSizing::Fit, PrintPermission::Full, 90);
    check(rot90.band.rotate == 2, "90-deg portrait becomes landscape and auto-rotates on portrait paper");
}

// Exercises the real GDI DIB transfer against an in-memory bitmap. This class
// has no printer handle, no spooler entry point, and cannot submit a print job.
struct MemoryPrinter {
    PrinterMetrics device{144,72,1224,792,1256,814,16,11};
    HDC dc=nullptr;
    HBITMAP image=nullptr;
    HGDIOBJ original=nullptr;
    int documents=0,completed=0,aborted=0,pages=0,pageEnds=0,bands=0,edge=0,sampleWidth=0;
    enum Failure { None, Start, Write, End } failure=None;
    std::function<void()> afterBand,verifyPage;
    MemoryPrinter() {
        dc=CreateCompatibleDC(nullptr);
        BITMAPINFO dib{};dib.bmiHeader={sizeof(BITMAPINFOHEADER),device.width,-device.height,1,32,BI_RGB};
        void* bits=nullptr; image=CreateDIBSection(dc,&dib,DIB_RGB_COLORS,&bits,nullptr,0);
        check(dc && image && bits,"create memory-only GDI test device");
        original=SelectObject(dc,image);
    }
    ~MemoryPrinter(){SelectObject(dc,original);DeleteObject(image);DeleteDC(dc);}
    PrinterMetrics metrics() const { return device; }
    void beginDocument(){if(failure==Start) throw std::runtime_error("offline");++documents;}
    void beginPage(){++pages;edge=0;}
    void writeBand(const PrintBand& b,const std::vector<unsigned char>& pixels,int top,int width,int height) {
        if(failure==Write) throw std::runtime_error("driver stopped");
        check(top==edge && width==device.width && pixels.size()<=MaxPrintBandBytes,"page coverage or band memory");
        writePrinterDib(dc,b,pixels,top,width,height);sampleWidth=b.width;edge+=height;++bands;if(afterBand)afterBand();
    }
    void endPage(){check(edge==device.height,"incomplete printed page");++pageEnds;if(verifyPage)verifyPage();}
    void endDocument(){if(failure==End) throw std::runtime_error("end failed");++completed;}
    void abortDocument(){++aborted;}
    COLORREF at(int x,int y) const {return GetPixel(dc,x,y);}
};
struct FakeSource {
    bool cancelled=false;
    void check(){if(cancelled)throw std::runtime_error("cancelled");}
    PageSize measure(int){return {612,792,true};}
    std::vector<unsigned char> raster(const PrintBand& b){return std::vector<unsigned char>(size_t(b.width)*b.height*4,255);}
};
void failures() {
    for (auto failure : {MemoryPrinter::Start,MemoryPrinter::Write,MemoryPrinter::End,MemoryPrinter::None}) {
        MemoryPrinter sink; FakeSource src;sink.failure=failure;
        if (failure==MemoryPrinter::None) sink.afterBand=[&]{src.cancelled=true;};
        rejects([&]{spoolPrintedPages(src,sink,{{1,2}},2,PrintSizing::Actual,PrintPermission::Full,[](auto){});},"bad job completed");
        check(!sink.completed && sink.aborted==(failure==MemoryPrinter::Start?0:1),"AbortDoc on partial job");
        if (src.cancelled) check(sink.bands==1&&!sink.pageEnds,"cancel between bands");
    }
    FakeSource src;MemoryPrinter sink;
    rejects([&]{spoolPrintedPages(src,sink,{{1,1}},1,PrintSizing::Fit,PrintPermission::None,[](auto){});},"permission ignored");
    check(!sink.documents,"spooling started without permission");

    // Verify collated/uncollated spooling and 3-arg progress (page, index, total)
    MemoryPrinter copySink;
    std::vector<uint32_t> order, indices;
    uint32_t seenTotal = 0;
    spoolPrintedPages(src, copySink, {{1, 2}}, 3, PrintSizing::Fit, PrintPermission::Full,
        [&](uint32_t p, uint32_t idx, uint32_t tot){ order.push_back(p); indices.push_back(idx); seenTotal = tot; },
        2, true, 0);
    check(order == std::vector<uint32_t>{1, 2, 1, 2} && indices == std::vector<uint32_t>{1, 2, 3, 4} && seenTotal == 4 && copySink.pages == 4 && copySink.completed == 1,
        "collated multi-copy spooling with progress totals");
}
void integration(const std::filesystem::path& fixtures) {
    HWND window=CreateWindowW(L"STATIC",L"",0,0,0,0,0,HWND_MESSAGE,nullptr,nullptr,nullptr);
    Renderer renderer(window);uint64_t gen=0;
    auto open=[&](const wchar_t* name,const std::string& password="") {
        renderer.open(++gen,(fixtures/name).wstring(),password);
        auto until=GetTickCount64()+30000;
        do {
            for(auto& r:renderer.drain()) if(r.document==gen &&
                (r.kind==RenderResult::Kind::Opened || r.kind==RenderResult::Kind::Password)) return r;
                else if(r.kind==RenderResult::Kind::WorkerFailed||r.kind==RenderResult::Kind::Error) throw std::runtime_error(utf8(r.message));
            Sleep(5);
        } while(GetTickCount64()<until);
        throw std::runtime_error("Opening print fixture timed out.");
    };
    auto r=open(L"Print marks.pdf");check(r.pageCount==4&&r.printPermission==PrintPermission::Full,"ordinary PDF print permission");
    auto src=renderer.beginPrint(gen);
    auto aligned=planPrintedPage(src->measure(0),0,{600,600,5100,6600,5100,6600,0,0},PrintSizing::Actual,r.printPermission);
    auto native=src->raster(aligned.band);
    check(aligned.band.width==5100 && native.size()<=MaxPrintBandBytes,"600 DPI native print band");
    for (int line=0;line<8;++line) {
        size_t pos=(size_t(10)*5100+600+line*4)*4;
        check(native[pos]<32 && native[pos+8]>224,"600 DPI two-dot lines and gaps must survive");
    }
    auto crop=src->measure(3);check(crop.width==572 && crop.height==732,"print worker crop box");
    HANDLE write=CreateFileW((fixtures/L"Print marks.pdf").c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
    if (write!=INVALID_HANDLE_VALUE) CloseHandle(write);
    check(write==INVALID_HANDLE_VALUE,"original PDF was not held read-only");
    MemoryPrinter sink;
    std::vector<unsigned> selected;
    sink.verifyPage=[&] {
        if (selected.back()==1) {
            check(sink.at(16,8)==RGB(0,255,0) && sink.at(16,784)==RGB(0,0,255),"upright top-down printer pixels");
            check(sink.at(216,684)==RGB(255,0,0) && sink.at(504,684)==RGB(255,255,255),"print-only and view-only annotations");
        } else if (selected.back()==2)
            check(sink.at(1208,8)==RGB(0,255,0) && sink.at(16,8)==RGB(0,0,255),"landscape print orientation");
        else if (selected.back()==3)
            check(sink.at(1208,784)==RGB(0,255,0) && sink.at(1208,8)==RGB(0,0,255),"PDF Rotate plus paper orientation");
        else check(sink.at(52,32)==RGB(0,255,0) && sink.at(32,20)==RGB(255,255,255),"cropped-away marks bled into paper margins");
    };
    spoolPrintedPages(*src,sink,{{3,4},{1,2}},4,PrintSizing::Actual,r.printPermission,[&](auto n){selected.push_back(n);});
    check(selected==std::vector<unsigned>{1,2,3,4} && sink.bands>sink.pages && sink.pageEnds==4 && sink.completed==1 && !sink.aborted,"multi-page printer transaction");
    src->close("done");
    auto locked=open(L"No print.pdf");
    check(locked.kind==RenderResult::Kind::Password && locked.printPermission==PrintPermission::None,"locked file advertised print");
    src=renderer.beginPrint(gen);rejects([&]{src->measure(0);},"worker printed before authentication");
    r=open(L"No print.pdf","fixture-password");check(r.printPermission==PrintPermission::None,"no-print permission missing");
    src=renderer.beginPrint(gen);PrintBand band;band.width=100;band.height=10;band.rasterHeight=100;
    rejects([&]{src->measure(0);},"worker measured prohibited print");rejects([&]{src->raster(band);},"worker rendered prohibited print");
    r=open(L"Restricted.pdf","fixture-password");check(r.printPermission==PrintPermission::Reduced,"reduced permission missing");
    src=renderer.beginPrint(gen);src->measure(0);band.scaleX=300/72.0;
    rejects([&]{src->raster(band);},"worker accepted 300 DPI restricted print raster");
    band.scaleX=band.scaleY=150/72.0;check(src->raster(band).size()==4000,"150 DPI restricted print raster");
    MemoryPrinter reduced;reduced.device.dpiX=600;reduced.device.dpiY=300;
    spoolPrintedPages(*src,reduced,{{2,2}},r.pageCount,PrintSizing::Fit,r.printPermission,[](auto p){check(p==2,"current page only");});
    check(reduced.pages==1 && reduced.pageEnds==1 && reduced.completed==1 && reduced.sampleWidth==306,"reduced print bands upsampled to device DPI");
    r=open(L"Restricted.pdf","fixture-owner");
    check(r.printPermission==PrintPermission::Full && src->closed(),"document change / owner permission");
    rejects([&]{src->raster(band);},"stale job accessed a new document");
    src=renderer.beginPrint(gen);src->measure(0);
    sink.afterBand=[&]{
        HANDLE worker=OpenProcess(PROCESS_TERMINATE,FALSE,renderer.pid());check(worker!=nullptr,"open test worker");
        const BOOL killed=TerminateProcess(worker,1);CloseHandle(worker);check(killed!=FALSE,"terminate test worker");
    };sink.verifyPage={};
    rejects([&]{spoolPrintedPages(*src,sink,{{1,1}},r.pageCount,PrintSizing::Fit,r.printPermission,[](auto){});},"lost worker didn't abort");
    check(sink.aborted==1 && src->closed(),"worker disconnect left job open");
    renderer.stop();DestroyWindow(window);
}
}
int wmain(int argc,wchar_t** argv) {
    try {
        planning();failures();std::cout<<"Print planning and mock spool failure/cancellation tests passed.\n";
        if(argc>1){integration(argv[1]);std::cout<<"Worker -> GDI memory printer passed: print-only annotations, rotation, crop, permissions, source pin, pagination and cancellation. No printer jobs sent.\n";}
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
