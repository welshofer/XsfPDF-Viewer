#pragma once
#include <mupdf/fitz.h>
#include <windows.h>
namespace scout {
struct SharedFileStream { HANDLE file;unsigned char buffer[65536]; };
inline int readPdfFile(fz_context* ctx,fz_stream* stream,size_t) {
    auto* state=static_cast<SharedFileStream*>(stream->state);DWORD bytes=0;
    if(!ReadFile(state->file,state->buffer,sizeof(state->buffer),&bytes,nullptr))
        fz_throw(ctx,FZ_ERROR_SYSTEM,"PDF read failed (Windows error %lu).",GetLastError());
    stream->rp=state->buffer;stream->wp=state->buffer+bytes;stream->pos+=bytes;
    return bytes?*stream->rp++:EOF;
}
inline void seekPdfFile(fz_context* ctx,fz_stream* stream,int64_t offset,int origin) {
    auto* state=static_cast<SharedFileStream*>(stream->state);LARGE_INTEGER distance{},position{};distance.QuadPart=offset;
    if(!SetFilePointerEx(state->file,distance,&position,origin))
        fz_throw(ctx,FZ_ERROR_SYSTEM,"PDF seek failed (Windows error %lu).",GetLastError());
    stream->pos=position.QuadPart;stream->rp=stream->wp=state->buffer;
}
inline void dropPdfFile(fz_context* ctx,void* data) {
    auto* state=static_cast<SharedFileStream*>(data);CloseHandle(state->file);fz_free(ctx,state);
}
inline fz_stream* openSharedPdfHandle(fz_context* ctx,HANDLE file) {
    if(!file||file==INVALID_HANDLE_VALUE)fz_throw(ctx,FZ_ERROR_SYSTEM,"Invalid PDF file handle.");
    LARGE_INTEGER zero{};
    if(!SetFilePointerEx(file,zero,nullptr,FILE_BEGIN)) {
        const auto error=GetLastError();CloseHandle(file);
        fz_throw(ctx,FZ_ERROR_SYSTEM,"Could not seek PDF handle (Windows error %lu).",error);
    }
    SharedFileStream* state=nullptr;
    fz_try(ctx){state=fz_malloc_struct(ctx,SharedFileStream);}
    fz_catch(ctx){CloseHandle(file);fz_rethrow(ctx);}
    state->file=file;
    fz_stream* stream=nullptr;
    fz_try(ctx){stream=fz_new_stream(ctx,state,readPdfFile,dropPdfFile);}
    fz_catch(ctx){CloseHandle(file);fz_free(ctx,state);fz_rethrow(ctx);}
    stream->seek=seekPdfFile;return stream;
}
inline fz_stream* openSharedPdf(fz_context* ctx,const wchar_t* path) {
    HANDLE file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE){const auto error=GetLastError();fz_throw(ctx,FZ_ERROR_SYSTEM,"Could not open PDF (Windows error %lu).",error);}
    return openSharedPdfHandle(ctx,file);
}
}
