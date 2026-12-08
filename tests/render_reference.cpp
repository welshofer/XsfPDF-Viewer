#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
#include <cstdlib>
#include <iostream>
int wmain(int argc,wchar_t** argv) {
    if(argc!=9)return 2;
    const int pageIndex=_wtoi(argv[2]),scaleKey=_wtoi(argv[3]);
    const int x=_wtoi(argv[4]),y=_wtoi(argv[5]),w=_wtoi(argv[6]),h=_wtoi(argv[7]);
    const float scale=static_cast<float>(scaleKey/1024.0);
    if(w<1||h<1||w>4096||h>4096||scale<=0)return 2;
    fz_context* ctx=fz_new_context(nullptr,nullptr,64*1024*1024);if(!ctx)return 3;
    fz_stream* stream=nullptr;pdf_document* document=nullptr;fz_page* page=nullptr;
    fz_device* device=nullptr;fz_pixmap* pixels=nullptr;int error=0;
    fz_var(stream);fz_var(document);fz_var(page);fz_var(device);fz_var(pixels);fz_var(error);
    fz_try(ctx) {
        stream=fz_open_file_w(ctx,argv[1]);document=pdf_open_document_with_stream(ctx,stream);
        page=fz_load_page(ctx,reinterpret_cast<fz_document*>(document),pageIndex);
        const auto bounds=fz_bound_page(ctx,page);
        pixels=fz_new_pixmap_with_bbox(ctx,fz_device_rgb(ctx),fz_irect{x,y,x+w,y+h},nullptr,0);
        fz_clear_pixmap_with_value(ctx,pixels,255);
        device=fz_new_draw_device(ctx,fz_identity,pixels);
        const auto transform=fz_concat(fz_translate(-bounds.x0,-bounds.y0),fz_scale(scale,scale));
        fz_run_page(ctx,page,device,transform,nullptr);fz_close_device(ctx,device);
        char* path=fz_utf8_from_wchar(ctx,argv[8]);
        fz_try(ctx){fz_save_pixmap_as_png(ctx,pixels,path);}
        fz_always(ctx){fz_free(ctx,path);}
        fz_catch(ctx){fz_rethrow(ctx);}
        std::cout<<"Reference "<<pageIndex<<" "<<scaleKey<<" "<<x<<" "<<y<<" "<<w<<" "<<h<<"\n";
    }
    fz_catch(ctx){std::cerr<<fz_caught_message(ctx)<<'\n';error=1;}
    fz_drop_device(ctx,device);fz_drop_pixmap(ctx,pixels);fz_drop_page(ctx,page);
    pdf_drop_document(ctx,document);fz_drop_stream(ctx,stream);fz_drop_context(ctx);return error;
}
