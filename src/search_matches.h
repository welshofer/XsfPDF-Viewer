#pragma once
#include "render_types.h"
#include <unordered_map>

namespace scout {
// One bounded result set serves navigation, the jump list and page-local painting.
class SearchMatches {
public:
    static constexpr size_t SegmentLimit=5000;
    struct Segment {TextBox box;int match;};
    struct Group {int page,first,count;std::vector<Segment> segments;};
    struct Hit {int page;TextBox first;std::wstring snippet;};
    void clear(){groups_.clear();byPage_.clear();hits_.clear();segments_=0;active_=-1;}
    void appendPage(int page,const std::vector<TextBox>& boxes,const std::vector<std::wstring>& snippets={}) {
        if(boxes.empty()||full()||byPage_.contains(page))return;
        byPage_.emplace(page,groups_.size());
        auto& group=groups_.emplace_back(Group{page,static_cast<int>(hits_.size()),0,{}});
        group.segments.reserve(std::min(SegmentLimit-segments_,boxes.size()));
        for(const auto& box:boxes) {
            if(full())break;
            if(group.segments.empty()||group.segments.back().box.target!=box.target) {
                std::wstring excerpt;
                if(box.target>=0&&static_cast<size_t>(box.target)<snippets.size())excerpt=snippets[box.target];
                else if(static_cast<size_t>(group.count)<snippets.size())excerpt=snippets[group.count];
                hits_.push_back({page,box,std::move(excerpt)});++group.count;
            }
            group.segments.push_back({box,static_cast<int>(hits_.size())-1});++segments_;
        }
    }
    bool full() const {return segments_==SegmentLimit;}
    int size() const {return static_cast<int>(hits_.size());}
    int active() const {return active_;}
    const std::wstring& snippet(int index) const {
        static const std::wstring empty;
        return index>=0&&index<size()?hits_[index].snippet:empty;
    }
    int next(int direction) const {
        if(hits_.empty())return -1;
        if(active_<0)return direction<0?size()-1:0;
        return (active_+(direction<0?-1:1)+size())%size();
    }
    const Hit* choose(int index) {
        if(index<0||index>=size())return nullptr;
        active_=index;return &hits_[index];
    }
    const Group* onPage(int page) const {
        const auto it=byPage_.find(page);return it==byPage_.end()?nullptr:&groups_[it->second];
    }
    const std::vector<Group>& groups() const {return groups_;}
private:
    std::unordered_map<int,size_t> byPage_;
    std::vector<Group> groups_;
    std::vector<Hit> hits_;
    size_t segments_=0;
    int active_=-1;
};
}
