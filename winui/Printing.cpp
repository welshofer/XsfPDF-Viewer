#include "pch.h"
#include "MainWindow.xaml.h"
#include "../src/print_gdi.h"
#include "../src/print_spool.h"
#include <commdlg.h>

using namespace winrt;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using namespace winrt::Microsoft::UI::Xaml::Input;
using namespace winrt::Windows::System;

namespace {
struct PrintDialog {
    PRINTPAGERANGE ranges[scout::MaxPrintRanges]{};
    PRINTDLGEXW data{};
    PrintDialog(HWND owner, int count) {
        data.lStructSize=sizeof(data); data.hwndOwner=owner; data.nStartPage=START_PAGE_GENERAL;
        data.Flags=PD_RETURNDC|PD_USEDEVMODECOPIESANDCOLLATE|PD_NOSELECTION|PD_CURRENTPAGE|PD_HIDEPRINTTOFILE;
        data.nMinPage=1; data.nMaxPage=count; data.nCopies=1;
        data.lpPageRanges=ranges; data.nMaxPageRanges=scout::MaxPrintRanges;
    }
    ~PrintDialog() {
        if (data.hDC) DeleteDC(data.hDC);
        if (data.hDevMode) GlobalFree(data.hDevMode);
        if (data.hDevNames) GlobalFree(data.hDevNames);
    }
    std::vector<scout::PrintRange> selection(uint32_t current, int count) const {
        if (data.Flags & PD_CURRENTPAGE) return scout::printRanges({{current,current}},count);
        if (!(data.Flags & PD_PAGENUMS)) return scout::printRanges({{1,static_cast<uint32_t>(count)}},count);
        if (data.nPageRanges>scout::MaxPrintRanges) throw std::runtime_error("Too many print ranges.");
        std::vector<scout::PrintRange> pages;
        for (DWORD i=0;i<data.nPageRanges;++i) pages.push_back({ranges[i].nFromPage,ranges[i].nToPage});
        return scout::printRanges(std::move(pages),count);
    }
};
struct DeletePrinterDC { void operator()(HDC dc) const { DeleteDC(dc); } };
using PrinterDC=std::unique_ptr<std::remove_pointer_t<HDC>,DeletePrinterDC>;
thread_local scout::PrintChannel* spoolSource=nullptr;
BOOL CALLBACK keepPrinting(HDC,int) { return spoolSource && !spoolSource->closed(); }
}

