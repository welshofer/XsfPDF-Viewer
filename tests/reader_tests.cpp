#include "../src/page_text.h"
#include "../src/search_matches.h"
#include <iostream>
#include <stdexcept>

namespace {
void check(bool value,const char* why){if(!value)throw std::runtime_error(why);}
scout::RenderResult reply(uint64_t doc,int page,uint64_t request) {
    scout::RenderResult r;r.document=doc;r.key.page=page;r.request=request;r.kind=scout::RenderResult::Kind::Text;
    r.boxes={{0,0,10,10,'A'}, {10,0,20,10,0x1f642}, {20,0,30,10,'B'}};
    r.links={{0,0,5,5,0,1},{5,0,10,5,0,-1},{10,0,20,5,0,99}};return r;
}
void selectionLifetime() {
    scout::PageText text;std::wstring clipboard=L"sentinel";int writes=0;
    auto sink=[&](const std::wstring& value){++writes;clipboard=value;};
    text.reset(1,0);text.select(25,2,true);text.select(2,2,false);
    auto r=reply(1,0,text.request());const auto old=r.request;
    check(text.accept(r,true,2),"current reply rejected");
    check(text.copyTo(sink)==4&&writes==1&&clipboard==L"A\U0001f642B","pending reverse selection or UTF-16 copy");
    text.reset(); // Close/minimize/replacement discards backing storage and selection together.
    clipboard=L"leave me alone";
    check(!text.copyTo(sink)&&text.pageString().empty()&&text.linkTarget(old,0)<0,"discarded selection or link survived");
    text.reset(1,0);text.select(1,2,true);auto delayed=reply(1,0,text.request());
    text.reset(1,0);auto restored=reply(1,0,text.request());
    check(!text.accept(delayed,true,2)&&text.accept(restored,true,2),"same-page stale reply accepted on restore");
    text.select(25,2,false);
    check(!text.copyTo(sink),"restored page inherited the pending drag");
    for(uint64_t doc=2;doc<=8;++doc){
        text.reset(doc,0);auto stale=reply(doc-1,0,text.request());
        check(!text.accept(stale,true,2)&&!text.copyTo(sink),"old file text accepted during rapid switch");
    }
    text.select(1,2,true);r=reply(8,0,text.request());
    check(text.accept(r,false,2)&&!text.copyTo(sink)&&text.pageString().empty(),"copy-restricted glyphs exposed");
    check(text.links().size()==1&&text.linkTarget(text.request(),0)==1,"valid internal link missing on restricted document");
    check(writes==1&&clipboard==L"leave me alone","invalid copy touched the clipboard sink");
}
void groupedFind() {
    scout::SearchMatches hits;
    const scout::TextBox a{0,0,4,4,0,0},b{4,5,8,9,0,0},c{12,0,18,4,0,1};
    hits.appendPage(4,{a,b,c});hits.appendPage(0,{a});hits.appendPage(4,{a,b,c});
    check(hits.size()==3&&hits.groups().size()==2,"duplicate or multi-line hits counted incorrectly");
    check(!hits.onPage(3)&&hits.onPage(4)->count==2&&hits.onPage(0)->first==2,"page grouping lost discovery order");
    check(hits.onPage(4)->segments[1].match==0&&hits.onPage(4)->segments[2].match==1,"paint groups do not match logical hits");
    check(hits.next(-1)==2&&hits.choose(hits.next(1))->page==4&&hits.choose(2)->page==0&&hits.next(1)==0,"next/previous wrap");
    hits.clear();check(!hits.choose(0)&&!hits.onPage(0)&&hits.active()<0,"cleared search retained a jump target");
    for(int p=0;p<6;++p)hits.appendPage(p,std::vector<scout::TextBox>(1024,a));
    check(hits.full()&&hits.size()==5&&hits.onPage(4)->segments.size()==904&&!hits.onPage(5),"highlight cap");
}
void lazyLinksWordLineSelectAllAndSnippets() {
    // Verify split link-only extraction followed by on-demand full-glyph extraction + word/line/all selection.
    scout::PageText text;
    text.reset(42, 0);
    scout::RenderResult linksOnly;
    linksOnly.document = 42; linksOnly.key.page = 0; linksOnly.request = text.linksRequest();
    linksOnly.kind = scout::RenderResult::Kind::Text; linksOnly.fullText = false;
    linksOnly.links = {{10, 10, 50, 30, 0, 5}};
    check(text.accept(linksOnly, true, 10), "lightweight links-only accepted");
    check(!text.ready() && text.linksReady() && text.size() == 0, "links-only did not claim full glyphs");
    check(text.linkTarget(text.linksRequest(), 0) == 5, "internal link target available without glyph extraction");

    // Pending selectAll resolves automatically once full glyphs arrive on demand.
    text.selectAll();
    scout::RenderResult full;
    full.document = 42; full.key.page = 0; full.request = text.request();
    full.kind = scout::RenderResult::Kind::Text; full.fullText = true;
    const wchar_t* sample = L"Hello world\nSecond line\n";
    float x = 10, y = 10;
    for (const wchar_t* p = sample; *p; ++p) {
        if (*p == L'\n') { full.boxes.push_back({0, 0, 0, 0, '\n', -1}); x = 10; y += 20; }
        else { full.boxes.push_back({x, y, x + 8, y + 12, static_cast<uint32_t>(*p), -1}); x += 8; }
    }
    full.links = linksOnly.links;
    check(text.accept(full, true, 10), "full glyph reply accepted after links-only");
    std::wstring copied;
    auto sink = [&](const std::wstring& s) { copied = s; };
    check(text.copyTo(sink) > 0 && copied == L"Hello world\nSecond line", "deferred Ctrl+A selected full page text");

    // Double-click word selection
    text.selectWord(65, 14); // inside "world"
    copied.clear();
    check(text.copyTo(sink) == 5 && copied == L"world", "double-click word selection");

    // Triple-click line selection
    text.selectLine(20, 34); // inside "Second line"
    copied.clear();
    check(text.copyTo(sink) == 11 && copied == L"Second line", "triple-click line selection");

    // Coordinate rotation round-trip across 0/90/180/270
    const scout::TextBox raw{45, 70, 145, 90, 'X', -1};
    for (int rot : {0, 90, 180, 270}) {
        const auto rb = scout::rotateTextBox(raw, 612, 792, rot);
        const double rcx = (rb.x0 + rb.x1) * 0.5, rcy = (rb.y0 + rb.y1) * 0.5;
        const auto [ux, uy] = scout::unrotatePoint(rcx, rcy, 612, 792, rot);
        check(std::abs(ux - 95.0) < 0.01 && std::abs(uy - 80.0) < 0.01, "rotation coordinate round-trip");
    }

    // Search snippets
    scout::SearchMatches matches;
    matches.appendPage(2, {{0,0,5,5,0,0}, {10,0,15,5,0,1}}, {L"XsfPDF / Page 3", L"Page 3 of 12"});
    check(matches.size() == 2 && matches.snippet(0) == L"XsfPDF / Page 3" && matches.snippet(1) == L"Page 3 of 12", "find result snippets");
}
}
int main() {
    try {selectionLifetime();groupedFind();lazyLinksWordLineSelectAllAndSnippets();std::cout<<"Reader checks passed: selection lifetime, clipboard sink, permissions, per-page groups, wrapping, caps, lazy links, word/line/all selection, rotation coords, snippets.\n";}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
