#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
#include <cstring>
int main(int argc,char** argv) {
    if(argc!=4&&argc!=5)return 2;
    fz_context* ctx=fz_new_context(nullptr,nullptr,32*1024*1024);if(!ctx)return 3;
    pdf_document* doc=nullptr;int error=0;fz_var(doc);fz_var(error);
    fz_try(ctx) {
        doc=pdf_open_document(ctx,argv[1]);
        pdf_write_options options=pdf_default_write_options;
        options.do_encrypt=PDF_ENCRYPT_AES_256;options.permissions=-1;
        strcpy_s(options.upwd_utf8,"fixture-password");strcpy_s(options.opwd_utf8,"fixture-owner");
        pdf_save_document(ctx,doc,argv[2],&options);
        options.permissions=PDF_PERM_PRINT;
        pdf_save_document(ctx,doc,argv[3],&options);
        if(argc==5) {
            options.permissions=0;
            pdf_save_document(ctx,doc,argv[4],&options);
        }
    }
    fz_catch(ctx){error=1;}
    pdf_drop_document(ctx,doc);fz_drop_context(ctx);return error;
}