namespace winrt::XsfPDF::implementation {
void MainWindow::initializePrinting() {
    PrintDocumentItem().Click([this](auto const&,auto const&){printDocument();});
    KeyboardAccelerator print;
    print.Key(VirtualKey::P); print.Modifiers(VirtualKeyModifiers::Control);
    print.Invoked([this](auto const&,KeyboardAcceleratorInvokedEventArgs const& e){e.Handled(true);printDocument();});
    Root().KeyboardAccelerators().Append(print);
    PrintNoticeAction().Click([this](auto const&,auto const&) {
        if (printProgress_ && !printProgress_->done) {
            printProgress_->source->close("Print cancelled."); updatePrinting();
        } else PrintNotice().Visibility(Visibility::Collapsed);
    });
}
void MainWindow::finishPrintThread() {
    if (!printProgress_) return;
    if (printProgress_->thread.joinable()) printProgress_->thread.join();
}
void MainWindow::updatePrinting() {
    const bool enabled=!printSetup_ && !printProgress_ && surface_ && surface_->printPermission()!=scout::PrintPermission::None;
    if (PrintDocumentItem().IsEnabled()!=enabled) PrintDocumentItem().IsEnabled(enabled);
    if (!printProgress_) return;
    std::wstring status;
    if (printProgress_->done) {
        finishPrintThread();
        status=printProgress_->message; printProgress_.reset();
        PrintNoticeAction().Content(box_value(L"Dismiss")); PrintNoticeAction().IsEnabled(true);
    } else if (printProgress_->source->closed()) {
        status=L"Stopping print job..."; PrintNoticeAction().IsEnabled(false);
    } else {
        const auto index=printProgress_->index.load();
        const auto total=printProgress_->total.load();
        const auto page=printProgress_->page.load();
        if (index && total)
            status=L"Printing page "+std::to_wstring(index)+L" of "+std::to_wstring(total)+L"...";
        else if (page)
            status=L"Printing page "+std::to_wstring(page)+L"...";
        else
            status=L"Preparing print job...";
    }
    if (PrintNoticeText().Text()!=status) PrintNoticeText().Text(status);
    if (PrintNotice().Visibility()!=Visibility::Visible) PrintNotice().Visibility(Visibility::Visible);
}
fire_and_forget MainWindow::printDocument() {
    if (stopped_ || printSetup_ || printProgress_ || !surface_) co_return;
    auto lifetime=get_strong();
    printSetup_=true;
    struct Finish { MainWindow* window; ~Finish(){window->printSetup_=false;if(!window->stopped_)window->updatePrinting();} } finish{this};
    try {
        const auto permission=surface_->printPermission();
        if (permission==scout::PrintPermission::None)
            throw std::runtime_error("Printing is unavailable. Open an unlocked PDF that permits printing.");
        const auto generation=surface_->generation();
        const int count=surface_->count(), current=surface_->page()+1, rotation=surface_->rotation();
        const auto path=surface_->path(), title=std::filesystem::path(path).filename().wstring();
        auto stillOpen=[&] {
            if (stopped_ || !surface_ || generation!=surface_->generation() || permission!=surface_->printPermission())
                throw std::runtime_error("Print cancelled because the open document changed.");
        };
        ContentDialog setup; setup.XamlRoot(Root().XamlRoot()); setup.Title(box_value(L"Print "+title));
        StackPanel content; content.Spacing(12);
        ComboBox sizing; sizing.Header(box_value(L"Page sizing"));
        sizing.Items().Append(box_value(L"Fit to printable area"));
        sizing.Items().Append(box_value(L"Actual size (100%)")); sizing.SelectedIndex(0);
        content.Children().Append(sizing);
        TextBlock hint; hint.TextWrapping(TextWrapping::Wrap);
        std::wstring note=L"Pages rotate to match the paper. Actual size centers each page on the sheet; content outside the printable margins is clipped.";
        if (permission==scout::PrintPermission::Reduced) note+=L" This PDF allows reduced-quality printing only (up to 150 DPI).";
        hint.Text(note); content.Children().Append(hint); setup.Content(content);
        setup.PrimaryButtonText(L"Choose printer..."); setup.CloseButtonText(L"Cancel");
        if (co_await setup.ShowAsync()!=ContentDialogResult::Primary) co_return;
        stillOpen();
        const auto mode=sizing.SelectedIndex()==0?scout::PrintSizing::Fit:scout::PrintSizing::Actual;
        PrintDialog dialog(hwnd_,count);
        const auto hr=PrintDlgExW(&dialog.data);
        if (FAILED(hr)) throw hresult_error(hr,L"Could not open the Windows print dialog. Check that a printer is available.");
        if (dialog.data.dwResultAction!=PD_RESULT_PRINT) co_return;
        stillOpen();
        auto pages=dialog.selection(current,count);
        // When PD_USEDEVMODECOPIESANDCOLLATE is set, drivers that handle copies in hardware
        // return nCopies == 1; drivers that do not return the user's copy count and PD_COLLATE.
        const uint32_t copies=std::max<DWORD>(1,dialog.data.nCopies);
        const bool collate=(dialog.data.Flags & PD_COLLATE)!=0;
        PrinterDC dc(std::exchange(dialog.data.hDC,nullptr));
        if (!dc) throw std::runtime_error("Windows did not return a printer device.");
        auto state=std::make_shared<PrintProgress>();
        state->ownerTabId = activeTab_ < tabs_.size() ? tabs_[activeTab_]->id : 0;
        state->source=surface_->beginPrint(generation);
        auto weak=get_weak();
        auto queue=DispatcherQueue();
        auto notify=[weak,queue]() {
            queue.TryEnqueue([weak]() {
                if (auto self=weak.get(); self && !self->stopped_) self->updatePrinting();
            });
        };
        state->thread=std::thread([state,dc=std::move(dc),pages=std::move(pages),title,path,count,mode,permission,copies,collate,rotation,notify]() {
            const auto apartment=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
            spoolSource=state->source.get();
            try {
                if (FAILED(apartment)) throw std::runtime_error("Windows could not initialize the print thread.");
                // Keep the input protected even if the worker dies while a file printer is showing Save As.
                file_handle input{CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr)};
                if (!input) throw std::runtime_error("Could not hold the source PDF read-only for printing.");
                scout::GdiPrintSink sink(dc.get(),title,keepPrinting);
                scout::spoolPrintedPages(*state->source,sink,pages,count,mode,permission,
                    [&](uint32_t p,uint32_t idx,uint32_t total) {
                        state->page=p; state->index=idx; state->total=total;
                        notify();
                    }, copies, collate, rotation);
                state->message=L"Print job submitted to Windows.";
            } catch (const std::exception& e) { state->message=scout::wide(e.what()); }
            state->source->close("Print job ended.");
            spoolSource=nullptr;
            if (SUCCEEDED(apartment)) CoUninitialize();
            state->done=true;
            notify();
        });
        printProgress_=std::move(state);
        PrintNoticeAction().Content(box_value(L"Cancel print")); PrintNoticeAction().IsEnabled(true);
        updatePrinting();
    } catch (const hresult_error& e) {
        if (!stopped_) { PrintNoticeText().Text(e.message()); PrintNoticeAction().Content(box_value(L"Dismiss")); PrintNotice().Visibility(Visibility::Visible); }
    } catch (const std::exception& e) {
        if (!stopped_) { PrintNoticeText().Text(scout::wide(e.what())); PrintNoticeAction().Content(box_value(L"Dismiss")); PrintNotice().Visibility(Visibility::Visible); }
    }
}
}
