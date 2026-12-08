#include "../src/layout.h"
#include "../src/indexed_layout.h"
#include <iostream>
#include <stdexcept>
using namespace scout;
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
int main() {
    std::vector<PageSize> sizes{{612,792,true}, {792,612,true}, {300,1000,true}, {1000,300,true}, {612,792,true}};
    Layout layout;
    layout.build(sizes, ViewMode::Single, 2, 1000, 800, 1, 1);
    require(layout.pages.size() == 1 && layout.pages[0].page == 2, "single page selection");
    require(layout.height == 1040, "single page overflow");
    layout.build(sizes, ViewMode::TwoUp, 3, 1000, 800, 1, 1);
    require(layout.pages.size() == 2 && layout.pages[0].page == 2, "two-up pair");
    require(layout.visible(0, 0, 1500, 1200).size() == 2, "mixed-height two-up visibility");
    layout.build(sizes, ViewMode::TwoUp, 4, 1000, 800, 1, 1);
    require(layout.pages.size() == 1 && layout.pages[0].page == 4, "odd final spread");
    layout.build(sizes, ViewMode::Scroll, 0, 1000, 800, 1, 1);
    require(layout.pages.size() == sizes.size(), "continuous count");
    for (size_t i = 1; i < layout.pages.size(); ++i)
        require(layout.pages[i].y >= layout.pages[i-1].bottom() + 19, "continuous no overlap");
    const auto third = *layout.find(2);
    auto visible = layout.visible(0, third.y + 300, 1000, 100);
    require(visible.size() == 1 && visible[0].page == 2, "partially visible tall page");
    layout.build(sizes, ViewMode::Grid, 0, 1000, 800, 1.3333333, 1);
    require(layout.columns >= 3, "grid columns");
    require(layout.visible(0, 0, 1000, 800).size() == 5, "grid mixed-size visibility");
    require(layout.pages[1].x > layout.pages[0].right(), "grid non-overlap");
    for (double dpi : {1.0, 1.5, 2.0}) {
        sizes.assign(10, {800, 450, true});
        layout.build(sizes, ViewMode::Grid, 0, 1000*dpi, 200*dpi, (96.0/72.0)*dpi, dpi);
        require(layout.columns == 4, "landscape grid column count");
        const double thumbnailHeight = 180*dpi*450/800;
        const double rowStep = thumbnailHeight + 44*dpi;
        require(std::abs(layout.pages[4].y - layout.pages[0].bottom() - 44*dpi) < 0.001,
                "landscape rows reserve only caption and gutter");
        require(std::abs(layout.pages[8].y - 20*dpi - 2*rowStep) < 0.001, "partial final row position");
        require(std::abs(layout.height - 20*dpi - 3*rowStep) < 0.001, "landscape scroll extent");
        for (const auto& page : layout.pages)
            require(std::abs(page.width/page.height - 800.0/450) < 0.001, "landscape aspect ratio preserved");
    }
    sizes = {{612,792,true}, {800,450,true}, {800,450,true}, {800,450,true},
             {800,450,true}, {800,450,true}, {800,450,true}, {800,450,true},
             {300,1600,true}, {800,450,true}, {800,450,true}, {800,450,true}};
    layout.build(sizes, ViewMode::Grid, 0, 1000, 100, 96.0/72.0, 1);
    require(std::abs(layout.pages[4].y - layout.pages[0].bottom() - 44) < 0.001,
            "mixed row follows its tallest thumbnail");
    require(std::abs(layout.pages[8].y - layout.pages[4].bottom() - 44) < 0.001,
            "landscape row below portrait row stays compact");
    require(layout.pages[8].height <= 180*1.42 + 0.001, "very tall thumbnail remains bounded");
    require(std::abs(layout.pages[8].width/layout.pages[8].height - 300.0/1600) < 0.001,
            "tall-page aspect ratio preserved");
    for (double y = 0; y < layout.height + 100; y += 17) {
        auto actual = layout.visible(0, y, 1000, 80);
        std::vector<int> expected;
        for (const auto& page : layout.pages)
            if (page.bottom() >= y && page.y <= y+80) expected.push_back(page.page);
        require(actual.size() == expected.size(), "variable-height row visibility count");
        for (size_t i=0; i<actual.size(); ++i)
            require(actual[i].page == expected[i], "variable-height row visibility order");
    }
    sizes.assign(200000, {612, 792, false});
    layout.build(sizes, ViewMode::Scroll, 199999, 1000, 800, 1.333, 1);
    const auto last = *layout.find(199999);
    visible = layout.visible(0, last.y, 1000, 800);
    require(visible.size() == 1 && visible[0].page == 199999, "large document virtualized selection");
    layout.build({}, ViewMode::Scroll, 0, 1000, 800, 1, 1);
    require(layout.visible(0,0,1000,800).empty(), "empty document");
    IndexedLayout indexed;
    sizes={{612,792,true},{800,450,true},{300,1600,true},{800,450,true},{612,792,true},{800,450,true}};
    indexed.reset(sizes);
    for(auto mode:{ViewMode::Single,ViewMode::TwoUp,ViewMode::Scroll,ViewMode::Grid})
        for(double scale:{0.5,1.333,2.1,10.0}) {
            layout.build(sizes,mode,2,900,700,scale,1.5);
            indexed.build(sizes,mode,2,900,700,scale,1.5);
            require(std::abs(layout.height-indexed.height)<0.001&&std::abs(layout.width-indexed.width)<0.001,"indexed layout extents match reference");
            for(double y=0;y<layout.height;y+=67) {
                auto a=layout.visible(0,y,900,700),b=indexed.visible(0,y,900,700);
                require(a.size()==b.size(),"indexed visibility count");
                for(size_t i=0;i<a.size();++i)require(a[i].page==b[i].page&&std::abs(a[i].y-b[i].y)<0.001,"indexed visible geometry");
            }
        }
    indexed.build(sizes,ViewMode::Scroll,0,900,700,1,1);
    auto builds=indexed.fullBuilds;
    for(int i=0;i<100;++i) {
        sizes[1].height=400+static_cast<float>(i);indexed.update(1,sizes[1]);
        indexed.build(sizes,ViewMode::Scroll,0,900,700,1+i/100.0,1);
    }
    require(indexed.fullBuilds==builds,"continuous zoom and geometry updates do not rebuild all pages");

    // v2.4.0: two-up cover-page toggle (page 1 solo, then 2-3, 4-5, ...)
    sizes={{612,792,true},{612,792,true},{612,792,true},{612,792,true},{612,792,true}};
    layout.build(sizes, ViewMode::TwoUp, 0, 1000, 800, 1, 1, true);
    require(layout.pages.size()==1 && layout.pages[0].page==0, "cover page shows page 1 solo");
    layout.build(sizes, ViewMode::TwoUp, 1, 1000, 800, 1, 1, true);
    require(layout.pages.size()==2 && layout.pages[0].page==1 && layout.pages[1].page==2, "cover page pairs 2-3");
    layout.build(sizes, ViewMode::TwoUp, 2, 1000, 800, 1, 1, true);
    require(layout.pages.size()==2 && layout.pages[0].page==1 && layout.pages[1].page==2, "cover page page 3 stays in 2-3");
    layout.build(sizes, ViewMode::TwoUp, 3, 1000, 800, 1, 1, true);
    require(layout.pages.size()==2 && layout.pages[0].page==3 && layout.pages[1].page==4, "cover page pairs 4-5");
    indexed.reset(sizes);
    for (int cur = 0; cur < 5; ++cur) {
        layout.build(sizes, ViewMode::TwoUp, cur, 1000, 800, 1, 1, true);
        indexed.build(sizes, ViewMode::TwoUp, cur, 1000, 800, 1, 1, true);
        auto a = layout.visible(0, 0, 2000, 1000), b = indexed.visible(0, 0, 2000, 1000);
        require(a.size()==b.size() && std::abs(layout.width-indexed.width)<0.001, "indexed two-up cover matches reference");
        for (size_t i=0; i<a.size(); ++i) require(a[i].page==b[i].page, "indexed two-up cover page index");
    }

    // v2.4.0: rotation size + coordinate transforms
    const PageSize portrait{612, 792, true};
    require(rotatedSize(portrait, 90).width == 792 && rotatedSize(portrait, 90).height == 612, "90-deg size swap");
    require(rotatedSize(portrait, 180).width == 612 && rotatedSize(portrait, 180).height == 792, "180-deg size");
    require(rotatedSize(portrait, -90).width == 792 && rotatedSize(portrait, -90).height == 612, "-90-deg normalize");
    std::cout << "Layout tests passed (compact landscape/mixed rows, DPI, visibility, 200000 pages, cover-page two-up, rotation).\n";
}
