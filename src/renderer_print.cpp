#include "renderer.h"
#include <mupdf/pdf.h>

namespace scout {
namespace {
fz_matrix quarterTurnMatrix(int turns, float rawW, float rawH) {
    switch (turns & 3) {
    case 1: return {0, 1, -1, 0, rawH, 0};
    case 2: return {-1, 0, 0, -1, rawW, rawH};
    case 3: return {0, -1, 1, 0, 0, rawW};
    default: return fz_identity;
    }
}
}
void Renderer::print(uint64_t ticket, PrintOperation op, const PrintBand& band) {
    std::lock_guard lock(mutex_);
    if (op == PrintOperation::Release && printJob_ && printJob_->ticket != ticket) return;
    if (activePrint_ && ((op == PrintOperation::Release && activePrint_ == ticket) ||
        (op != PrintOperation::Release && activePrint_ != ticket))) cancelLocked();
    printJob_ = PrintJob{ticket, op, band};
    wake_.notify_one();
}
void Renderer::releasePrint() {
    fz_drop_display_list(context_, printList_); printList_=nullptr; printPage_=-1;
    printOwner_=0;
}
void Renderer::renderPrint(const PrintJob& job) {
    if (job.operation == PrintOperation::Release) {
        if (job.ticket == printOwner_) releasePrint();
        return;
    }
    RenderResult r;
    r.kind=RenderResult::Kind::PrintError; r.document=document_; r.request=job.ticket;
    const auto& b=job.band;
    if (!pdf_ || printPermission_ == PrintPermission::None)
        r.message=L"This PDF does not permit printing.";
    else if (!loadedFile_.valid())
        r.message=L"The original PDF identity is unavailable. Reopen it before printing.";
    else if (b.page < 0 || b.page >= pageCount_)
        r.message=L"Requested print page is outside this document.";
    else if (job.operation == PrintOperation::Draw && !validPrintBand(b, printPermission_))
        r.message=L"Requested print resolution or band exceeds the permitted limit.";
    if (!r.message.empty()) { publish(std::move(r)); return; }
    r.key.page=b.page;
    if (job.ticket != printOwner_) {
        releasePrint();
        printOwner_=job.ticket;
    }
    pdf_page* page=nullptr;
    fz_pixmap* pix=nullptr;
    fz_device* dev=nullptr;
    fz_path* crop=nullptr;
    fz_var(page); fz_var(pix); fz_var(dev); fz_var(crop);
    // Allocate the bounded C++ pixel buffer outside MuPDF's exception frame.
    if (job.operation == PrintOperation::Draw) r.pixels.resize(size_t(b.width)*b.height*4);
    fz_try(context_) {
        if (printPage_ != b.page) {
            fz_drop_display_list(context_, printList_); printList_=nullptr; printPage_=-1;
            page=pdf_load_page(context_, reinterpret_cast<pdf_document*>(pdf_), b.page);
            printBox_=pdf_bound_page(context_, page, FZ_CROP_BOX);
            const auto box=printBox_;
            if (!(box.x1 > box.x0 && box.y1 > box.y0 && box.x1-box.x0 <= 1000000 && box.y1-box.y0 <= 1000000))
                fz_throw(context_, FZ_ERROR_LIMIT, "Invalid PDF print page dimensions.");
            // Screen lists have View usage; annotations and optional content can differ in Print usage.
            printList_=fz_new_display_list(context_, box);
            dev=fz_new_list_device(context_, printList_);
            pdf_run_page_with_usage(context_, page, dev, fz_identity, "Print", &cookie_);
            fz_close_device(context_, dev); fz_drop_device(context_, dev); dev=nullptr;
            printPage_=b.page;
        }
        r.size={printBox_.x1-printBox_.x0, printBox_.y1-printBox_.y0, true};
        if (job.operation == PrintOperation::Draw && !cookie_.abort) {
            const double w=(b.rotate & 1)?r.size.height:r.size.width, h=(b.rotate & 1)?r.size.width:r.size.height;
            if (w*b.scaleX > 1e7 || h*b.scaleY > 1e7) fz_throw(context_,FZ_ERROR_LIMIT,"Print transform exceeds the safe raster extent.");
            auto matrix=fz_translate(-printBox_.x0, -printBox_.y0);
            if (b.rotate) matrix=fz_concat(matrix,quarterTurnMatrix(b.rotate,r.size.width,r.size.height));
            matrix=fz_concat(matrix, fz_scale(static_cast<float>(b.scaleX), static_cast<float>(b.scaleY)));
            matrix=fz_concat(matrix, fz_translate(static_cast<float>(b.offsetX), static_cast<float>(b.offsetY)));
            const fz_irect area{0,b.y,b.width,b.y+b.height};
            pix=fz_new_pixmap_with_bbox_and_data(context_,fz_device_bgr(context_),area,nullptr,1,r.pixels.data());
            fz_clear_pixmap_with_value(context_,pix,255);
            dev=fz_new_draw_device(context_,fz_identity,pix);
            // A band spans the paper, not just the page. Keep cropped-away PDF marks out of its margins.
            crop=fz_new_path(context_);
            fz_rectto(context_,crop,printBox_.x0,printBox_.y0,printBox_.x1,printBox_.y1);
            fz_clip_path(context_,dev,crop,0,matrix,fz_rect_from_irect(area));
            fz_run_display_list(context_,printList_,dev,matrix,fz_rect_from_irect(area),&cookie_);
            fz_pop_clip(context_,dev);
            fz_close_device(context_,dev);
        }
    }
    fz_always(context_) { fz_drop_path(context_,crop); fz_drop_device(context_,dev); fz_drop_pixmap(context_,pix); pdf_drop_page(context_,page); }
    fz_catch(context_) { r.message=wide(fz_caught_message(context_)); }
    if (cookie_.abort) { releasePrint(); return; }
    if (cookie_.errors || cookie_.incomplete) r.message=L"MuPDF reported incomplete print output.";
    if (!r.message.empty()) { r.pixels.clear(); releasePrint(); }
    else if (job.operation == PrintOperation::Measure) r.kind=RenderResult::Kind::PrintGeometry;
    else { r.kind=RenderResult::Kind::PrintPixels; r.y=b.y; r.width=b.width; r.height=b.height; }
    publish(std::move(r));
}
}
