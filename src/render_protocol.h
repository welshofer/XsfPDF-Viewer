#pragma once
#include "render_types.h"
#include "tile_shm.h"
#include <cstring>
#include <stdexcept>
#include <type_traits>
namespace scout::ipc {
constexpr uint32_t Version=4,Magic=0x58534652,MaxPayload=4*1024*1024,MaxSnapshotBytes=16*1024*1024;
constexpr uint32_t FlagShmTile=1;
enum Command : uint32_t { Open=1,View,Text,Outline,Search,Trim,Budget,Prewarm,Snapshot, PrintPageInfo=0x500,PrintPageBand,PrintRelease };
struct Header { uint32_t magic=Magic,version=Version,type=0,bytes=0,pixelBytes=0,flags=0,shmSlot=0,reserved=0; uint64_t generation=0,request=0; };
inline bool readAll(HANDLE h,void* p,size_t bytes) {
    auto* out=static_cast<unsigned char*>(p);
    while(bytes) {DWORD n=0;if(!ReadFile(h,out,static_cast<DWORD>(std::min<size_t>(bytes,65536)),&n,nullptr)||!n)return false;out+=n;bytes-=n;}return true;
}
inline bool writeAll(HANDLE h,const void* p,size_t bytes) {
    auto* in=static_cast<const unsigned char*>(p);
    while(bytes) {DWORD n=0;if(!WriteFile(h,in,static_cast<DWORD>(std::min<size_t>(bytes,65536)),&n,nullptr)||!n)return false;in+=n;bytes-=n;}return true;
}
struct Buffer {
    std::vector<unsigned char> data;size_t cursor=0;
    template<class T> void put(const T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        if(data.size()+sizeof(T)>MaxPayload)throw std::runtime_error("Worker message exceeds its limit.");
        const auto* p=reinterpret_cast<const unsigned char*>(&value);data.insert(data.end(),p,p+sizeof(T));
    }
    template<class T> T get() {
        static_assert(std::is_trivially_copyable_v<T>);
        if(cursor+sizeof(T)>data.size())throw std::runtime_error("Truncated worker message.");
        T value;std::memcpy(&value,data.data()+cursor,sizeof(T));cursor+=sizeof(T);return value;
    }
    template<class C> void string(const std::basic_string<C>& s) {
        put(static_cast<uint32_t>(s.size()));
        for(C c:s)put(c);
    }
    template<class C> std::basic_string<C> string(size_t maxLen=MaxPayload) {
        auto n=get<uint32_t>();if(n>maxLen||n>(data.size()-cursor)/sizeof(C))throw std::runtime_error("Invalid string length.");
        std::basic_string<C> s(n,0);if(n)std::memcpy(s.data(),data.data()+cursor,n*sizeof(C));cursor+=n*sizeof(C);return s;
    }
    template<class T> void array(const std::vector<T>& values) {put(static_cast<uint32_t>(values.size()));for(const auto& v:values)put(v);}
    template<class T> std::vector<T> array(size_t max) {
        auto n=get<uint32_t>();if(n>max||n>(data.size()-cursor)/sizeof(T))throw std::runtime_error("Invalid array length.");
        std::vector<T> v(n);if(n)std::memcpy(v.data(),data.data()+cursor,n*sizeof(T));cursor+=n*sizeof(T);return v;
    }
    void erase() {if(!data.empty())SecureZeroMemory(data.data(),data.size());data.clear();}
};
inline bool receive(HANDLE h,Header& header,Buffer& b) {
    if(!readAll(h,&header,sizeof(header)))return false;
    const uint32_t maxPixels = header.type == static_cast<uint32_t>(RenderResult::Kind::Snapshot) ? MaxSnapshotBytes : 4*1024*1024;
    if(header.magic!=Magic||header.bytes>MaxPayload||header.pixelBytes>maxPixels)throw std::runtime_error("Invalid worker protocol header.");
    if(header.version!=Version)throw std::runtime_error("Viewer and PDF renderer versions do not match. Use the two executables from the same build.");
    b.data.resize(header.bytes);b.cursor=0;
    return readAll(h,b.data.data(),b.data.size());
}
inline bool send(HANDLE h,Header header,const Buffer& b,const std::vector<unsigned char>& pixels={}) {
    header.bytes=static_cast<uint32_t>(b.data.size());
    if(!(header.flags&FlagShmTile))header.pixelBytes=static_cast<uint32_t>(pixels.size());
    return writeAll(h,&header,sizeof(header))&&writeAll(h,b.data.data(),b.data.size())&&
           ((header.flags&FlagShmTile)||writeAll(h,pixels.data(),pixels.size()));
}
inline Buffer encode(const RenderResult& r) {
    Buffer b;b.put(r.key);b.put(r.pageCount);b.put(r.size.width);b.put(r.size.height);b.put(uint8_t(r.size.known));b.put(r.x);b.put(r.y);b.put(r.width);b.put(r.height);
    b.put(r.scale);b.put(r.milliseconds);b.put(uint8_t(r.copyAllowed));b.put(uint8_t(r.fullText));b.string(r.message);b.array(r.boxes);b.array(r.links);
    b.put(static_cast<uint32_t>(r.outline.size()));for(const auto& e:r.outline){b.string(e.title);b.put(e.page);b.put(e.depth);}
    for(auto n:{r.memory,r.peak,r.rendered,r.cancelled,r.parsedBytes,r.listHits})b.put(n);
    if(r.kind==RenderResult::Kind::Opened) {
        b.put(r.printPermission);
        b.string(r.metadata.title);b.string(r.metadata.author);b.string(r.metadata.subject);
        b.string(r.metadata.creator);b.string(r.metadata.producer);b.string(r.metadata.pdfVersion);
    }
    if(r.kind==RenderResult::Kind::Text) {
        b.put(static_cast<uint32_t>(r.externalLinks.size()));
        for(const auto& el:r.externalLinks){b.put(el.x0);b.put(el.y0);b.put(el.x1);b.put(el.y1);b.string(el.uri);}
        b.put(static_cast<uint32_t>(r.annotations.size()));
        for(const auto& an:r.annotations){b.put(an.x0);b.put(an.y0);b.put(an.x1);b.put(an.y1);b.string(an.author);b.string(an.contents);}
    }
    if(r.kind==RenderResult::Kind::Search) {
        b.put(static_cast<uint32_t>(r.snippets.size()));
        for(const auto& s:r.snippets)b.string(s);
    }
    return b;
}
inline RenderResult decode(const Header& h,Buffer& b) {
    const bool printResponse=h.type>=static_cast<uint32_t>(RenderResult::Kind::PrintGeometry)&&h.type<=static_cast<uint32_t>(RenderResult::Kind::PrintError);
    if(h.type>static_cast<uint32_t>(RenderResult::Kind::Stats)&&!printResponse)throw std::runtime_error("Unknown worker response.");
    if(h.flags!=0&&h.flags!=FlagShmTile)throw std::runtime_error("Invalid worker protocol flags.");
    RenderResult r;r.kind=static_cast<RenderResult::Kind>(h.type);r.document=h.generation;r.request=h.request;
    r.key=b.get<TileKey>();r.pageCount=b.get<int>();r.size.width=b.get<float>();r.size.height=b.get<float>();
    auto known=b.get<uint8_t>();if(known>1)throw std::runtime_error("Invalid geometry flag.");r.size.known=known!=0;
    r.x=b.get<int>();r.y=b.get<int>();r.width=b.get<int>();r.height=b.get<int>();
    r.scale=b.get<double>();r.milliseconds=b.get<double>();
    auto allowed=b.get<uint8_t>();if(allowed>1)throw std::runtime_error("Invalid permission flag.");r.copyAllowed=allowed!=0;
    auto fullText=b.get<uint8_t>();if(fullText>1)throw std::runtime_error("Invalid text mode flag.");r.fullText=fullText!=0;
    r.message=b.string<wchar_t>();r.boxes=b.array<TextBox>(50000);r.links=b.array<TextBox>(4096);
    if((r.kind==RenderResult::Kind::Opened && r.pageCount==0)||
       r.pageCount<0||r.pageCount>200000||r.key.page<0||r.key.page>200000||
       (r.key.rotation!=0&&r.key.rotation!=90&&r.key.rotation!=180&&r.key.rotation!=270)||
       !std::isfinite(r.size.width)||!std::isfinite(r.size.height)||r.size.width<=0||r.size.height<=0||
       r.size.width>1000000||r.size.height>1000000)throw std::runtime_error("Invalid document geometry response.");
    for(const auto* values:{&r.boxes,&r.links})for(auto v:*values)
        if(!std::isfinite(v.x0)||!std::isfinite(v.y0)||!std::isfinite(v.x1)||!std::isfinite(v.y1)||v.target>200000)
            throw std::runtime_error("Invalid text geometry response.");
    auto n=b.get<uint32_t>();if(n>4096)throw std::runtime_error("Outline limit exceeded.");
    for(uint32_t i=0;i<n;++i){OutlineEntry e;e.title=b.string<wchar_t>();e.page=b.get<int>();e.depth=b.get<int>();r.outline.push_back(std::move(e));}
    r.memory=b.get<uint64_t>();r.peak=b.get<uint64_t>();r.rendered=b.get<uint64_t>();r.cancelled=b.get<uint64_t>();r.parsedBytes=b.get<uint64_t>();r.listHits=b.get<uint64_t>();
    if(r.kind==RenderResult::Kind::Opened&&b.cursor<b.data.size()) {
        r.printPermission=b.get<PrintPermission>();
        if(r.printPermission>PrintPermission::Full)throw std::runtime_error("Invalid print permission.");
        if(b.cursor<b.data.size()) {
            r.metadata.title=b.string<wchar_t>(1024);
            r.metadata.author=b.string<wchar_t>(1024);
            r.metadata.subject=b.string<wchar_t>(1024);
            r.metadata.creator=b.string<wchar_t>(1024);
            r.metadata.producer=b.string<wchar_t>(1024);
            r.metadata.pdfVersion=b.string<wchar_t>(128);
        }
    }
    if(r.kind==RenderResult::Kind::Text&&b.cursor<b.data.size()) {
        auto ec=b.get<uint32_t>();if(ec>512)throw std::runtime_error("External link limit exceeded.");
        r.externalLinks.reserve(ec);
        for(uint32_t i=0;i<ec;++i) {
            ExternalLink el;
            el.x0=b.get<float>();el.y0=b.get<float>();el.x1=b.get<float>();el.y1=b.get<float>();
            el.uri=b.string<wchar_t>(2048);
            if(!std::isfinite(el.x0)||!std::isfinite(el.y0)||!std::isfinite(el.x1)||!std::isfinite(el.y1))
                throw std::runtime_error("Invalid external link geometry.");
            if(isSafeExternalUrl(el.uri)) r.externalLinks.push_back(std::move(el));
        }
        if(b.cursor<b.data.size()) {
            auto ac=b.get<uint32_t>();if(ac>256)throw std::runtime_error("Annotation limit exceeded.");
            r.annotations.reserve(ac);
            for(uint32_t i=0;i<ac;++i) {
                PageAnnotation an;
                an.x0=b.get<float>();an.y0=b.get<float>();an.x1=b.get<float>();an.y1=b.get<float>();
                an.author=b.string<wchar_t>(256);an.contents=b.string<wchar_t>(1024);
                if(!std::isfinite(an.x0)||!std::isfinite(an.y0)||!std::isfinite(an.x1)||!std::isfinite(an.y1))
                    throw std::runtime_error("Invalid annotation geometry.");
                r.annotations.push_back(std::move(an));
            }
        }
    }
    if(r.kind==RenderResult::Kind::Search&&b.cursor<b.data.size()) {
        auto sc=b.get<uint32_t>();if(sc>1024)throw std::runtime_error("Search snippet limit exceeded.");
        r.snippets.reserve(sc);
        for(uint32_t i=0;i<sc;++i)r.snippets.push_back(b.string<wchar_t>(256));
    }
    if(h.flags&FlagShmTile) {
        if(r.kind!=RenderResult::Kind::Tile||h.shmSlot>=TileSlotCount||h.pixelBytes==0||h.pixelBytes>TileSlotBytes)
            throw std::runtime_error("Invalid shared-memory tile header.");
    }
    if(r.kind==RenderResult::Kind::PrintPixels) {
        if(r.x!=0||r.y<0||int64_t(r.y)+r.height>1000000||!validPrintBandSize(r.width,r.height)||
           uint64_t(r.width)*r.height*4!=h.pixelBytes)throw std::runtime_error("Invalid printer raster response.");
        r.pixels.resize(h.pixelBytes);
    } else if(r.kind==RenderResult::Kind::Snapshot) {
        if(h.pixelBytes) {
            if(r.width<=0||r.height<=0||r.width>2048||r.height>2048||
               uint64_t(r.width)*r.height*4!=h.pixelBytes||h.pixelBytes>MaxSnapshotBytes)
                throw std::runtime_error("Invalid snapshot response.");
            r.pixels.resize(h.pixelBytes);
        }
    } else if(h.pixelBytes) {
        if(r.kind!=RenderResult::Kind::Tile||r.width<=0||r.height<=0||r.width>514||r.height>514||
           uint64_t(r.width)*r.height*4!=h.pixelBytes||!std::isfinite(r.scale)||r.scale<=0)throw std::runtime_error("Invalid tile response.");
        r.pixels.resize(h.pixelBytes);
    }
    return r;
}
}
