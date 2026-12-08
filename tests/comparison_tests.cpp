#include "../src/comparison.h"
#include <iostream>
#include <stdexcept>

using namespace scout;
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
void near(double actual,double expected,const char* why){require(std::abs(actual-expected)<1e-8,why);}

int main() {
    CompareWipe wipe;
    for(double dpi:{1.,1.25,1.5,2.}) {
        const double w=791/dpi;
        wipe.set(0);near(wipe.cut(w,dpi),0,"left endpoint must show all After");
        wipe.set(1);near(wipe.cut(w,dpi),w,"right endpoint must show all Before");
        wipe.set(0.5);near(wipe.cut(w,dpi)*dpi,396,"cut must land on a physical-pixel edge");
        near(wipe.cut(0,dpi),0,"collapsed pane has no clip");
    }
    // A wide, off-center grab (mouse, pen or touch) does not jump the line.
    require(wipe.begin(11,220,400,1),"first contact should capture");
    require(!wipe.begin(12,219,400,1),"second contact stole the divider");
    wipe.move(12,0,400);wipe.finish(12);near(wipe.fraction(),0.5,"unrelated contact moved the divider");
    wipe.move(11,180,400);near(wipe.fraction(),0.4,"drag lost its grab offset");
    wipe.move(11,400,400);near(wipe.fraction(),1,"right endpoint unreachable with off-center grip");
    wipe.cancel();near(wipe.fraction(),0.5,"capture loss must roll back this drag");
    wipe.move(11,0,400);near(wipe.fraction(),0.5,"late move after cancellation");
    require(wipe.begin(12,180,400,1),"divider not reusable after cancellation");
    wipe.move(12,0,400);wipe.finish(12);wipe.cancel();near(wipe.fraction(),0,"release must commit the left endpoint");
    wipe.nudge(-1,false);near(wipe.fraction(),0,"key step exceeded endpoint");
    wipe.nudge(1,false);wipe.nudge(-1,true);near(wipe.cut(800,1),32,"keyboard steps / resize changed relative reveal");

    CompareLink link;link.pairOffset=5;
    require(link.pairedPage(1,12)==6,"forward pairing did not preserve offset");
    link.input(ComparePane::After,true);
    require(link.pairedPage(10,3)==2,"reverse pairing did not clamp at end");
    link.input(ComparePane::Before,false);
    require(link.viewSource==ComparePane::Before&&link.pageSource==ComparePane::After,"zoom on clamped pane changed pair authority");
    require(link.pairedPage(1,3)==0,"reverse pairing did not clamp at start");
    link.pairOffset=-3;link.input(ComparePane::Before,true);
    require(link.pairedPage(1,3)==0&&link.pairedPage(5,3)==2,"negative offset was overwritten by clamping");
    near(linkedScroll(75,100,420),315,"unequal panes did not track relative position");
    near(linkedScroll(315,420,100),75,"reverse scroll did not use active pane");
    near(linkedScroll(0,0,100),0,"fit page has no scroll range");
    near(linkedScroll(85,100,0),0,"target with no overflow should not move");
    near(linkedScroll(-10,100,100),0,"negative input exceeded bounds");
    near(linkedScroll(120,100,200),200,"overflow input exceeded bounds");
    std::cout<<"Comparison input, clipping, pairing and normalized scroll checks passed.\n";
}
