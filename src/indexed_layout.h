#pragma once
#include "layout.h"
#include <map>

namespace scout {
// Geometry changes update one row and a Fenwick tree. Zoom only changes the
// mapping from normalized row units to pixels (unless grid column count changes).
class IndexedLayout {
public:
    double width=0,height=0;
    int columns=1;
    void reset(const std::vector<PageSize>& sizes={}) {
        sizes_=sizes;widths_.clear();for(auto s:sizes_)++widths_[s.width];
        indexedColumns_=0;rows_.clear();tree_.clear();
    }
    void update(int page,PageSize size) {
        if(page<0||page>=static_cast<int>(sizes_.size()))return;
        auto it=widths_.find(sizes_[page].width);
        if(it!=widths_.end()&&--it->second<=0)widths_.erase(it);
        ++widths_[size.width];sizes_[page]=size;
        if(indexedColumns_)updateRow(page/indexedColumns_);
    }
    void build(const std::vector<PageSize>&,ViewMode mode,int current,double vw,double vh,double scale,double dpi,bool coverPage=false) {
        mode_=mode;current_=current;vw_=vw;vh_=vh;scale_=scale;gap_=20*dpi;label_=24*dpi;
        width=vw;height=vh;columns=1;
        if(sizes_.empty())return;
        if(mode==ViewMode::Single||mode==ViewMode::TwoUp) {
            std::vector<PageSize> selected;
            const auto [first,last]=mode==ViewMode::TwoUp
                ? twoUpSpread(current,static_cast<int>(sizes_.size()),coverPage)
                : std::pair<int,int>{std::clamp(current,0,static_cast<int>(sizes_.size())-1),
                                     std::min(std::clamp(current,0,static_cast<int>(sizes_.size())-1)+1,static_cast<int>(sizes_.size()))};
            first_=first;
            for(int p=first_;p<last;++p)selected.push_back(sizes_[p]);
            small_.build(selected,mode==ViewMode::TwoUp&&selected.size()==2?ViewMode::TwoUp:ViewMode::Single,0,vw,vh,scale,dpi,false);
            for(auto& p:small_.pages)p.page+=first_;
            width=small_.width;height=small_.height;columns=small_.columns;return;
        }
        cell_=std::clamp(180*scale/(96.0/72.0),92*dpi,440*dpi);
        columns=mode==ViewMode::Grid?std::max(1,static_cast<int>((vw-gap_)/(cell_+gap_))):1;
        if(indexedColumns_!=columns||indexedMode_!=mode) {
            indexedColumns_=columns;indexedMode_=mode;
            rows_.assign((sizes_.size()+columns-1)/columns,0);tree_.assign(rows_.size()+1,0);
            for(int row=0;row<static_cast<int>(rows_.size());++row)updateRow(row);
            ++fullBuilds;
        }
        const double unit=mode==ViewMode::Grid?cell_:scale_;
        const double spacer=gap_+(mode==ViewMode::Grid?label_:0);
        height=std::max(vh,gap_+sum(rows_.size())*unit+rows_.size()*spacer);
        width=mode==ViewMode::Grid?std::max(vw,columns*(cell_+gap_)+gap_):
            std::max(vw,static_cast<double>(widths_.rbegin()->first)*scale+gap_*2);
    }
    const PageRect* find(int page) const {
        if(page<0||page>=static_cast<int>(sizes_.size()))return nullptr;
        if(mode_==ViewMode::Single||mode_==ViewMode::TwoUp)return small_.find(page);
        cached_=rect(page);return &cached_;
    }
    std::vector<PageRect> visible(double x,double y,double w,double h,double margin=0) const {
        if(mode_==ViewMode::Single||mode_==ViewMode::TwoUp)return small_.visible(x,y,w,h,margin);
        std::vector<PageRect> result;if(rows_.empty())return result;
        size_t lo=0,hi=rows_.size();
        while(lo<hi){const size_t mid=(lo+hi)/2;if(rowTop(mid)<=y-margin)lo=mid+1;else hi=mid;}
        size_t row=lo?lo-1:0;
        for(;row<rows_.size()&&rowTop(row)<=y+h+margin;++row)
            for(int p=static_cast<int>(row)*columns;p<std::min(static_cast<int>((row+1)*columns),static_cast<int>(sizes_.size()));++p) {
                auto r=rect(p);if(r.bottom()>=y-margin&&r.right()>=x-margin&&r.x<=x+w+margin)result.push_back(r);
            }
        return result;
    }
    uint64_t fullBuilds=0,pointUpdates=0;
private:
    double sum(size_t count) const {double s=0;for(size_t i=count;i;i-=i&(~i+1))s+=tree_[i];return s;}
    void updateRow(int row) {
        double value=0;
        for(int p=row*indexedColumns_;p<std::min((row+1)*indexedColumns_,static_cast<int>(sizes_.size()));++p)
            value=std::max(value,indexedMode_==ViewMode::Grid?std::min(1.42,static_cast<double>(sizes_[p].height)/sizes_[p].width):sizes_[p].height);
        const double delta=value-rows_[row];rows_[row]=value;
        for(size_t i=row+1;i<tree_.size();i+=i&(~i+1))tree_[i]+=delta;
        ++pointUpdates;
    }
    double rowTop(size_t row) const {
        return gap_+sum(row)*(mode_==ViewMode::Grid?cell_:scale_)+row*(gap_+(mode_==ViewMode::Grid?label_:0));
    }
    PageRect rect(int p) const {
        const auto size=sizes_[p];
        if(mode_==ViewMode::Scroll){const double w=size.width*scale_;return {p,(width-w)/2,rowTop(p),w,size.height*scale_};}
        const double s=std::min(cell_/size.width,cell_*1.42/size.height);
        const double w=size.width*s,h=size.height*s;
        const double left=(width-(columns*(cell_+gap_)+gap_))/2+gap_;
        return {p,left+(p%columns)*(cell_+gap_)+(cell_-w)/2,rowTop(p/columns),w,h};
    }
    std::vector<PageSize> sizes_;
    std::map<float,int> widths_;
    std::vector<double> rows_,tree_;
    ViewMode mode_=ViewMode::Single,indexedMode_=ViewMode::Single;
    int indexedColumns_=0,current_=0,first_=0;
    double vw_=1,vh_=1,scale_=1,gap_=20,label_=24,cell_=180;
    Layout small_;
    mutable PageRect cached_;
};
}
