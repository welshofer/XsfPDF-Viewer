#pragma once
#include <windows.h>
#include <cstdint>
namespace scout {
struct FileIdentity {
    uint64_t volume=0,id=0,size=0,modified=0;
    bool operator==(const FileIdentity&) const = default;
    bool valid() const {return id!=0;}
};
inline FileIdentity identity(HANDLE h) {
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(h,&info))return {};
    return {info.dwVolumeSerialNumber,(uint64_t(info.nFileIndexHigh)<<32)|info.nFileIndexLow,
            (uint64_t(info.nFileSizeHigh)<<32)|info.nFileSizeLow,(uint64_t(info.ftLastWriteTime.dwHighDateTime)<<32)|info.ftLastWriteTime.dwLowDateTime};
}
}
