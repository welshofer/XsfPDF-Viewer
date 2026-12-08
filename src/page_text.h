#pragma once
#include "render_types.h"
#include <cwctype>
#include <optional>
#include <span>

namespace scout {
// A selection (including a drag awaiting extraction) belongs to one text request,
// not merely to a page number. Trimming and returning to the same page starts a new request.
class PageText {
public:
    void reset(uint64_t document=0,int page=-1) {
        ++request_;++linksRequest_;document_=document;page_=page;
        ready_=linksReady_=allowed_=false;
        glyphs_.clear();links_.clear();externalLinks_.clear();annotations_.clear();message_.clear();clearSelection();
    }
    void clearSelection() {
        first_=last_=-1;pendingMode_=PendingMode::None;pendingStart_.reset();pendingEnd_.reset();
    }
    bool accept(RenderResult& result,bool documentAllowsCopy,int pageCount) {
        if(page_<0||page_>=pageCount||result.document!=document_||result.key.page!=page_)return false;
        if(!result.fullText) {
            if(linksReady_||result.request!=linksRequest_)return false;
            linksReady_=true;
            links_=std::move(result.links);
            std::erase_if(links_,[pageCount](const auto& link){return link.target<0||link.target>=pageCount;});
            externalLinks_=std::move(result.externalLinks);
            annotations_=std::move(result.annotations);
            return true;
        }
        if(ready_||result.request!=request_)return false;
        ready_=true;linksReady_=true;allowed_=documentAllowsCopy&&result.copyAllowed;
        if(allowed_)glyphs_=std::move(result.boxes);
        links_=std::move(result.links);
        std::erase_if(links_,[pageCount](const auto& link){return link.target<0||link.target>=pageCount;});
        externalLinks_=std::move(result.externalLinks);
        annotations_=std::move(result.annotations);
        message_=std::move(result.message);
        if(!allowed_)message_=L"This PDF does not permit text copying.";
        if(allowed_) {
            if(pendingMode_==PendingMode::Drag&&pendingStart_) {
                first_=nearest(*pendingStart_);last_=nearest(pendingEnd_.value_or(*pendingStart_));
            } else if(pendingMode_==PendingMode::Word&&pendingStart_) {
                applyWord(*pendingStart_);
            } else if(pendingMode_==PendingMode::Line&&pendingStart_) {
                applyLine(*pendingStart_);
            } else if(pendingMode_==PendingMode::All) {
                applyAll();
            }
        }
        pendingMode_=PendingMode::None;pendingStart_.reset();pendingEnd_.reset();
        return true;
    }
    void select(double px,double py,bool start) {
        if(start)clearSelection();
        if(page_<0)return;
        const Point point{px,py};
        if(!ready_) {
            if(start){pendingMode_=PendingMode::Drag;pendingStart_=point;}
            if(pendingMode_==PendingMode::Drag&&pendingStart_)pendingEnd_=point;
        }else if(allowed_&&(start||first_>=0)) {
            last_=nearest(point);if(start)first_=last_;
        }
    }
    void selectWord(double px,double py) {
        clearSelection();
        if(page_<0)return;
        const Point point{px,py};
        if(!ready_){pendingMode_=PendingMode::Word;pendingStart_=point;return;}
        if(allowed_)applyWord(point);
    }
    void selectLine(double px,double py) {
        clearSelection();
        if(page_<0)return;
        const Point point{px,py};
        if(!ready_){pendingMode_=PendingMode::Line;pendingStart_=point;return;}
        if(allowed_)applyLine(point);
    }
    void selectAll() {
        clearSelection();
        if(page_<0)return;
        if(!ready_){pendingMode_=PendingMode::All;return;}
        if(allowed_)applyAll();
    }
    std::span<const TextBox> selection() const {
        const auto [lo,hi]=std::minmax(first_,last_);
        if(!ready_||!allowed_||lo<0||static_cast<size_t>(hi)>=glyphs_.size())return {};
        return std::span(glyphs_).subspan(lo,hi-lo+1);
    }
    template<class Writer> size_t copyTo(Writer&& write) const {
        auto value=characters(selection());
        if(!value.empty())write(value);
        return value.size();
    }
    std::wstring pageString() const {return characters(glyphs_);}
    uint64_t request() const {return request_;}
    uint64_t linksRequest() const {return linksRequest_;}
    int page() const {return page_;}
    bool ready() const {return ready_;}
    bool linksReady() const {return linksReady_;}
    size_t size() const {return glyphs_.size();}
    const std::wstring& message() const {return message_;}
    const std::vector<TextBox>& links() const {return links_;}
    const std::vector<ExternalLink>& externalLinks() const {return externalLinks_;}
    const std::vector<PageAnnotation>& annotations() const {return annotations_;}
    bool hitGlyph(double px,double py) const {
        if(!ready_||!allowed_||glyphs_.empty())return false;
        double d=1e30;
        const int idx=nearest({px,py},&d);
        return idx>=0&&d<=16.0;
    }
    int linkTarget(uint64_t request,size_t index) const {
        const bool valid=(ready_&&request==request_)||(linksReady_&&request==linksRequest_);
        return valid&&index<links_.size()?links_[index].target:-1;
    }
private:
    enum class PendingMode { None, Drag, Word, Line, All };
    using Point=std::pair<double,double>;
    static bool isWordChar(uint32_t c) {
        if(c=='\n'||c=='\r'||c=='\t'||c==' ')return false;
        if(c=='_'||c=='\''||c==0x2019)return true;
        if(c<=0xFFFF)return std::iswalnum(static_cast<wint_t>(c))!=0;
        return true;
    }
    int nearest(Point point,double* outDistSq=nullptr) const {
        const auto [px,py]=point;
        double best=1e30;int index=-1;
        for(int i=0;i<static_cast<int>(glyphs_.size());++i) {
            const auto& b=glyphs_[i];if(b.character=='\n')continue;
            const double dx=std::max({b.x0-px,px-b.x1,0.0}),dy=std::max({b.y0-py,py-b.y1,0.0});
            const double distance=dx*dx+dy*dy;if(distance<best){best=distance;index=i;}
        }
        if(outDistSq)*outDistSq=best;
        return index;
    }
    void applyWord(Point point) {
        double distSq=1e30;
        const int idx=nearest(point,&distSq);
        if(idx<0||distSq>36.0*36.0)return;
        const bool word=isWordChar(glyphs_[idx].character);
        int lo=idx,hi=idx;
        while(lo>0&&glyphs_[lo-1].character!='\n'&&isWordChar(glyphs_[lo-1].character)==word)--lo;
        while(hi+1<static_cast<int>(glyphs_.size())&&glyphs_[hi+1].character!='\n'&&isWordChar(glyphs_[hi+1].character)==word)++hi;
        first_=lo;last_=hi;
    }
    void applyLine(Point point) {
        double distSq=1e30;
        const int idx=nearest(point,&distSq);
        if(idx<0||distSq>36.0*36.0)return;
        int lo=idx,hi=idx;
        while(lo>0&&glyphs_[lo-1].character!='\n')--lo;
        while(hi+1<static_cast<int>(glyphs_.size())&&glyphs_[hi+1].character!='\n')++hi;
        first_=lo;last_=hi;
    }
    void applyAll() {
        if(glyphs_.empty())return;
        int lo=0,hi=static_cast<int>(glyphs_.size())-1;
        while(hi>lo&&glyphs_[hi].character=='\n')--hi;
        if(glyphs_[hi].character!='\n'){first_=lo;last_=hi;}
    }
    static std::wstring characters(std::span<const TextBox> glyphs) {
        std::wstring out;out.reserve(glyphs.size());
        for(auto& glyph:glyphs) {
            uint32_t c=glyph.character;
            if(!c||c>0x10ffff||(c>=0xd800&&c<=0xdfff))c=0xfffd;
            if(c<=0xffff)out+=static_cast<wchar_t>(c);
            else {c-=0x10000;out+=static_cast<wchar_t>(0xd800+(c>>10));out+=static_cast<wchar_t>(0xdc00+(c&1023));}
        }
        return out;
    }
    uint64_t document_=0,request_=0,linksRequest_=0;
    int page_=-1,first_=-1,last_=-1;
    bool ready_=false,linksReady_=false,allowed_=false;
    PendingMode pendingMode_=PendingMode::None;
    std::optional<Point> pendingStart_,pendingEnd_;
    std::vector<TextBox> glyphs_,links_;
    std::vector<ExternalLink> externalLinks_;
    std::vector<PageAnnotation> annotations_;
    std::wstring message_;
};
}
