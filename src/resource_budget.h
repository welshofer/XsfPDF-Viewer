#pragma once
#include "render_types.h"
#include <stdexcept>
namespace scout {
class ResourceBudget {
public:
    ResourceBudget() {
        mutex_=CreateMutexW(nullptr,FALSE,L"Local\\XsfPDF.CacheBudget.v1");
        mapping_=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(DWORD)*64,L"Local\\XsfPDF.CacheBudgetSlots.v1");
        slots_=mapping_?static_cast<DWORD*>(MapViewOfFile(mapping_,FILE_MAP_ALL_ACCESS,0,0,0)):nullptr;
        if(!mutex_||!slots_)throw std::runtime_error("Could not coordinate viewer cache budgets.");
    }
    ~ResourceBudget() {
        if(WaitForSingleObject(mutex_,100)==WAIT_OBJECT_0){for(int i=0;i<64;++i)if(slots_[i]==GetCurrentProcessId())slots_[i]=0;ReleaseMutex(mutex_);}
        UnmapViewOfFile(slots_);CloseHandle(mapping_);CloseHandle(mutex_);
    }
    size_t pixelBytes() {
        DWORD wait=WaitForSingleObject(mutex_,0);
        if(wait!=WAIT_OBJECT_0&&wait!=WAIT_ABANDONED)return last_;
        int free=-1,count=0;bool registered=false;
        for(int i=0;i<64;++i) {
            if(slots_[i]) {
                HANDLE p=OpenProcess(SYNCHRONIZE,FALSE,slots_[i]);
                if(p){if(WaitForSingleObject(p,0)==WAIT_OBJECT_0)slots_[i]=0;CloseHandle(p);}
                else if(GetLastError()==ERROR_INVALID_PARAMETER)slots_[i]=0;
            }
            if(slots_[i]){++count;registered|=slots_[i]==GetCurrentProcessId();}
            else if(free<0)free=i;
        }
        if(!registered&&free>=0){slots_[free]=GetCurrentProcessId();++count;}
        ReleaseMutex(mutex_);
        last_=std::clamp<size_t>(64*MiB/std::max(1,count),8*MiB,PixelCacheLimit);return last_;
    }
private:
    HANDLE mutex_=nullptr,mapping_=nullptr;DWORD* slots_=nullptr;size_t last_=PixelCacheLimit;
};
}
