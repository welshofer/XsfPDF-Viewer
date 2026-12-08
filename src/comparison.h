#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

namespace scout {
enum class ComparePane { Before, After };

struct CompareLink {
    ComparePane viewSource=ComparePane::Before, pageSource=ComparePane::Before;
    int pairOffset=0;
    void input(ComparePane pane,bool navigated) {
        viewSource=pane;
        // Zooming a clamped follower must not turn a page on the other side.
        if(navigated)pageSource=pane;
    }
    int pairedPage(int source,int targetCount) const {
        return std::clamp(source+(pageSource==ComparePane::Before?pairOffset:-pairOffset),0,targetCount-1);
    }
};

inline double linkedScroll(double sourceOffset,double sourceRange,double targetRange) {
    return sourceRange>0?std::clamp(sourceOffset/sourceRange,0.0,1.0)*std::max(0.0,targetRange):0;
}

class CompareWipe {
public:
    double fraction() const {return fraction_;}
    void set(double f) {fraction_=std::clamp(f,0.0,1.0);}
    void nudge(int direction,bool fine) {set(fraction_+direction*(fine?0.01:0.05));}
    double cut(double width,double dpi) const {
        if(fraction_==1)return width;
        return std::min(width,std::round(width*fraction_*dpi)/dpi);
    }
    bool dragging() const {return drag_.has_value();}
    bool owns(uint32_t id) const {return drag_&&drag_->id==id;}
    bool begin(uint32_t id,double x,double width,double dpi) {
        if(drag_||width<=0)return false;
        drag_=Drag{id,fraction_,x-cut(width,dpi)};
        return true;
    }
    void move(uint32_t id,double x,double width) {
        if(owns(id)&&width>0)set(x<=0?0:x>=width?1:(x-drag_->grab)/width);
    }
    void finish(uint32_t id) {if(owns(id))drag_.reset();}
    void cancel() {
        if(drag_){fraction_=drag_->start;drag_.reset();}
    }
private:
    struct Drag {uint32_t id;double start,grab;};
    double fraction_=0.5;
    std::optional<Drag> drag_;
};
}
