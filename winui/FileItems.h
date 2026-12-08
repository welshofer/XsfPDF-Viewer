#pragma once
#include "pch.h"
namespace xsf {
using Value = winrt::Windows::Foundation::IInspectable;
using Files = std::shared_ptr<const std::vector<scout::FileEntry>>;
using Iterator = winrt::Windows::Foundation::Collections::IIterator<Value>;
struct FileIterator : winrt::implements<FileIterator, Iterator> {
    explicit FileIterator(Files files) : files_(std::move(files)) {}
    Value Current() const {
        if (!HasCurrent()) throw winrt::hresult_out_of_bounds();
        return winrt::box_value((*files_)[position_].name);
    }
    bool HasCurrent() const { return position_ < files_->size(); }
    bool MoveNext() { if (HasCurrent()) ++position_; return HasCurrent(); }
    uint32_t GetMany(winrt::array_view<Value> values) {
        uint32_t n=0;
        while(n<values.size() && HasCurrent()) { values[n++]=Current(); MoveNext(); }
        return n;
    }
private:
    Files files_;
    size_t position_=0;
};
struct FileItems : winrt::implements<FileItems,
    winrt::Windows::Foundation::Collections::IVectorView<Value>,
    winrt::Windows::Foundation::Collections::IIterable<Value>> {
    explicit FileItems(Files files) : files_(std::move(files)) {}
    Value GetAt(uint32_t index) const {
        if(index>=files_->size())throw winrt::hresult_out_of_bounds();
        return winrt::box_value((*files_)[index].name);
    }
    uint32_t Size() const { return static_cast<uint32_t>(files_->size()); }
    bool IndexOf(Value const& value,uint32_t& index) const {
        const auto name=winrt::unbox_value<winrt::hstring>(value);
        for(uint32_t i=0;i<Size();++i) if((*files_)[i].name==name) { index=i;return true; }
        index=0;return false;
    }
    uint32_t GetMany(uint32_t start,winrt::array_view<Value> values) const {
        if(start>Size())throw winrt::hresult_out_of_bounds();
        const uint32_t n=std::min(Size()-start,static_cast<uint32_t>(values.size()));
        for(uint32_t i=0;i<n;++i)values[i]=GetAt(start+i);
        return n;
    }
    Iterator First() const { return winrt::make<FileIterator>(files_); }
private:
    Files files_;
};
}
