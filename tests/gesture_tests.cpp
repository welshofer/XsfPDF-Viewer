#include "../src/gestures.h"
#include <iostream>
#include <stdexcept>
using namespace scout;
void check(bool ok,const char* message) { if(!ok)throw std::runtime_error(message); }
int main() {
    auto swipe=[](ViewMode m,double x,double y,bool overflowX=false,bool overflowY=false,bool pinch=false,double vx=0,double vy=0) {
        return swipePageDirection(m,x,y,vx,vy,overflowX,overflowY,pinch);
    };
    check(swipe(ViewMode::Single,-100,5)==1,"left goes forward");
    check(swipe(ViewMode::Single,100,5)==-1,"right goes back");
    check(swipe(ViewMode::Single,3,-100)==1,"up turns a fitted page");
    check(swipe(ViewMode::TwoUp,3,100)==-1,"down turns a fitted spread");
    check(swipe(ViewMode::Scroll,0,-200,false,true)==0,"continuous vertical movement scrolls");
    check(swipe(ViewMode::Grid,0,-200,false,true)==0,"grid vertical movement scrolls");
    check(swipe(ViewMode::Scroll,-100,0,false,true)==1,"horizontal swipe navigates continuous mode");
    check(swipe(ViewMode::Single,-100,0,true,false)==0,"zoomed horizontal content pans");
    check(swipe(ViewMode::Single,0,-100,false,true)==0,"zoomed vertical content pans");
    check(swipe(ViewMode::Single,-200,0,false,false,true)==0,"pinch never changes page");
    check(swipe(ViewMode::Single,0,-200,false,false,true)==0,"translated pinch never changes page");
    check(swipe(ViewMode::Single,-50,-50)==0,"diagonal movement is not a page turn");
    check(swipe(ViewMode::Single,-23,0,false,false,false,-2)==0,"short jitter is ignored");
    check(swipe(ViewMode::Single,-25,0,false,false,false,-0.7)==1,"deliberate quick flick works");
    check(swipe(ViewMode::Single,-25,0,false,false,false,0.7)==0,"reversed flick is ignored");
    check(swipe(ViewMode::Single,0,-63)==0,"distance below threshold is ignored");
    check(swipe(ViewMode::Single,0,-64)==1,"distance threshold is inclusive");
    std::cout<<"Gesture tests passed: direction, thresholds, zoom/pan, pinch exclusion, and all view modes.\n";
}
