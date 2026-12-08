#include "../src/render_plan.h"
#include "../src/input_timing.h"
#include <iostream>
#include <stdexcept>
using namespace scout;
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
void coverage(const PageRenderPlan& plan,int width,int height) {
    for(int y=0;y<height;y+=37)for(int x=0;x<width;x+=31) {
        const double px=x-plan.frame.x,py=y-plan.frame.y;
        if(px<0||py<0||px>=plan.frame.width||py>=plan.frame.height)continue;
        bool covered=false;
        for(auto key:plan.tiles)
            if(px>=key.x&&px<key.x+TileSize&&py>=key.y&&py<key.y+TileSize){covered=true;break;}
        require(covered,"native-resolution plan leaves a visible pixel uncovered");
    }
}
int main() {
    InputTiming timing;
    const InputTiming::Clock::time_point t{};
    using namespace std::chrono_literals;
    timing.begin(t);timing.begin(t+2ms);
    timing.finishAttempt(t+4ms,false,true);
    require(timing.summary().count==0,"a rejected present was recorded as a submit");
    timing.finishAttempt(t+11ms,true,true);
    auto sample=timing.summary();
    require(sample.count==1&&sample.max==11&&sample.cached==1,"lost first coalesced input or busy retry delay");
    timing.begin(t);timing.finishAttempt(t+2ms,false,false);timing.finishAttempt(t+6ms,true,true);
    require(timing.summary().cached==1,"a retry hid a cache miss");
    timing.reset();timing.finishAttempt(t+30ms,true,true);
    require(!timing.summary().count,"an idle frame created an input sample");
    const PageSize size{612,792,true};
    for(double dpi:{1.0,1.5,2.0})
        for(double zoom:{1.0,1.2,2.0,16.0}) {
            const double scale=std::floor(zoom*(96.0/72.0)*dpi*1024)/1024;
            const PageRect page{0,30.5,44.25,size.width*scale,size.height*scale};
            const auto plan=planPagePixels(page,size,130.3,96.8,3840,2160);
            require(plan.scale==static_cast<int>(scale*1024),"render scale was reduced");
            require(plan.frame.x==std::round(plan.frame.x)&&plan.frame.y==std::round(plan.frame.y),"native pixel origin is fractional");
            coverage(plan,3840,2160);
        }
    const PageSize huge{14400,14400,true};
    const auto viewport=planPagePixels({0,0,0,28800,28800},huge,125.25,300.5,3840,2160);
    require(viewport.bytes>8*MiB,"test must exceed the old four-window cache allowance");
    require(viewport.scale==2048,"large viewport is rendered below its physical pixel scale");
    coverage(viewport,3840,2160);
    const auto large=planPagePixels({0,0,0,28800,28800},huge,0,0,16384,16384);
    require(large.tiles.size()>256,"large visible view was truncated by IPC batch size");
    const auto grid=planPagePixels({4,19.5,20.25,540,540*792.0/612},size,0,0,1500,1300);
    require(grid.scale>0&&!grid.tiles.empty(),"page grid depends only on low-resolution thumbnails");
    require(grid.scale/1024.0>=540.0/612,"page grid native detail is undersampled");
    const auto unknown=planPagePixels({0,0,0,500,700},{612,792,false},0,0,1000,900);
    require(unknown.tiles.empty(),"unknown page geometry must not claim native coverage");
    std::cout<<"Render-plan tests passed: physical pixel scale, integer origins, full visible coverage, large viewports and sharp page grids.\n";
}
