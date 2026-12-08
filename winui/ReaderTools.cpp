#include "pch.h"
#include "MainWindow.xaml.h"
using namespace winrt;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using namespace winrt::Microsoft::UI::Xaml::Controls::Primitives;
using namespace winrt::Microsoft::UI::Xaml::Input;
using namespace winrt::Microsoft::UI::Xaml::Media;
using namespace winrt::Microsoft::UI::Xaml::Shapes;
using namespace winrt::Windows::System;
namespace fs=std::filesystem;
namespace winrt::XsfPDF::implementation {
namespace {
struct PageLinkRow : implements<PageLinkRow,Windows::Foundation::IStringable> {
    PageLinkRow(uint64_t request,size_t index,int target):request(request),index(index),
        label(L"Link "+std::to_wstring(index+1)+L": go to page "+std::to_wstring(target+1)){}
    hstring ToString() const {return label;}
    uint64_t request;
    size_t index;
    hstring label;
};
struct PageThumbSource : implements<PageThumbSource,
    Windows::Foundation::Collections::IVectorView<Windows::Foundation::IInspectable>,
    Windows::Foundation::Collections::IIterable<Windows::Foundation::IInspectable>> {
    struct Iter : implements<Iter, Windows::Foundation::Collections::IIterator<Windows::Foundation::IInspectable>> {
        explicit Iter(uint32_t count) : count_(count) {}
        Windows::Foundation::IInspectable Current() const {
            if (!HasCurrent()) throw hresult_out_of_bounds();
            return box_value(std::to_wstring(pos_ + 1));
        }
        bool HasCurrent() const { return pos_ < count_; }
        bool MoveNext() { if (HasCurrent()) ++pos_; return HasCurrent(); }
        uint32_t GetMany(array_view<Windows::Foundation::IInspectable> values) {
            uint32_t n = 0;
            while (n < values.size() && HasCurrent()) { values[n++] = Current(); MoveNext(); }
            return n;
        }
        uint32_t count_ = 0, pos_ = 0;
    };
    explicit PageThumbSource(uint32_t count) : count_(count) {}
    Windows::Foundation::IInspectable GetAt(uint32_t index) const {
        if (index >= count_) throw hresult_out_of_bounds();
        return box_value(std::to_wstring(index + 1));
    }
    uint32_t Size() const { return count_; }
    bool IndexOf(Windows::Foundation::IInspectable const& value, uint32_t& index) const {
        const auto s = unbox_value_or<hstring>(value, L"");
        wchar_t* end = nullptr;
        const long p = wcstol(s.c_str(), &end, 10);
        if (!s.empty() && !*end && p >= 1 && static_cast<uint32_t>(p) <= count_) { index = static_cast<uint32_t>(p - 1); return true; }
        index = 0; return false;
    }
    uint32_t GetMany(uint32_t start, array_view<Windows::Foundation::IInspectable> values) const {
        if (start > count_) throw hresult_out_of_bounds();
        const uint32_t n = std::min(count_ - start, static_cast<uint32_t>(values.size()));
        for (uint32_t i = 0; i < n; ++i) values[i] = GetAt(start + i);
        return n;
    }
    Windows::Foundation::Collections::IIterator<Windows::Foundation::IInspectable> First() const { return make<Iter>(count_); }
    uint32_t count_ = 0;
};
std::wstring formatFileSize(uint64_t bytes) {
    std::wostringstream out;
    out << std::fixed << std::setprecision(bytes < 1024 ? 0 : 1);
    if (bytes < 1024) out << bytes << L" bytes";
    else if (bytes < 1024 * 1024) out << (bytes / 1024.0) << L" KB (" << bytes << L" bytes)";
    else out << (bytes / (1024.0 * 1024.0)) << L" MB (" << bytes << L" bytes)";
    return out.str();
}
std::wstring formatPhysicalSize(scout::PageSize raw, int rotation) {
    if (!raw.known) return L"Unknown";
    const auto eff = scout::rotatedSize(raw, rotation);
    const double inW = eff.width / 72.0, inH = eff.height / 72.0;
    const double mmW = inW * 25.4, mmH = inH * 25.4;
    std::wostringstream out;
    out << std::fixed << std::setprecision(2) << inW << L" \x00D7 " << inH << L" in ("
        << std::setprecision(1) << mmW << L" \x00D7 " << mmH << L" mm)";
    if (rotation) out << L"  [" << rotation << L"\x00B0 rotated]";
    return out.str();
}
}
void MainWindow::initializeReader() {
    updateBudgets();
    auto isTextInputFocused=[this]() -> bool {
        auto focused=FocusManager::GetFocusedElement(Root().XamlRoot());
        return focused.try_as<TextBox>()||focused.try_as<PasswordBox>();
    };
    KeyboardAccelerator copy;copy.Key(VirtualKey::C);copy.Modifiers(VirtualKeyModifiers::Control);
    copy.Invoked([this,isTextInputFocused](auto const&,KeyboardAcceleratorInvokedEventArgs const& e) {
        if(isTextInputFocused())return;
        copyText();e.Handled(true);
    });
    Root().KeyboardAccelerators().Append(copy);
    KeyboardAccelerator selectAll;selectAll.Key(VirtualKey::A);selectAll.Modifiers(VirtualKeyModifiers::Control);
    selectAll.Invoked([this,isTextInputFocused](auto const&,KeyboardAcceleratorInvokedEventArgs const& e) {
        if(isTextInputFocused())return;
        selectAllText();e.Handled(true);
    });
    Root().KeyboardAccelerators().Append(selectAll);
    KeyboardAccelerator find;find.Key(VirtualKey::F);find.Modifiers(VirtualKeyModifiers::Control);
    find.Invoked([this](auto const&,KeyboardAcceleratorInvokedEventArgs const& e) {
        showFind(true);e.Handled(true);
    });
    Root().KeyboardAccelerators().Append(find);
    KeyboardAccelerator read;read.Key(VirtualKey::F7);
    read.Invoked([this](auto const&,KeyboardAcceleratorInvokedEventArgs const& e) {
        showPageReader(PageReader().Visibility()!=Visibility::Visible);e.Handled(true);
    });
    Root().KeyboardAccelerators().Append(read);
    KeyboardAccelerator rotateCw;rotateCw.Key(VirtualKey::R);rotateCw.Modifiers(VirtualKeyModifiers::Control);
    rotateCw.Invoked([this](auto const&,KeyboardAcceleratorInvokedEventArgs const& e) {
        surface_->rotate(90);e.Handled(true);
    });
    Root().KeyboardAccelerators().Append(rotateCw);
    KeyboardAccelerator rotateCcw;rotateCcw.Key(VirtualKey::R);rotateCcw.Modifiers(VirtualKeyModifiers::Control|VirtualKeyModifiers::Shift);
    rotateCcw.Invoked([this](auto const&,KeyboardAcceleratorInvokedEventArgs const& e) {
        surface_->rotate(-90);e.Handled(true);
    });
    Root().KeyboardAccelerators().Append(rotateCcw);
    KeyboardAccelerator props;props.Key(VirtualKey::D);props.Modifiers(VirtualKeyModifiers::Control);
    props.Invoked([this](auto const&,KeyboardAcceleratorInvokedEventArgs const& e) {
        showDocumentProperties();e.Handled(true);
    });
    Root().KeyboardAccelerators().Append(props);
    KeyboardAccelerator newTab;newTab.Key(VirtualKey::T);newTab.Modifiers(VirtualKeyModifiers::Control);
    newTab.Invoked([this](auto const&,KeyboardAcceleratorInvokedEventArgs const& e) {
        createTab(true);e.Handled(true);
    });
    Root().KeyboardAccelerators().Append(newTab);
    KeyboardAccelerator reopenTab;reopenTab.Key(VirtualKey::T);reopenTab.Modifiers(VirtualKeyModifiers::Control|VirtualKeyModifiers::Shift);
    reopenTab.Invoked([this](auto const&,KeyboardAcceleratorInvokedEventArgs const& e) {
        reopenClosedTab();e.Handled(true);
    });
    Root().KeyboardAccelerators().Append(reopenTab);
    KeyboardAccelerator actualZoom;actualZoom.Key(VirtualKey::Number0);actualZoom.Modifiers(VirtualKeyModifiers::Control);
    actualZoom.Invoked([this](auto const&,KeyboardAcceleratorInvokedEventArgs const& e) {
        command(124);e.Handled(true);
    });
    Root().KeyboardAccelerators().Append(actualZoom);
    KeyboardAccelerator fsAccel;fsAccel.Key(VirtualKey::F11);
    fsAccel.Invoked([this](auto const&,KeyboardAcceleratorInvokedEventArgs const& e) {
        toggleFullscreen();e.Handled(true);
    });
    Root().KeyboardAccelerators().Append(fsAccel);
    Root().PreviewKeyDown([this](auto const&,KeyRoutedEventArgs const& e) {
        if(e.Key()==VirtualKey::Tab&&GetKeyState(VK_CONTROL)<0&&GetKeyState(VK_MENU)>=0) {
            cycleTab(GetKeyState(VK_SHIFT)<0?-1:1);
            e.Handled(true);
        } else if(GetKeyState(VK_MENU)<0&&GetKeyState(VK_CONTROL)>=0) {
            if(e.Key()==VirtualKey::Left&&surface_){surface_->back();e.Handled(true);}
            else if(e.Key()==VirtualKey::Right&&surface_){surface_->forward();e.Handled(true);}
        }
    });
    ReadPageItem().Click([this](auto const&,auto const&){showPageReader(true);});
    ReadPageButton().Click([this](auto const&,auto const&){showPageReader(true);});
    ClosePageReader().Click([this](auto const&,auto const&){showPageReader(false);});
    PageReader().PreviewKeyDown([this](auto const&,KeyRoutedEventArgs const& e){
        if(e.Key()==VirtualKey::Escape){showPageReader(false);e.Handled(true);}
        else if(GetKeyState(VK_CONTROL)<0&&(e.Key()==VirtualKey::PageDown||e.Key()==VirtualKey::PageUp)){
            surface_->navigate(surface_->page()+(e.Key()==VirtualKey::PageDown?1:-1));AccessiblePageText().Focus(FocusState::Keyboard);e.Handled(true);
        }
    });
    try {
        PWSTR local=nullptr;check_hresult(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&local));
        fs::path file=fs::path(local)/L"XsfPDF"/L"reading-history.txt";CoTaskMemFree(local);
        if(!diagnostics_.empty())file=fs::path(diagnostics_+L".history");
        history_=std::make_unique<scout::ReadingHistory>(file,false);
        updateRecent(true);
    }catch(const std::exception& e){showError(scout::wide(e.what()));}
    // Adaptive low-wake maintenance timer: 1s only when work is active, backing off to 5s when stationary for near-zero idle CPU.
    maintenanceTimer_=DispatcherQueue().CreateTimer();maintenanceTimer_.Interval(std::chrono::seconds(2));
    maintenanceTimer_.Tick([this](auto const&,auto const&) {
        if(stopped_)return;
        const bool inactive=IsIconic(hwnd_)!=0;
        updateBudgets();
        bool anyBusy = printProgress_ != nullptr || !thumbnailActive_.empty() || pageThumbActive_ >= 0 || historyDirty_;
        for(size_t i=0;i<tabs_.size();++i) {
            const bool tabInactive=inactive||(i!=activeTab_&&tabs_.size()>4);
            tabs_[i]->surface->maintenance(tabInactive, i!=activeTab_);
            if (tabs_[i]->surface->loading() || tabs_[i]->surface->searching() || tabs_[i]->surface->stalled()) anyBusy = true;
        }
        if(comparison_) {
            comparison_->maintenance(inactive);
            if (comparison_->loading() || comparison_->stalled()) anyBusy = true;
        }
        if(thumbnails_&&!thumbnailActive_.empty()&&GetTickCount64()-thumbnailStarted_>10000) {
            thumbnails_->cancel();
            if(auto it=thumbnailViews_.find(thumbnailActive_);it!=thumbnailViews_.end())ToolTipService::SetToolTip(it->second,box_value(L"Thumbnail timed out. Open the PDF to retry."));
            if(thumbnailFailures_.insert(thumbnailActive_).second) {
                thumbnailFailureOrder_.push_back(thumbnailActive_);
                while(thumbnailFailureOrder_.size()>128){thumbnailFailures_.erase(thumbnailFailureOrder_.front());thumbnailFailureOrder_.pop_front();}
            }
            thumbnailActive_.clear();nextThumbnail();
        }
        remember();
        if(historyDirty_&&GetTickCount64()-historySavedAt_>5000&&history_) {
            try{history_->save();historyDirty_=false;historySavedAt_=GetTickCount64();}
            catch(const std::exception& e){showError(scout::wide(e.what()));}
        }
        if (anyBusy || (surface_ && (surface_->stalled() || surface_->needsPassword()))) updateReader();
        const auto desiredInterval = anyBusy ? std::chrono::seconds(1) : std::chrono::seconds(5);
        if (maintenanceTimer_.Interval() != desiredInterval) maintenanceTimer_.Interval(desiredInterval);
    });
    maintenanceTimer_.Start();
    findTimer_=DispatcherQueue().CreateTimer();findTimer_.Interval(std::chrono::milliseconds(180));findTimer_.IsRepeating(false);
    findTimer_.Tick([this](auto const&,auto const&){
        if(findTimerDocument_==surface_->generation()&&FindBar().Visibility()==Visibility::Visible)triggerSearch();
    });
    FindButton().Click([this](auto const&,auto const&) {toggleFind();});
    FindBox().TextChanged([this](auto const&,auto const&){
        if(tabSwitching_)return;
        findTimer_.Stop();surface_->find(L"",currentSearchFlags());
        if(!FindBox().Text().empty()){findTimerDocument_=surface_->generation();findTimer_.Start();}
        else updateSearchMarkers();
    });
    FindMatchCase().Click([this](auto const&,auto const&){if(!FindBox().Text().empty())triggerSearch();});
    FindWholeWord().Click([this](auto const&,auto const&){if(!FindBox().Text().empty())triggerSearch();});
    FindBox().PreviewKeyDown([this](auto const&,KeyRoutedEventArgs const& e){
        if(e.Key()==VirtualKey::Escape){showFind(false);e.Handled(true);}
        else if(e.Key()==VirtualKey::Enter){surface_->nextMatch(GetKeyState(VK_SHIFT)<0?-1:1);e.Handled(true);}
    });
    FindNext().Click([this](auto const&,auto const&){surface_->nextMatch(1);});
    FindPrevious().Click([this](auto const&,auto const&){surface_->nextMatch(-1);});
    FindCancel().Click([this](auto const&,auto const&){findTimer_.Stop();surface_->find(L"");updateSearchMarkers();});
    FindResultsFlyout().Opened([this](auto const&,auto const&){resultsOpen_=true;updateFindResults();FindResults().Focus(FocusState::Keyboard);});
    FindResultsFlyout().Closed([this](auto const&,auto const&){resultsOpen_=false;FindResults().RootNodes().Clear();});
    auto wireSearchTree = [this](TreeView const& tree, uint64_t& shownReq, bool hideFlyout) {
        tree.Expanding([this, tree, &shownReq](auto const&, TreeViewExpandingEventArgs const& e) {
            const auto node = e.Node(); uint32_t group = 0;
            const auto& matches = surface_->matches();
            auto& groups = matches.groups();
            if (shownReq != surface_->searchRequest() || !node.HasUnrealizedChildren() ||
                !tree.RootNodes().IndexOf(node, group) || group >= groups.size()) return;
            node.HasUnrealizedChildren(false);
            const auto& g = groups[group];
            for (int i = 0; i < g.count; ++i) {
                const auto& snip = matches.snippet(g.first + i);
                const std::wstring label = snip.empty()
                    ? L"Match " + std::to_wstring(i + 1) + L" on page " + std::to_wstring(g.page + 1)
                    : snip;
                TreeViewNode child; child.Content(box_value(label));
                node.Children().Append(child);
            }
        });
        tree.ItemInvoked([this, tree, &shownReq, hideFlyout](auto const&, TreeViewItemInvokedEventArgs const& e) {
            auto node = e.InvokedItem().try_as<TreeViewNode>();
            if (!node || shownReq != surface_->searchRequest()) return;
            uint32_t group = 0, offset = 0;
            auto roots = tree.RootNodes();
            if (!roots.IndexOf(node, group)) {
                auto parent = node.Parent();
                if (!parent || !roots.IndexOf(parent, group) || !parent.Children().IndexOf(node, offset)) return;
            }
            auto& groups = surface_->matches().groups();
            if (group >= groups.size() || offset >= static_cast<uint32_t>(groups[group].count)) return;
            surface_->jumpMatch(shownReq, groups[group].first + static_cast<int>(offset));
            if (hideFlyout) FindResultsFlyout().Hide();
        });
    };
    wireSearchTree(FindResults(), shownFindRequest_, true);
    wireSearchTree(DockedSearchTree(), shownDockedFindRequest_, false);

