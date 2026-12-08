#include "pch.h"
#include "MainWindow.xaml.h"

using namespace winrt;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using namespace winrt::Microsoft::UI::Xaml::Controls::Primitives;
using namespace winrt::Microsoft::UI::Xaml::Input;
using namespace winrt::Windows::System;
using scout::ComparePane;

namespace winrt::XsfPDF::implementation {
void MainWindow::initializeComparison() {
    CompareItem().Click([this](auto const&,auto const&) {
        com_ptr<IFileOpenDialog> picker;HRESULT hr=CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,__uuidof(IFileOpenDialog),picker.put_void());
        COMDLG_FILTERSPEC filter{L"PDF documents (*.pdf)",L"*.pdf"};
        if(SUCCEEDED(hr))hr=picker->SetOptions(FOS_FORCEFILESYSTEM|FOS_FILEMUSTEXIST|FOS_PATHMUSTEXIST|FOS_STRICTFILETYPES);
        if(SUCCEEDED(hr))hr=picker->SetFileTypes(1,&filter);
        if(SUCCEEDED(hr))hr=picker->Show(hwnd_);
        if(hr==HRESULT_FROM_WIN32(ERROR_CANCELLED))return;
        if(SUCCEEDED(hr)){com_ptr<IShellItem> item;hr=picker->GetResult(item.put());if(SUCCEEDED(hr)){PWSTR p=nullptr;hr=item->GetDisplayName(SIGDN_FILESYSPATH,&p);if(SUCCEEDED(hr)){std::wstring path=p;CoTaskMemFree(p);compareFile(path);return;}}}
        showError(L"Could not open the comparison PDF picker.");
    });
    CompareClose().Click([this](auto const&,auto const&){closeCompare();});
    ComparePage().KeyDown([this](auto const&,KeyRoutedEventArgs const& e){
        if(e.Key()==VirtualKey::Enter&&comparison_){pairPages();e.Handled(true);}
    });
    PairPagesButton().Click([this](auto const&,auto const&){pairPages();});
    ComparisonModeBox().SelectionChanged([this](auto const&,auto const&){comparisonLayout();});
    OverlayOpacity().ValueChanged([this](auto const&,auto const&){
        if(compareMode_==CompareMode::Overlay)AfterLayer().Opacity(OverlayOpacity().Value());
    });
    LinkViews().Checked([this](auto const&,auto const&){link_.input(ComparePane::Before,true);requestFrame();});
    CompareZoomOut().Click([this](auto const&,auto const&){if(comparison_)comparison_->setZoom(comparison_->zoom()/1.2);});
    CompareZoomIn().Click([this](auto const&,auto const&){if(comparison_)comparison_->setZoom(comparison_->zoom()*1.2);});
    CompareScroll().ValueChanged([this](auto const&,RangeBaseValueChangedEventArgs const& e){
        if(comparison_&&!readerUpdating_)comparison_->pan(comparison_->x(),e.NewValue());
    });
    CompareHorizontal().ValueChanged([this](auto const&,RangeBaseValueChangedEventArgs const& e){
        if(comparison_&&!readerUpdating_)comparison_->pan(e.NewValue(),comparison_->y());
    });
    ComparePanel().SizeChanged([this](auto const&,auto const&){resizeSurface();});
    ComparePanel().CompositionScaleChanged([this](auto const&,auto const&){resizeSurface();});
    WipePosition().ValueChanged([this](auto const&,auto const&){
        if(!updatingWipe_&&compareMode_==CompareMode::Wipe){wipe_.set(WipePosition().Value()/100);updateWipe();}
    });
    WipeDivider().PointerPressed([this](auto const&,PointerRoutedEventArgs const& e) {
        if(!comparison_||compareMode_!=CompareMode::Wipe)return;
        const auto point=e.GetCurrentPoint(CompareViewport());
        if(e.Pointer().PointerDeviceType()==Microsoft::UI::Input::PointerDeviceType::Mouse&&!point.Properties().IsLeftButtonPressed())return;
        if(!wipe_.begin(point.PointerId(),point.Position().X,CompareViewport().ActualWidth(),comparison_->dpi()))return;
        if(!WipeDivider().CapturePointer(e.Pointer())){wipe_.cancel();return;}
        WipeDivider().Focus(FocusState::Pointer);e.Handled(true);
    });
    WipeDivider().PointerMoved([this](auto const&,PointerRoutedEventArgs const& e) {
        const auto id=e.Pointer().PointerId();if(!wipe_.owns(id))return;
        wipe_.move(id,e.GetCurrentPoint(CompareViewport()).Position().X,CompareViewport().ActualWidth());
        updateWipe();e.Handled(true);
    });
    WipeDivider().PointerReleased([this](auto const&,PointerRoutedEventArgs const& e) {
        const auto id=e.Pointer().PointerId();if(!wipe_.owns(id))return;
        wipe_.move(id,e.GetCurrentPoint(CompareViewport()).Position().X,CompareViewport().ActualWidth());
        wipe_.finish(id);WipeDivider().ReleasePointerCapture(e.Pointer());updateWipe();e.Handled(true);
    });
    auto lost=[this](auto const&,PointerRoutedEventArgs const& e){
        if(wipe_.owns(e.Pointer().PointerId()))cancelWipe();
    };
    WipeDivider().PointerCanceled(lost);WipeDivider().PointerCaptureLost(lost);
    WipeDivider().PreviewKeyDown([this](auto const&,KeyRoutedEventArgs const& e) {
        const bool fine=GetKeyState(VK_SHIFT)<0;
        switch(e.Key()) {
        case VirtualKey::Left:wipe_.nudge(-1,fine);break;
        case VirtualKey::Right:wipe_.nudge(1,fine);break;
        case VirtualKey::Home:wipe_.set(0);break;
        case VirtualKey::End:wipe_.set(1);break;
        case VirtualKey::Escape:if(!wipe_.dragging())return;cancelWipe();break;
        default:return;
        }
        updateWipe();e.Handled(true);
    });
}
void MainWindow::compareFile(const std::wstring& path) {
    if(!surface_->count()){showError(L"Open the first PDF before comparing.");return;}
    closeCompare();
    compareOwnerTabId_ = activeTab_ < tabs_.size() ? tabs_[activeTab_]->id : 0;
    comparison_=std::make_unique<xsf::PdfSurface>(hwnd_,ComparePanel(),graphics_);
    if (!diagnostics_.empty()) comparison_->setDiagnosticsMode(true);
    comparison_->setPaperTheme(paperTheme_);
    comparison_->requestFrame=[this](bool interaction){requestFrame(interaction);};comparison_->changed=[this]{updateReader();};
    comparison_->interactionChanged=[this]{scheduleChromeSync();};
    comparison_->viewInput=[this](bool page){link_.input(ComparePane::After,page);};
    updateBudgets();
    surface_->setMode(scout::ViewMode::Single);
    link_={};wipe_={};
    BeforeTitle().Text(L"Before: "+std::filesystem::path(surface_->path()).filename().wstring());
    CompareTitle().Text(L"After: "+std::filesystem::path(path).filename().wstring());
    CompareBar().Visibility(Visibility::Visible);CompareLabels().Visibility(Visibility::Visible);CompareArea().Visibility(Visibility::Visible);
    comparisonLayout();
    comparison_->setDark(Root().ActualTheme()==ElementTheme::Dark);comparison_->open(path);
}
void MainWindow::closeCompare() {
    if(!comparison_)return;
    cancelWipe();afterTouch_={};
    comparison_->setDiffPartner(nullptr);
    comparison_->stop();comparison_.reset();
    compareOwnerTabId_=0;
    compareMode_=CompareMode::SideBySide;ComparisonModeBox().SelectedIndex(0);
    AfterLayer().Clip(nullptr);AfterLayer().Opacity(1);
    WipeChrome().Visibility(Visibility::Collapsed);CompareArea().Visibility(Visibility::Collapsed);
    CompareScroll().Visibility(Visibility::Collapsed);CompareHorizontal().Visibility(Visibility::Collapsed);
    CompareBar().Visibility(Visibility::Collapsed);CompareLabels().Visibility(Visibility::Collapsed);
    SecondaryColumn().Width(GridLength{0,GridUnitType::Pixel});
    updateBudgets();
    if(surface_)showError(!surface_->error().empty()?surface_->error():folderError_);
}
void MainWindow::comparisonLayout() {
    if(!comparison_)return;
    cancelWipe();afterTouch_={};
    const int idx = std::clamp(ComparisonModeBox().SelectedIndex(), 0, 3);
    compareMode_=static_cast<CompareMode>(idx);
    const bool side=compareMode_==CompareMode::SideBySide;
    const bool overlay=compareMode_==CompareMode::Overlay;
    const bool wipe=compareMode_==CompareMode::Wipe;
    const bool diff=compareMode_==CompareMode::Difference;
    SecondaryColumn().Width(GridLength{side?1.0:0.0,side?GridUnitType::Star:GridUnitType::Pixel});
    Grid::SetColumn(CompareArea(),side?2:0);
    CompareArea().IsHitTestVisible(!overlay&&!diff);
    AfterLayer().Opacity(overlay?OverlayOpacity().Value():1);
    comparison_->setDiffPartner(diff ? surface_ : nullptr);
    CompareScroll().Visibility(side?Visibility::Visible:Visibility::Collapsed);CompareHorizontal().Visibility(CompareScroll().Visibility());
    OverlayOpacity().Visibility(overlay?Visibility::Visible:Visibility::Collapsed);
    WipePosition().Visibility(wipe?Visibility::Visible:Visibility::Collapsed);WipeChrome().Visibility(WipePosition().Visibility());
    if(wipe)updateWipe();else AfterLayer().Clip(nullptr);
    requestFrame();
}
void MainWindow::updateWipe() {
    if(stopped_||!comparison_||compareMode_!=CompareMode::Wipe)return;
    const double w=CompareViewport().ActualWidth(),h=CompareViewport().ActualHeight();
    const auto x=wipe_.cut(w,comparison_->dpi());
    auto clip=AfterLayer().Clip().try_as<Media::RectangleGeometry>();
    if(!clip){clip=Media::RectangleGeometry();AfterLayer().Clip(clip);}
    clip.Rect({static_cast<float>(x),0,static_cast<float>(w-x),static_cast<float>(h)});
    WipeLineTransform().X(std::clamp(x-1.5,0.0,std::max(0.0,w-3)));
    const double grip=WipeGrip().Width();
    WipeGripTransform().X(std::clamp(x-grip/2,0.0,std::max(0.0,w-grip)));
    updatingWipe_=true;WipePosition().Value(wipe_.fraction()*100);updatingWipe_=false;
    Automation::AutomationProperties::SetItemStatus(WipeDivider(),std::to_wstring(std::lround(wipe_.fraction()*100))+L"% before");
}
void MainWindow::cancelWipe() {
    if(!wipe_.dragging())return;
    wipe_.cancel();WipeDivider().ReleasePointerCaptures();updateWipe();
}
void MainWindow::pairPages() {
    if(!comparison_)return;
    std::wstring text=ComparePage().Text().c_str();wchar_t* end=nullptr;long p=wcstol(text.c_str(),&end,10);
    if(text.empty()||*end||p<1||p>comparison_->count()){showError(L"Enter a valid comparison page.");return;}
    link_.pairOffset=static_cast<int>(p)-1-surface_->page();
    if(LinkViews().IsChecked().Value()){link_.input(ComparePane::Before,true);requestFrame();}
    else comparison_->navigate(static_cast<int>(p)-1);
}
void MainWindow::syncComparison() {
    if(!comparison_||!surface_->count()||!comparison_->count()||!LinkViews().IsChecked().Value())return;
    auto pane=[this](ComparePane p)->xsf::PdfSurface& {return p==ComparePane::Before?*surface_:*comparison_;};
    auto other=[&](ComparePane p)->xsf::PdfSurface& {return pane(p==ComparePane::Before?ComparePane::After:ComparePane::Before);};
    auto& target=other(link_.pageSource);
    target.applyLinkedPage(link_.pairedPage(pane(link_.pageSource).page(),target.count()));
    other(link_.viewSource).applyLinkedView(pane(link_.viewSource));
}
}
