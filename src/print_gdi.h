#pragma once
#include <windows.h>
#include "print_plan.h"
#include <string>

namespace scout {
inline void printerFailure(const char* operation) {
    auto error=GetLastError();
    if (error==ERROR_CANCELLED || error==ERROR_PRINT_CANCELLED) throw std::runtime_error("Printing was cancelled.");
    throw std::runtime_error(std::string("Windows could not ")+operation+
        (error?" (error "+std::to_string(error)+").":"."));
}
inline void writePrinterDib(HDC dc, const PrintBand& b, const std::vector<unsigned char>& pixels,
                            int top, int width, int height) {
    if (!validPrintBandSize(b.width,b.height) || pixels.size()!=size_t(b.width)*b.height*4 || width<=0 || height<=0)
        throw std::runtime_error("Invalid printer bitmap.");
    BITMAPINFO dib{};
    dib.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    dib.bmiHeader.biWidth=b.width; dib.bmiHeader.biHeight=-b.height; // top-down BGRX
    dib.bmiHeader.biPlanes=1; dib.bmiHeader.biBitCount=32; dib.bmiHeader.biCompression=BI_RGB;
    if (StretchDIBits(dc,0,top,width,height,0,0,b.width,b.height,pixels.data(),&dib,DIB_RGB_COLORS,SRCCOPY)<=0)
        printerFailure("transfer a raster band to the printer");
}
class GdiPrintSink {
public:
    GdiPrintSink(HDC dc, const std::wstring& title, ABORTPROC abort) : dc_(dc),title_(title),abort_(abort) {}
    PrinterMetrics metrics() const {
        return {cap(LOGPIXELSX),cap(LOGPIXELSY),cap(HORZRES),cap(VERTRES),
                cap(PHYSICALWIDTH),cap(PHYSICALHEIGHT),cap(PHYSICALOFFSETX),cap(PHYSICALOFFSETY)};
    }
    void beginDocument() {
        if (!(cap(RASTERCAPS)&RC_STRETCHDIB)) throw std::runtime_error("This printer cannot accept raster bands.");
        if (SetAbortProc(dc_,abort_)<=0) printerFailure("configure print cancellation");
        DOCINFOW doc{sizeof(doc)}; doc.lpszDocName=title_.c_str();
        if (StartDocW(dc_,&doc)<=0) printerFailure("start this print job");
    }
    void beginPage() {
        if (StartPage(dc_)<=0) printerFailure("start the printed page");
        if (!SetMapMode(dc_,MM_TEXT) || !SetStretchBltMode(dc_,COLORONCOLOR))
            printerFailure("configure the print page");
    }
    void writeBand(const PrintBand& b,const std::vector<unsigned char>& pixels,int top,int width,int height) {
        writePrinterDib(dc_,b,pixels,top,width,height);
    }
    void endPage() { if (EndPage(dc_)<=0) printerFailure("finish the printed page"); }
    void endDocument() { if (EndDoc(dc_)<=0) printerFailure("finish this print job"); }
    void abortDocument() { AbortDoc(dc_); }
private:
    int cap(int id) const { return GetDeviceCaps(dc_,id); }
    HDC dc_;
    const std::wstring& title_;
    ABORTPROC abort_;
};
}