    SelectTextItem().Click([this](auto const&,auto const&){
        const bool on=SelectTextItem().IsChecked();
        SelectToolButton().IsChecked(on);
        if(on&&snapshotMode_){snapshotMode_=false;SnapshotToolButton().IsChecked(false);}
        if(!on)surface_->clearSelection();
        updatePageTextDemand();
    });
    CopyTextItem().Click([this](auto const&,auto const&){copyText();});
    SelectAllItem().Click([this](auto const&,auto const&){selectAllText();});
    RotateCwButton().Click([this](auto const&,auto const&){surface_->rotate(90);});
    RotateCwItem().Click([this](auto const&,auto const&){surface_->rotate(90);});
    RotateCcwItem().Click([this](auto const&,auto const&){surface_->rotate(-90);});
    CoverPageItem().IsChecked(coverPage_);
    CoverPageItem().Click([this](auto const&,auto const&){
        coverPage_=CoverPageItem().IsChecked();
        for(auto& tab:tabs_)tab->surface->setCoverPage(coverPage_);
        saveSettings();
    });
    RestoreSessionItem().Click([this](auto const&,auto const&){
        restoreSession_=RestoreSessionItem().IsChecked();
        saveSettings();saveSession();
    });
    DocumentPropertiesItem().Click([this](auto const&,auto const&){showDocumentProperties();});
    CanvasContextMenu().Opening([this](auto const&,auto const&) {
        const bool loaded=surface_&&surface_->count()>0;
        const bool canCopy=loaded&&surface_->copyAllowed();
        CtxCopyItem().IsEnabled(canCopy&&!surface_->pageText().selection().empty());
        CtxSelectAllItem().IsEnabled(canCopy);
        CtxSnapshotItem().IsEnabled(loaded);
        const bool hasExtLink=!contextExternalUrl_.empty();
        CtxLinkSep().Visibility(hasExtLink?Visibility::Visible:Visibility::Collapsed);
        CtxOpenLinkItem().Visibility(hasExtLink?Visibility::Visible:Visibility::Collapsed);
        CtxCopyLinkItem().Visibility(hasExtLink?Visibility::Visible:Visibility::Collapsed);
        CtxRotateCwItem().IsEnabled(loaded);
        CtxRotateCcwItem().IsEnabled(loaded);
        CtxFitPageItem().IsEnabled(loaded);
        CtxFitWidthItem().IsEnabled(loaded);
        CtxPrintItem().IsEnabled(loaded&&surface_->printPermission()!=scout::PrintPermission::None);
        CtxPropertiesItem().IsEnabled(loaded);
    });
    CtxCopyItem().Click([this](auto const&,auto const&){copyText();});
    CtxSelectAllItem().Click([this](auto const&,auto const&){selectAllText();});
    CtxSnapshotItem().Click([this](auto const&,auto const&){
        snapshotMode_=true;SnapshotToolButton().IsChecked(true);
        StatusText().Text(L"Drag a rectangle on the page to copy a crisp high-DPI image.");
    });
    CtxOpenLinkItem().Click([this](auto const&,auto const&){if(!contextExternalUrl_.empty())confirmOpenExternalLink(contextExternalUrl_);});
    CtxCopyLinkItem().Click([this](auto const&,auto const&){
        if(!contextExternalUrl_.empty()) {
            Windows::ApplicationModel::DataTransfer::DataPackage data;
            data.SetText(contextExternalUrl_);
            Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(data);
            StatusText().Text(L"Copied link address.");
        }
    });
    CtxRotateCwItem().Click([this](auto const&,auto const&){surface_->rotate(90);});
    CtxRotateCcwItem().Click([this](auto const&,auto const&){surface_->rotate(-90);});
    CtxFitPageItem().Click([this](auto const&,auto const&){command(122);});
    CtxFitWidthItem().Click([this](auto const&,auto const&){command(123);});
    CtxPrintItem().Click([this](auto const&,auto const&){printDocument();});
    CtxPropertiesItem().Click([this](auto const&,auto const&){showDocumentProperties();});
    OutlineItem().Click([this](auto const&,auto const&){showOutline();});
    BackItem().Click([this](auto const&,auto const&){surface_->back();});
    ForwardItem().Click([this](auto const&,auto const&){surface_->forward();});
    OutlineTree().ItemInvoked([this](auto const&, TreeViewItemInvokedEventArgs const& e) {
        auto node = e.InvokedItem().try_as<TreeViewNode>();
        if (!node) return;
        if (auto it = outlineNodePages_.find(node); it != outlineNodePages_.end() && it->second >= 0) {
            surface_->destination(it->second);
            dismissFileOverlay();
        }
    });
    pageThumbTimer_=DispatcherQueue().CreateTimer();
    pageThumbTimer_.IsRepeating(false);
    pageThumbTimer_.Interval(std::chrono::seconds(10));
    pageThumbTimer_.Tick([this](auto const&,auto const&){
        if(!stopped_ && pageThumbRenderer_)
            failPageThumbnails(L"The thumbnail worker is still busy. Retry thumbnails when ready.");
    });
    RetryPageThumbs().Click([this](auto const&,auto const&){refreshPageThumbnails(true);});
    PageThumbsList().ItemClick([this](auto const&, ItemClickEventArgs const& e) {
        const auto s = unbox_value_or<hstring>(e.ClickedItem(), L"");
        wchar_t* end = nullptr;
        const long p = wcstol(s.c_str(), &end, 10);
        if (!s.empty() && !*end && p >= 1 && surface_ && p <= surface_->count()) {
            surface_->navigate(static_cast<int>(p - 1));
            dismissFileOverlay();
        }
    });
    PageThumbsList().ContainerContentChanging([this](auto const&, ContainerContentChangingEventArgs const& e) {
        if (e.Phase() == 0 && !e.InRecycleQueue()) {
            e.RegisterUpdateCallback([this](auto const&, ContainerContentChangingEventArgs const& next) { updatePageThumbCard(next); });
            return;
        }
        updatePageThumbCard(e);
    });
    ClearHistoryItem().Click([this](auto const&,auto const&){clearHistory();});
    ClearRecentButton().Click([this](auto const&,auto const&){clearHistory();});
    ShowRecentItem().Click([this](auto const&,auto const&){setRecentHidden(!ShowRecentItem().IsChecked());});
    HideRecentButton().Click([this](auto const&,auto const&){setRecentHidden(true);});
    RetryButton().Click([this](auto const&,auto const&) {
        auto* target=comparison_&&(!comparison_->error().empty()||comparison_->stalled())?comparison_.get():surface_;
        if(target->needsPassword())passwordDialog(target==comparison_.get());
        else {target->recoverGraphics();target->retry();}
    });
    CancelWorkButton().Click([this](auto const&,auto const&) {
        cancelWipe();
        auto* target=comparison_&&(!comparison_->error().empty()||comparison_->stalled())?comparison_.get():surface_;
        target->cancel();
    });
    initializeComparison();
    FileList().PreviewKeyDown([this](auto const&,KeyRoutedEventArgs const& e){if(e.Key()==VirtualKey::Space){quickLook(true);e.Handled(true);}});
    ContactSheet().PreviewKeyDown([this](auto const&,KeyRoutedEventArgs const& e){if(e.Key()==VirtualKey::Space){quickLook(true);e.Handled(true);}});
    FileList().CharacterReceived([this](auto const&,CharacterReceivedRoutedEventArgs const& e){if(e.Character()>32){filenameNavigate(e.Character(),false);e.Handled(true);}});
    ContactSheet().CharacterReceived([this](auto const&,CharacterReceivedRoutedEventArgs const& e){if(e.Character()>32){filenameNavigate(e.Character(),true);e.Handled(true);}});
    ContactSheet().SelectionChanged([this](auto const&,auto const&){if(!updating_)fileTimer_.Start();});
    ContactSheet().ItemClick([this](auto const&,ItemClickEventArgs const& e){open(scout::joinPath(folder_,unbox_value<hstring>(e.ClickedItem()).c_str()));dismissFileOverlay();});
    auto bindBrowserContext=[this](ListViewBase const& list) {
        list.RightTapped([this,list](auto const&,RightTappedRoutedEventArgs const& e) {
            auto src=e.OriginalSource().try_as<FrameworkElement>();
            hstring name;
            while(src&&src!=list) {
                if(auto text=src.DataContext().try_as<Windows::Foundation::IPropertyValue>()) {
                    name=unbox_value_or<hstring>(src.DataContext(),L"");
                    if(!name.empty())break;
                }
                src=VisualTreeHelper::GetParent(src).try_as<FrameworkElement>();
            }
            if(name.empty())return;
            showFileContextMenu(list,e.GetPosition(list),scout::joinPath(folder_,name.c_str()));
            e.Handled(true);
        });
        list.PointerPressed([this,list](auto const&,PointerRoutedEventArgs const& e) {
            auto pt=e.GetCurrentPoint(list);
            if(!pt.Properties().IsMiddleButtonPressed())return;
            auto src=e.OriginalSource().try_as<FrameworkElement>();
            hstring name;
            while(src&&src!=list) {
                if(auto text=src.DataContext().try_as<Windows::Foundation::IPropertyValue>()) {
                    name=unbox_value_or<hstring>(src.DataContext(),L"");
                    if(!name.empty())break;
                }
                src=VisualTreeHelper::GetParent(src).try_as<FrameworkElement>();
            }
            if(name.empty())return;
            fileTimer_.Stop();
            openInNewTab(scout::joinPath(folder_,name.c_str()));
            dismissFileOverlay();
            e.Handled(true);
        });
    };
    bindBrowserContext(FileList());
    bindBrowserContext(ContactSheet());
    ContactSheetItem().Click([this](auto const&,auto const&){
        const bool on=ContactSheetItem().IsChecked();ContactSheet().Visibility(on?Visibility::Visible:Visibility::Collapsed);FileList().Visibility(on?Visibility::Collapsed:Visibility::Visible);
        if(on){setSidebarTab(0);if(!thumbnails_)thumbnails_=std::make_unique<scout::Renderer>(hwnd_);ContactSheet().ItemsSource(make<xsf::FileItems>(files_));}
        else {thumbnailQueue_.clear();thumbnailViews_.clear();thumbnailCache_.clear();thumbnailLru_.clear();thumbnailFailures_.clear();thumbnailFailureOrder_.clear();thumbnailActive_.clear();thumbnails_.reset();ContactSheet().ItemsSource(nullptr);}
    });
    ContactSheet().ContainerContentChanging([this](auto const&,ContainerContentChangingEventArgs const& e){
        if(e.Phase()==0&&!e.InRecycleQueue()) {
            e.RegisterUpdateCallback([this](auto const&,ContainerContentChangingEventArgs const& next){updateContactCard(next);});
            return;
        }
        updateContactCard(e);
    });
}
void MainWindow::showFileContextMenu(FrameworkElement const& target, Windows::Foundation::Point const& pos, std::wstring const& filePath) {
    MenuFlyout menu;
    MenuFlyoutItem openItem; openItem.Text(L"Open");
    openItem.Click([this,filePath](auto const&,auto const&){fileTimer_.Stop();open(filePath);dismissFileOverlay();});
    MenuFlyoutItem openTabItem; openTabItem.Text(L"Open in new tab");
    openTabItem.Click([this,filePath](auto const&,auto const&){fileTimer_.Stop();openInNewTab(filePath);dismissFileOverlay();});
    MenuFlyoutItem compareItem; compareItem.Text(L"Compare with current PDF");
    compareItem.IsEnabled(surface_&&surface_->count()>0);
    compareItem.Click([this,filePath](auto const&,auto const&){compareFile(filePath);dismissFileOverlay();});
    menu.Items().Append(openItem);
    menu.Items().Append(openTabItem);
    menu.Items().Append(MenuFlyoutSeparator{});
    menu.Items().Append(compareItem);
    FlyoutShowOptions opts; opts.Position(pos);
    menu.ShowAt(target,opts);
}
void MainWindow::updatePageTextDemand() {
    if(!surface_)return;
    const bool demand=SelectTextItem().IsChecked()||PageReader().Visibility()==Visibility::Visible;
    surface_->enablePageText(demand);
    CanvasCursorHost().SetCursorShape(SelectTextItem().IsChecked()?2:0);
}
void MainWindow::updateCanvasCursor(double dipX, double dipY, bool exited) {
    if(stopped_||!surface_)return;
    auto setTip = [&](const std::wstring& tip) {
        if (tip != hoveredTooltip_) {
            hoveredTooltip_ = tip;
            ToolTipService::SetToolTip(CanvasCursorHost(), tip.empty() ? nullptr : box_value(tip));
        }
    };
    if(exited) {
        CanvasCursorHost().SetCursorShape(0);
        hoveredLink_ = -1; hoveredExternalUrl_.clear();
        setTip(L"");
        return;
    }
    if(snapshotMode_||snapshotDragging_) {
        CanvasCursorHost().SetCursorShape(2);
        hoveredLink_ = -1; hoveredExternalUrl_.clear();
        setTip(L"Drag to copy a crisp image region (Esc to cancel)");
        return;
    }
    if(SelectTextItem().IsChecked()||selectionDragging_) {
        CanvasCursorHost().SetCursorShape(2);
        hoveredLink_ = -1; hoveredExternalUrl_.clear();
        setTip(L"");
        return;
    }
    if(panning_||mouseDragging_) {
        CanvasCursorHost().SetCursorShape(3);
        hoveredLink_ = -1; hoveredExternalUrl_.clear();
        setTip(L"");
        return;
    }
    const double px = dipX * surface_->dpi(), py = dipY * surface_->dpi();
    const int target = surface_->linkAt(px, py);
    if (target >= 0) {
        CanvasCursorHost().SetCursorShape(1);
        hoveredLink_ = target; hoveredExternalUrl_.clear();
        setTip(L"Go to page " + std::to_wstring(target + 1));
        return;
    }
    hoveredLink_ = -1;
    const auto ext = surface_->externalLinkAt(px, py);
    if (!ext.empty()) {
        CanvasCursorHost().SetCursorShape(1);
        hoveredExternalUrl_ = ext;
        const std::wstring preview = ext.size() > 96 ? ext.substr(0, 93) + L"..." : ext;
        setTip(L"External link (click to confirm): " + preview);
        return;
    }
    hoveredExternalUrl_.clear();
    if (auto annot = surface_->annotationAt(px, py)) {
        CanvasCursorHost().SetCursorShape(0);
        std::wstring note = annot->author.empty() ? annot->contents : (annot->author + L": " + annot->contents);
        if (note.size() > 280) note = note.substr(0, 277) + L"...";
        setTip(note);
        return;
    }
    const bool overText = surface_->hitTextAt(px, py);
    CanvasCursorHost().SetCursorShape(overText ? 2 : 0);
    setTip(L"");
}
fire_and_forget MainWindow::confirmOpenExternalLink(std::wstring uri) {
    if (stopped_ || externalPromptShowing_ || !scout::isSafeExternalUrl(uri)) co_return;
    auto lifetime = get_strong();
    externalPromptShowing_ = true;
    ContentDialog dialog;
    dialog.XamlRoot(Root().XamlRoot());
    dialog.Title(box_value(L"Open external link?"));
    StackPanel body; body.Spacing(8);
    TextBlock desc;
    desc.Text(L"This PDF links to an external web address. XsfPDF never opens external links automatically.");
    desc.TextWrapping(TextWrapping::Wrap);
    TextBlock urlText;
    urlText.Text(uri);
    urlText.TextWrapping(TextWrapping::Wrap);
    urlText.IsTextSelectionEnabled(true);
    urlText.Foreground(Application::Current().Resources().Lookup(box_value(L"AccentTextFillColorPrimaryBrush")).try_as<Media::Brush>());
    body.Children().Append(desc);
    body.Children().Append(urlText);
    dialog.Content(body);
    dialog.PrimaryButtonText(L"Open in browser");
    dialog.SecondaryButtonText(L"Copy URL");
    dialog.CloseButtonText(L"Cancel");
    try {
        const auto res = co_await dialog.ShowAsync();
        if (res == ContentDialogResult::Primary && scout::isSafeExternalUrl(uri)) {
            ShellExecuteW(hwnd_, L"open", uri.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (res == ContentDialogResult::Secondary) {
            Windows::ApplicationModel::DataTransfer::DataPackage data;
            data.SetText(uri);
            Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(data);
            StatusText().Text(L"Copied link address.");
        }
    } catch (hresult_error const&) {}
    externalPromptShowing_ = false;
}
void MainWindow::copySnapshotToClipboard(const scout::RenderResult& result) {
    if (!result.message.empty() || result.pixels.empty() || result.width <= 0 || result.height <= 0) {
        StatusText().Text(result.message.empty() ? L"Snapshot failed." : result.message);
        return;
    }
    try {
        ::Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
        check_hresult(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)));
        ::Microsoft::WRL::ComPtr<IStream> memStream;
        check_hresult(CreateStreamOnHGlobal(nullptr, TRUE, &memStream));
        ::Microsoft::WRL::ComPtr<IWICBitmapEncoder> encoder;
        check_hresult(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder));
        check_hresult(encoder->Initialize(memStream.Get(), WICBitmapEncoderNoCache));
        ::Microsoft::WRL::ComPtr<IWICBitmapFrameEncode> frame;
        check_hresult(encoder->CreateNewFrame(&frame, nullptr));
        check_hresult(frame->Initialize(nullptr));
        check_hresult(frame->SetSize(static_cast<UINT>(result.width), static_cast<UINT>(result.height)));
        WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
        check_hresult(frame->SetPixelFormat(&fmt));
        check_hresult(frame->WritePixels(static_cast<UINT>(result.height), static_cast<UINT>(result.width * 4),
            static_cast<UINT>(result.pixels.size()), const_cast<BYTE*>(result.pixels.data())));
        check_hresult(frame->Commit());
        check_hresult(encoder->Commit());
        STATSTG stat{};
        check_hresult(memStream->Stat(&stat, STATFLAG_NONAME));
        LARGE_INTEGER zero{};
        check_hresult(memStream->Seek(zero, STREAM_SEEK_SET, nullptr));
        const uint32_t pngSize = static_cast<uint32_t>(stat.cbSize.QuadPart);
        std::vector<uint8_t> pngBytes(pngSize);
        ULONG readBytes = 0;
        check_hresult(memStream->Read(pngBytes.data(), pngSize, &readBytes));

        Windows::Storage::Streams::InMemoryRandomAccessStream ras;
        Windows::Storage::Streams::DataWriter writer(ras);
        writer.WriteBytes(pngBytes);
        writer.StoreAsync().get();
        writer.FlushAsync().get();
        writer.DetachStream();
        ras.Seek(0);

        Windows::ApplicationModel::DataTransfer::DataPackage pkg;
        pkg.SetBitmap(Windows::Storage::Streams::RandomAccessStreamReference::CreateFromStream(ras));
        Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(pkg);
        StatusText().Text(L"Copied " + std::to_wstring(result.width) + L" \x00D7 " + std::to_wstring(result.height) + L" px PNG snapshot to clipboard.");
    } catch (hresult_error const& e) {
        showError(L"Could not copy snapshot: " + std::wstring(e.message()));
    }
}
void MainWindow::toggleFind() {
    showFind(FindBar().Visibility()!=Visibility::Visible);
}
uint32_t MainWindow::currentSearchFlags() {
    uint32_t flags = 0;
    if (auto c = FindMatchCase().IsChecked(); c && c.Value()) flags |= scout::SearchMatchCase;
    if (auto w = FindWholeWord().IsChecked(); w && w.Value()) flags |= scout::SearchWholeWord;
    return flags;
}
void MainWindow::triggerSearch() {
    if (!surface_) return;
    surface_->find(FindBox().Text().c_str(), currentSearchFlags());
}
void MainWindow::updateContactCard(ContainerContentChangingEventArgs const& e) {
    const auto name=unbox_value_or<hstring>(e.Item(),L"");
    const auto path=scout::joinPath(folder_,name.c_str());
    auto root=e.ItemContainer().ContentTemplateRoot().try_as<FrameworkElement>();
    if(!root)return;
    auto image=root.FindName(L"FileThumbnail").try_as<Image>();if(!image)return;
    if(e.InRecycleQueue()){thumbnailViews_.erase(path);image.Source(nullptr);return;}
    thumbnailViews_[path]=image;
    if(auto it=thumbnailCache_.find(path);it!=thumbnailCache_.end()) {
        thumbnailLru_.splice(thumbnailLru_.begin(),thumbnailLru_,it->second.second);
        image.Source(it->second.first);
    } else {
        image.Source(nullptr);
        if(path!=thumbnailActive_&&std::find(thumbnailQueue_.begin(),thumbnailQueue_.end(),path)==thumbnailQueue_.end()&&thumbnailQueue_.size()<24) {
            auto origin=e.ItemContainer().TransformToVisual(ContactSheet()).TransformPoint({0,0});
            if(origin.Y>=0&&origin.Y<ContactSheet().ActualHeight())thumbnailQueue_.push_front(path);else thumbnailQueue_.push_back(path);
        }
        nextThumbnail();
    }
}
void MainWindow::refreshPageThumbnails(bool retry) {
    const bool loaded=surface_ && surface_->count()>0 && !surface_->fileChanged();
    const auto tab=loaded?tabs_[activeTab_]->id:0;
    const auto gen=loaded?surface_->generation():0;
    const int rotation=loaded?surface_->rotation():0;
    if(!retry && tab==pageThumbTabId_ && gen==pageThumbSourceGen_ && rotation==pageThumbRotation_)return;
    const bool keepFailure=!retry && loaded && tab==pageThumbTabId_ && gen==pageThumbSourceGen_ &&
        PageThumbRecovery().Visibility()==Visibility::Visible;
    pageThumbTabId_=tab; pageThumbSourceGen_=gen; pageThumbRotation_=rotation;
    ++pageThumbDocGen_;
    pageThumbReady_=false;
    pageThumbTimer_.Stop();
    for(auto const& [page,image]:pageThumbViews_)image.Source(nullptr);
    pageThumbQueue_.clear(); pageThumbViews_.clear(); pageThumbCache_.clear(); pageThumbLru_.clear();
    pageThumbActive_ = -1;
    if(keepFailure)return;
    PageThumbRecovery().Visibility(Visibility::Collapsed);
    if (!loaded) {
        pageThumbsDoc_.clear(); pageThumbsCount_ = 0;
        PageThumbsList().ItemsSource(nullptr);
        PagesHeader().Text(L"PAGES");
        if (pageThumbRenderer_) { pageThumbRenderer_->stop(); pageThumbRenderer_.reset(); }
        return;
    }
    pageThumbsDoc_ = surface_->path();
    pageThumbsCount_ = surface_->count();
    PagesHeader().Text(L"PAGES (" + std::to_wstring(pageThumbsCount_) + L")");
    if (!pageThumbRenderer_) pageThumbRenderer_ = std::make_unique<scout::Renderer>(hwnd_);
    pageThumbRenderer_->open(pageThumbDocGen_, pageThumbsDoc_);
    pageThumbTimer_.Start();
    PageThumbsList().ItemsSource(make<PageThumbSource>(static_cast<uint32_t>(pageThumbsCount_)));
}
void MainWindow::failPageThumbnails(std::wstring const& message) {
    pageThumbTimer_.Stop();
    ++pageThumbDocGen_;
    pageThumbRenderer_->cancel();
    pageThumbReady_=false; pageThumbActive_=-1; pageThumbQueue_.clear();
    PageThumbNotice().Text(message);
    PageThumbRecovery().Visibility(Visibility::Visible);
}
void MainWindow::updatePageThumbCard(ContainerContentChangingEventArgs const& e) {
    const int page = e.ItemIndex();
    auto root = e.ItemContainer().ContentTemplateRoot().try_as<FrameworkElement>();
    if (!root) return;
    auto image = root.FindName(L"PageThumbImage").try_as<Image>();
    if (!image) return;
    if (e.InRecycleQueue() || page < 0 || page >= pageThumbsCount_) {
        pageThumbViews_.erase(page); image.Source(nullptr); return;
    }
    pageThumbViews_[page] = image;
    if (auto it = pageThumbCache_.find(page); it != pageThumbCache_.end()) {
        pageThumbLru_.splice(pageThumbLru_.begin(), pageThumbLru_, it->second.second);
        image.Source(it->second.first);
    } else {
        image.Source(nullptr);
        if (page != pageThumbActive_ && std::find(pageThumbQueue_.begin(), pageThumbQueue_.end(), page) == pageThumbQueue_.end() && pageThumbQueue_.size() < 24) {
            pageThumbQueue_.push_back(page);
        }
        nextPageThumb();
    }
}
void MainWindow::nextPageThumb() {
    if (!pageThumbReady_ || pageThumbActive_ >= 0) return;
    while (!pageThumbQueue_.empty()) {
        const int p = pageThumbQueue_.front(); pageThumbQueue_.pop_front();
        if (!pageThumbViews_.contains(p) || pageThumbCache_.contains(p)) continue;
        pageThumbActive_ = p;
        pageThumbRenderer_->request({{p, -160, 0, 0, pageThumbRotation_}});
        pageThumbTimer_.Start();
        return;
    }
}
void MainWindow::receivePageThumbs() {
    if (!pageThumbRenderer_) return;
    for (auto& result : pageThumbRenderer_->drain()) {
        if (result.document != pageThumbDocGen_) continue;
        if (result.kind == scout::RenderResult::Kind::Opened) {
            pageThumbTimer_.Stop();
            pageThumbReady_=true;
            pageThumbRenderer_->budget(4 * scout::MiB);
            nextPageThumb();
        } else if (result.kind == scout::RenderResult::Kind::Tile && result.width > 0 && result.height > 0) {
            if(result.key.page!=pageThumbActive_ || result.key.rotation!=pageThumbRotation_)continue;
            pageThumbTimer_.Stop();
            Media::Imaging::WriteableBitmap bitmap(result.width, result.height);
            auto access = bitmap.PixelBuffer().as<::Windows::Storage::Streams::IBufferByteAccess>();
            unsigned char* pixels = nullptr; check_hresult(access->Buffer(&pixels));
            std::memcpy(pixels, result.pixels.data(), result.pixels.size());
            bitmap.Invalidate();
            const int p = result.key.page;
            if (auto it = pageThumbCache_.find(p); it != pageThumbCache_.end()) {
                it->second.first = bitmap;
                pageThumbLru_.splice(pageThumbLru_.begin(), pageThumbLru_, it->second.second);
            } else {
                while (pageThumbCache_.size() >= 32 && !pageThumbLru_.empty()) {
                    pageThumbCache_.erase(pageThumbLru_.back());
                    pageThumbLru_.pop_back();
                }
                pageThumbLru_.push_front(p);
                pageThumbCache_.emplace(p, std::make_pair(bitmap, pageThumbLru_.begin()));
            }
            if (auto it = pageThumbViews_.find(p); it != pageThumbViews_.end()) it->second.Source(bitmap);
            if (pageThumbActive_ == p) pageThumbActive_ = -1;
            nextPageThumb();
        } else if (result.kind == scout::RenderResult::Kind::Error || result.kind == scout::RenderResult::Kind::Password || result.kind == scout::RenderResult::Kind::WorkerFailed) {
            failPageThumbnails(result.kind==scout::RenderResult::Kind::Password
                ? L"Page thumbnails are unavailable for this password-protected PDF."
                : result.message.empty()?L"Could not load page thumbnails.":result.message);
        }
    }
}
void MainWindow::remember() {
    if(history_&&surface_&&surface_->count()&&!surface_->fileChanged()&&surface_->fileIdentity().valid()) {
        const auto state=surface_->readingState();
        if(!rememberedState_||rememberedPath_!=surface_->path()||*rememberedState_!=state) {
            history_->put(surface_->path(),state);historyDirty_=true;rememberedPath_=surface_->path();rememberedState_=state;
            if(activeTab_<tabs_.size()){tabs_[activeTab_]->rememberedPath=rememberedPath_;tabs_[activeTab_]->rememberedState=rememberedState_;}
        }
    }
}
void MainWindow::copyText() {
    ++copyRequests_;
    try {
        auto copied=surface_->copySelection([](const std::wstring& text){
            Windows::ApplicationModel::DataTransfer::DataPackage data;data.SetText(text);
            Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(data);
        });
        if(!copied){StatusText().Text(!surface_->count()||surface_->copyAllowed()?L"Select text on the page first.":L"Copying is not permitted by this PDF.");return;}
        ++copySucceeded_;
        StatusText().Text(L"Copied "+std::to_wstring(copied)+L" characters.");
    }catch(hresult_error const& e){showError(L"Could not copy text: "+std::wstring(e.message()));}
}
void MainWindow::selectAllText() {
    if(!surface_||!surface_->count())return;
    if(!surface_->copyAllowed()){StatusText().Text(L"Copying is not permitted by this PDF.");return;}
    surface_->selectAll();
    StatusText().Text(L"Selected all text on page "+std::to_wstring(surface_->page()+1)+L".");
}
fire_and_forget MainWindow::showDocumentProperties() {
    if(stopped_||propertiesShowing_||!surface_||!surface_->count())co_return;
    auto lifetime=get_strong();
    propertiesShowing_=true;
    const auto path=surface_->path();
    const auto fileName=fs::path(path).filename().wstring();
    const auto folderPath=fs::path(path).parent_path().wstring();
    const auto meta=surface_->metadata();
    const int pageCount=surface_->count();
    const int currentPage=surface_->page()+1;
    const auto rawSize=surface_->currentRawPageSize();
    const int rot=surface_->rotation();
    uint64_t fileBytes=surface_->fileIdentity().size;
    if(!fileBytes) { std::error_code ec; fileBytes=fs::file_size(path,ec); if(ec)fileBytes=0; }
    const bool canCopy=surface_->copyAllowed();
    const auto printPerm=surface_->printPermission();

    Grid grid; grid.ColumnSpacing(16); grid.RowSpacing(8);
    ColumnDefinition labelCol, valCol;
    labelCol.Width(GridLength{130,GridUnitType::Pixel});
    valCol.Width(GridLength{1,GridUnitType::Star});
    grid.ColumnDefinitions().Append(labelCol); grid.ColumnDefinitions().Append(valCol);

    int row=0;
    auto addRow=[&](const std::wstring& label, const std::wstring& value) {
        RowDefinition rd; rd.Height(GridLength{0,GridUnitType::Auto});
        grid.RowDefinitions().Append(rd);
        TextBlock k; k.Text(label); k.FontWeight(Windows::UI::Text::FontWeights::SemiBold());
        k.Foreground(Application::Current().Resources().Lookup(box_value(L"TextFillColorSecondaryBrush")).try_as<Media::Brush>());
        Grid::SetRow(k,row); Grid::SetColumn(k,0);
        TextBlock v; v.Text(value.empty()?L"\x2014":value); v.TextWrapping(TextWrapping::Wrap); v.IsTextSelectionEnabled(true);
        Grid::SetRow(v,row); Grid::SetColumn(v,1);
        grid.Children().Append(k); grid.Children().Append(v);
        ++row;
    };
    addRow(L"File",fileName);
    addRow(L"Folder",folderPath);
    addRow(L"PDF version",meta.pdfVersion);
    addRow(L"Title",meta.title);
    addRow(L"Author",meta.author);
    addRow(L"Subject",meta.subject);
    addRow(L"Creator",meta.creator);
    addRow(L"Producer",meta.producer);
    addRow(L"Pages",std::to_wstring(pageCount)+L" (viewing page "+std::to_wstring(currentPage)+L")");
    addRow(L"Page size",formatPhysicalSize(rawSize,rot));
    addRow(L"File size",fileBytes?formatFileSize(fileBytes):L"Unknown");
    addRow(L"Copy text",canCopy?L"Allowed":L"Not permitted");
    addRow(L"Printing",printPerm==scout::PrintPermission::Full?L"Full quality":
        printPerm==scout::PrintPermission::Reduced?L"Reduced quality (up to 150 DPI)":L"Not permitted");

    ScrollViewer scroller; scroller.Content(grid); scroller.MaxHeight(420); scroller.MinWidth(440);
    ContentDialog dialog;
    dialog.XamlRoot(Root().XamlRoot());
    dialog.Title(box_value(L"Document properties"));
    Automation::AutomationProperties::SetAutomationId(dialog,L"DocumentPropertiesDialog");
    dialog.Content(scroller);
    dialog.CloseButtonText(L"Close");
    try { co_await dialog.ShowAsync(); } catch(hresult_error const&) {}
    propertiesShowing_=false;
}
void MainWindow::showFind(bool show) {
    findTimer_.Stop();FindBar().Visibility(show?Visibility::Visible:Visibility::Collapsed);
    if(show){
        if(!FindBox().Text().empty())triggerSearch();
        FindBox().Focus(FocusState::Keyboard);FindBox().SelectAll();
    }else{
        surface_->find(L"");FindResultsFlyout().Hide();updateSearchMarkers();CanvasFocus().Focus(FocusState::Keyboard);
    }
}
void MainWindow::updateSearchMarkers() {
    if (stopped_ || !surface_) return;
    const auto& groups = surface_->matches().groups();
    const uint64_t req = surface_->searchRequest();
    const double trackH = VerticalBar().ActualHeight();
    if (req == shownMarkerRequest_ && groups.size() == shownMarkerGroups_ && trackH==shownMarkerHeight_) return;
    shownMarkerRequest_ = req;
    shownMarkerGroups_ = groups.size();
    shownMarkerHeight_ = trackH;
    SearchMarkers().Children().Clear();
    const int totalPages = surface_->count();
    if (totalPages <= 0 || groups.empty() || trackH < 40.0) return;
    const double usableH = std::max(1.0, trackH - 32.0);
    SolidColorBrush tickBrush(Windows::UI::Color{220, 245, 158, 11});
    const size_t step = std::max<size_t>(1, groups.size() / 180);
    for (size_t i = 0; i < groups.size(); i += step) {
        const double frac = totalPages > 1 ? static_cast<double>(groups[i].page) / (totalPages - 1) : 0.5;
        winrt::Microsoft::UI::Xaml::Shapes::Rectangle tick;
        tick.Width(4); tick.Height(3); tick.RadiusX(1); tick.RadiusY(1);
        tick.Fill(tickBrush);
        Canvas::SetTop(tick, 16.0 + frac * usableH);
        SearchMarkers().Children().Append(tick);
    }
}
void MainWindow::updateFindResults() {
    auto syncTree = [&](TreeView const& tree, uint64_t& shownReq, bool active) {
        if (!active) return;
        auto roots = tree.RootNodes();
        if (shownReq != surface_->searchRequest()) { roots.Clear(); shownReq = surface_->searchRequest(); }
        const auto& matches = surface_->matches();
        auto& groups = matches.groups();
        for (size_t i = roots.Size(); i < groups.size(); ++i) {
            const auto& g = groups[i]; TreeViewNode node;
            if (g.count == 1) {
                const auto& snip = matches.snippet(g.first);
                node.Content(box_value(snip.empty()
                    ? L"Page " + std::to_wstring(g.page + 1) + L": 1 match"
                    : L"Page " + std::to_wstring(g.page + 1) + L": " + snip));
                node.HasUnrealizedChildren(false);
            } else {
                node.Content(box_value(L"Page " + std::to_wstring(g.page + 1) + L": " + std::to_wstring(g.count) + L" matches"));
                node.HasUnrealizedChildren(true);
            }
            roots.Append(node);
        }
    };
    syncTree(FindResults(), shownFindRequest_, resultsOpen_);
    syncTree(DockedSearchTree(), shownDockedFindRequest_, sidebarTab_ == 3);
    if (sidebarTab_ == 3) {
        const int total = surface_->matches().size();
        DockedSearchSummary().Text(total > 0 ? L"SEARCH RESULTS (" + std::to_wstring(total) + L")" : L"SEARCH RESULTS");
    }
    updateSearchMarkers();
}
void MainWindow::showPageReader(bool show) {
    PageReader().Visibility(show?Visibility::Visible:Visibility::Collapsed);
    updatePageTextDemand();
    if(show){updatePageReader();AccessiblePageText().Focus(FocusState::Keyboard);}
    else {AccessiblePageText().Text(L"");PageLinks().ItemsSource(nullptr);CanvasFocus().Focus(FocusState::Keyboard);}
}
void MainWindow::updatePageReader() {
    if(stopped_||PageReader().Visibility()!=Visibility::Visible)return;
    const auto& page=surface_->pageText();
    auto title=surface_->count()?L"Page "+std::to_wstring(surface_->page()+1)+L" of "+std::to_wstring(surface_->count()):L"Page text";
    PageReaderTitle().Text(title);Automation::AutomationProperties::SetName(AccessiblePageText(),title+L", page text");
    std::wstring text;
    if(page.ready()){
        text=page.pageString();if(text.empty())text=page.message();
    }else if(!surface_->error().empty())text=surface_->error();
    else if(surface_->loading())text=L"Opening PDF...";
    else if(!surface_->count())text=L"No document is open.";
    else text=page.page()<0?L"Page text unavailable.":L"Loading page text...";
    AccessiblePageText().Text(text);AccessiblePageText().Select(0,0);
    std::vector<Windows::Foundation::IInspectable> links;
    const auto req=page.ready()?page.request():page.linksRequest();
    for(const auto& link:page.links())
        links.push_back(make<PageLinkRow>(req,links.size(),link.target));
    PageLinks().ItemsSource(single_threaded_vector<Windows::Foundation::IInspectable>(std::move(links)));
    PageLinks().Visibility(page.links().empty()?Visibility::Collapsed:Visibility::Visible);
}
void MainWindow::PageLinkClicked(Windows::Foundation::IInspectable const& sender,RoutedEventArgs const&) {
    auto item=sender.as<HyperlinkButton>().DataContext().try_as<Windows::Foundation::IStringable>();
    if(PageReader().Visibility()!=Visibility::Visible||!item)return;
    auto row=get_self<PageLinkRow>(item);
    if(surface_->invokeLink(row->request,row->index))AccessiblePageText().Focus(FocusState::Keyboard);
}
void MainWindow::quickLook(bool expand) {
    if(expand) {
        quickLookContact_=ContactSheetItem().IsChecked();
        fileTimer_.Stop();int index=quickLookContact_?ContactSheet().SelectedIndex():FileList().SelectedIndex();
        if(index>=0&&index<static_cast<int>(files_->size())&&surface_->path()!=scout::joinPath(folder_,(*files_)[index].name))open(scout::joinPath(folder_,(*files_)[index].name));
        quickLook_=true;quickLookCompact_=compact_;quickLookSidebar_=BrowserSplit().IsPaneOpen();
        BrowserSplit().IsPaneOpen(false);CanvasFocus().Focus(FocusState::Keyboard);
    }else {
        fileTimer_.Stop();
        quickLook_=false;
        BrowserSplit().IsPaneOpen(quickLookCompact_==compact_?quickLookSidebar_:(!compact_&&widePaneOpen_));
        if(!BrowserSplit().IsPaneOpen())CanvasFocus().Focus(FocusState::Keyboard);
        else if(quickLookContact_)ContactSheet().Focus(FocusState::Keyboard);else FileList().Focus(FocusState::Keyboard);
    }
}
void MainWindow::filenameNavigate(wchar_t character,bool contact) {
    if(GetKeyState(VK_CONTROL)<0||GetKeyState(VK_MENU)<0)return;
    const auto now=GetTickCount64();if(now-filenamePrefixAt_>900)filenamePrefix_.clear();
    filenamePrefixAt_=now;filenamePrefix_+=character;
    for(size_t i=0;i<files_->size();++i)
        if(_wcsnicmp((*files_)[i].name.c_str(),filenamePrefix_.c_str(),filenamePrefix_.size())==0) {
            if(contact){ContactSheet().SelectedIndex(static_cast<int>(i));ContactSheet().ScrollIntoView(ContactSheet().SelectedItem());}
            else {FileList().SelectedIndex(static_cast<int>(i));FileList().ScrollIntoView(FileList().SelectedItem());}
            return;
        }
    StatusText().Text(L"No PDF filename starts with that prefix.");
}
void MainWindow::populateOutlineTree() {
    OutlineTree().RootNodes().Clear();
    outlineNodePages_.clear();
    if (shownOutline_.empty()) {
        OutlineEmptyText().Visibility(Visibility::Visible);
        return;
    }
    OutlineEmptyText().Visibility(Visibility::Collapsed);
    std::vector<std::pair<int, TreeViewNode>> stack;
    for (const auto& entry : shownOutline_) {
        TreeViewNode node;
        node.Content(box_value(entry.title));
        node.IsExpanded(entry.depth < 1);
        outlineNodePages_.emplace(node, entry.page);
        while (!stack.empty() && stack.back().first >= entry.depth) stack.pop_back();
        if (stack.empty()) OutlineTree().RootNodes().Append(node);
        else stack.back().second.Children().Append(node);
        stack.emplace_back(entry.depth, node);
    }
}
void MainWindow::showOutline() {
    if (!BrowserSplit().IsPaneOpen()) toggleSidebar();
    if (sidebarTab_ == 1) {
        setSidebarTab(0);
        return;
    }
    setSidebarTab(1);
    if (surface_ && surface_->count() > 0) {
        if (activeTab_ < tabs_.size()) tabs_[activeTab_]->outlineRequested = true;
        surface_->requestOutline();
    }
}
fire_and_forget MainWindow::passwordDialog(bool comparison) {
    if(passwordShowing_)co_return;
    auto lifetime=get_strong();passwordShowing_=true;
    auto* target=comparison?comparison_.get():surface_;
    if(!target){passwordShowing_=false;co_return;}
    const std::wstring path=target->path();
    PasswordBox password;password.PlaceholderText(L"PDF password");password.MaxLength(256);
    ContentDialog dialog;dialog.XamlRoot(Root().XamlRoot());dialog.Title(box_value(comparison?L"Unlock comparison PDF":L"Unlock PDF"));
    StackPanel content;content.Spacing(12);TextBlock message;message.Text(target->error());message.TextWrapping(TextWrapping::Wrap);content.Children().Append(message);content.Children().Append(password);
    dialog.Content(content);dialog.PrimaryButtonText(L"Unlock");dialog.CloseButtonText(L"Cancel");
    try {
        const auto answer=co_await dialog.ShowAsync();passwordShowing_=false;
        target=comparison?comparison_.get():surface_;
        if(!target||target->path()!=path)co_return;
        if(answer==ContentDialogResult::Primary) {
            auto secret=scout::utf8(password.Password().c_str());password.Password(L"");target->retry(secret);SecureZeroMemory(secret.data(),secret.size());
        }else {password.Password(L"");target->cancel();}
    }catch(hresult_error const& e){passwordShowing_=false;showError(e.message().c_str());}
}
void MainWindow::updateReader() {
    if(readerUpdating_||stopped_||!surface_)return;readerUpdating_=true;
    updatePrinting();
    const auto& matches=surface_->matches();
    std::wstring findStatus=matches.active()<0?std::to_wstring(matches.size())+(matches.size()==1?L" match":L" matches"):
        std::to_wstring(matches.active()+1)+L" of "+std::to_wstring(matches.size());
    if(surface_->searching())findStatus+=L" (searching...)";
    if(FindStatus().Text()!=findStatus)FindStatus().Text(findStatus);
    const bool hasMatches=matches.size()>0;
    if(FindJump().IsEnabled()!=hasMatches)FindJump().IsEnabled(hasMatches);
    updateFindResults();
    if(sidebarTab_==1&&shownOutline_.size()!=surface_->outline().size()) {
        shownOutline_=surface_->outline();
        if(activeTab_<tabs_.size())tabs_[activeTab_]->shownOutline=shownOutline_;
        populateOutlineTree();
        if(shownOutline_.empty())StatusText().Text(L"This PDF has no outline.");
    }
    if(!surface_->readerStatus().empty()&&StatusText().Text()!=surface_->readerStatus())StatusText().Text(surface_->readerStatus());
    if(comparison_&&activeTab_<tabs_.size()&&tabs_[activeTab_]->id==compareOwnerTabId_) {
        if(ComparePage().FocusState()==FocusState::Unfocused) {
            const auto pageText=std::to_wstring(comparison_->page()+1);
            if(ComparePage().Text()!=pageText)ComparePage().Text(pageText);
        }
        const auto countText=L"/ "+std::to_wstring(comparison_->count());
        if(CompareCount().Text()!=countText)CompareCount().Text(countText);
        auto scroll=[this](auto const& bar,double extent,double viewport,double offset) {
            const double maxVal=std::max(0.0,extent-viewport);
            if(bar.Maximum()!=maxVal)bar.Maximum(maxVal);
            if(bar.ViewportSize()!=viewport)bar.ViewportSize(viewport);
            bar.LargeChange(viewport*0.85);bar.SmallChange(48*comparison_->dpi());
            if(bar.Value()!=offset)bar.Value(offset);
            const bool en=maxVal>0;if(bar.IsEnabled()!=en)bar.IsEnabled(en);
        };
        scroll(CompareScroll(),comparison_->extentHeight(),comparison_->height(),comparison_->y());
        scroll(CompareHorizontal(),comparison_->extentWidth(),comparison_->width(),comparison_->x());
        if(!comparison_->error().empty())showError(L"Comparison: "+comparison_->error());
        if(comparison_->needsPassword()&&!passwordShowing_)passwordDialog(true);
    }
    if(surface_->stalled()||(comparison_&&comparison_->stalled()))showError(L"The PDF worker is still busy. You may wait, retry in a fresh worker, or cancel. This does not mean the PDF is corrupt.");
    if(surface_->needsPassword()&&!passwordShowing_)passwordDialog(false);
    readerUpdating_=false;
}
void MainWindow::nextThumbnail() {
    if(!thumbnails_||!thumbnailActive_.empty())return;
    while(!thumbnailQueue_.empty()) {
        auto path=thumbnailQueue_.front();thumbnailQueue_.pop_front();
        if(!thumbnailViews_.contains(path)||thumbnailCache_.contains(path)||thumbnailFailures_.contains(path))continue;
        thumbnailActive_=path;thumbnailStarted_=GetTickCount64();thumbnails_->open(++thumbnailGeneration_,path);return;
    }
    for(auto const& [path,image]:thumbnailViews_)if(!image.Source()&&!thumbnailFailures_.contains(path)&&!thumbnailCache_.contains(path)) {
        thumbnailActive_=path;thumbnailStarted_=GetTickCount64();thumbnails_->open(++thumbnailGeneration_,path);return;
    }
}
void MainWindow::receiveThumbnails() {
    if(!thumbnails_)return;
    for(auto& result:thumbnails_->drain()) {
        if(result.document!=thumbnailGeneration_)continue;
        if(result.kind==scout::RenderResult::Kind::Opened){
            thumbnails_->budget(4*scout::MiB);
            const int edge=static_cast<int>(std::clamp(std::sqrt(4.0*scout::MiB/4/std::max<size_t>(1,thumbnailViews_.size()+24)),32.0,192.0));
            thumbnails_->request({{0,-edge,0,0,0}});
        }
        else if(result.kind==scout::RenderResult::Kind::Tile) {
            Media::Imaging::WriteableBitmap bitmap(result.width,result.height);
            auto access=bitmap.PixelBuffer().as<::Windows::Storage::Streams::IBufferByteAccess>();unsigned char* pixels=nullptr;check_hresult(access->Buffer(&pixels));
            std::memcpy(pixels,result.pixels.data(),result.pixels.size());bitmap.Invalidate();
            if(auto it=thumbnailCache_.find(thumbnailActive_);it!=thumbnailCache_.end()) {
                it->second.first=bitmap;
                thumbnailLru_.splice(thumbnailLru_.begin(),thumbnailLru_,it->second.second);
            } else {
                while(thumbnailCache_.size()>=24&&!thumbnailLru_.empty()) {
                    thumbnailCache_.erase(thumbnailLru_.back());
                    thumbnailLru_.pop_back();
                }
                thumbnailLru_.push_front(thumbnailActive_);
                thumbnailCache_.emplace(thumbnailActive_,std::make_pair(bitmap,thumbnailLru_.begin()));
            }
            if(auto it=thumbnailViews_.find(thumbnailActive_);it!=thumbnailViews_.end())it->second.Source(bitmap);
            thumbnailActive_.clear();nextThumbnail();
        }else if(result.kind==scout::RenderResult::Kind::Error||result.kind==scout::RenderResult::Kind::Password||result.kind==scout::RenderResult::Kind::WorkerFailed) {
            if(auto it=thumbnailViews_.find(thumbnailActive_);it!=thumbnailViews_.end())ToolTipService::SetToolTip(it->second,box_value(result.message));
            if(thumbnailFailures_.insert(thumbnailActive_).second) {
                thumbnailFailureOrder_.push_back(thumbnailActive_);
                while(thumbnailFailureOrder_.size()>128){thumbnailFailures_.erase(thumbnailFailureOrder_.front());thumbnailFailureOrder_.pop_front();}
            }
            thumbnailActive_.clear();nextThumbnail();
        }
    }
}
}
