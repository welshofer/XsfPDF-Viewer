#include "pch.h"
#include "MainWindow.xaml.h"
#include "MainWindow.g.cpp"
#include "../src/gestures.h"
#include <cstdlib>

using namespace winrt;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using namespace winrt::Microsoft::UI::Xaml::Controls::Primitives;
using namespace winrt::Microsoft::UI::Xaml::Input;
using namespace winrt::Microsoft::UI::Xaml::Media;
using namespace winrt::Windows::System;
namespace fs = std::filesystem;
namespace winrt::XsfPDF::implementation {
namespace {
std::wstring formatCompactBytes(uint64_t bytes) {
    if (bytes < 1024) return std::to_wstring(bytes) + L" B";
    std::wostringstream out;
    out << std::fixed << std::setprecision(bytes < 10 * 1024 ? 1 : 0);
    if (bytes < 1024 * 1024) { out << (bytes / 1024.0) << L" KB"; return out.str(); }
    out << std::setprecision(1) << (bytes / (1024.0 * 1024.0)) << L" MB";
    return out.str();
}
}

MainWindow::MainWindow() {
    InitializeComponent();
    Title(L"XsfPDF");
    check_hresult(this->m_inner.as<IWindowNative>()->get_WindowHandle(&hwnd_));
    graphics_ = std::make_shared<xsf::SharedGraphics>();
    const UINT windowDpi=GetDpiForWindow(hwnd_);
    for(const auto type:{ICON_SMALL,ICON_BIG}) {
        const int size=GetSystemMetricsForDpi(type==ICON_SMALL?SM_CXSMICON:SM_CXICON,windowDpi);
        auto icon=reinterpret_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(101),IMAGE_ICON,size,size,LR_SHARED));
        if(icon)SendMessageW(hwnd_,WM_SETICON,type,reinterpret_cast<LPARAM>(icon));
        else OutputDebugStringW(L"XsfPDF: application icon could not be loaded.\n");
    }
    SetWindowSubclass(hwnd_, subclass, 1, reinterpret_cast<DWORD_PTR>(this));
    browser_ = std::make_unique<scout::BrowserWorker>(hwnd_);
    MONITORINFOEXW monitor{};monitor.cbSize=sizeof(monitor);
    if(GetMonitorInfoW(MonitorFromWindow(hwnd_,MONITOR_DEFAULTTONEAREST),&monitor)) {
        DEVMODEW mode{};mode.dmSize=sizeof(mode);
        if(EnumDisplaySettingsW(monitor.szDevice,ENUM_CURRENT_SETTINGS,&mode)&&mode.dmDisplayFrequency>1)
            refreshIntervalMs_=1000.0/mode.dmDisplayFrequency;
    }
    chromeTimer_=DispatcherQueue().CreateTimer();
    chromeTimer_.Interval(std::chrono::milliseconds(60));
    chromeTimer_.IsRepeating(false);
    chromeTimer_.Tick([this](auto const&,auto const&){syncInteractionChrome();});
    geomSaveTimer_=DispatcherQueue().CreateTimer();
    geomSaveTimer_.Interval(std::chrono::milliseconds(500));
    geomSaveTimer_.IsRepeating(false);
    geomSaveTimer_.Tick([this](auto const&,auto const&){if(!stopped_)saveSettings();});
    folderTimer_=DispatcherQueue().CreateTimer();
    folderTimer_.Interval(std::chrono::milliseconds(8));
    folderTimer_.Tick([this](auto const&,auto const&){appendFolderBatch();});
    fileTimer_ = DispatcherQueue().CreateTimer();
    fileTimer_.Interval(std::chrono::milliseconds(80)); fileTimer_.IsRepeating(false);
    fileTimer_.Tick([this](auto const&, auto const&) {
        const int index = ContactSheetItem().IsChecked()?ContactSheet().SelectedIndex():FileList().SelectedIndex();
        if (index >= 0 && index < static_cast<int>(files_->size())) open(scout::joinPath(folder_, (*files_)[index].name));
    });
    ExtendsContentIntoTitleBar(true);
    SetTitleBar(TitleDragRegion());
    RECT work{}; SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const double dpi = GetDpiForWindow(hwnd_) / 96.0;
    AppWindow().Resize({std::min<int>(work.right-work.left-60, static_cast<int>(1160*dpi)),
                       std::min<int>(work.bottom-work.top-60, static_cast<int>(790*dpi))});
    AppWindow().Closing([this](auto const&, auto const&) {
        if (fullscreen_) toggleFullscreen();
        saveSettings();
        saveSession();
    });
    initializeTabs();
    createTab(true);
    ErrorBar().Closed([this](auto const&, auto const&) {
        // Clearing lastShownError_ guarantees a manually dismissed warning can re-appear if it recurs.
        lastShownError_.clear();
    });
    OpenButton().Click([this](auto const&, auto const&) { choose(false); });
    EmptyOpenButton().Click([this](auto const&, auto const&) { choose(false); });
    FolderButton().Click([this](auto const&, auto const&) { choose(true); });
    RefreshButton().Click([this](auto const&, auto const&) { command(103); });
    UpButton().Click([this](auto const&, auto const&) { command(102); });
    SidebarToggle().Click([this](auto const&, auto const&) { toggleSidebar(); });
    NavFilesTab().Checked([this](auto const&, auto const&) { if (!updating_) setSidebarTab(0); });
    NavOutlineTab().Checked([this](auto const&, auto const&) { if (!updating_) setSidebarTab(1); });
    NavPagesTab().Checked([this](auto const&, auto const&) { if (!updating_) setSidebarTab(2); });
    NavSearchTab().Checked([this](auto const&, auto const&) { if (!updating_) setSidebarTab(3); });
    FolderBreadcrumb().ItemClicked([this](auto const&, BreadcrumbBarItemClickedEventArgs const& args) {
        const int idx = args.Index();
        if (idx >= 0 && static_cast<size_t>(idx) < breadcrumbPaths_.size()) {
            folder(breadcrumbPaths_[idx]);
        }
    });
    FileFilterBox().TextChanged([this](auto const&, auto const&) { applyFileFilterAndSort(); });
    SortByNameItem().Click([this](auto const&, auto const&) { fileSort_ = FileSort::Name; applyFileFilterAndSort(); });
    SortByDateItem().Click([this](auto const&, auto const&) { fileSort_ = FileSort::Date; applyFileFilterAndSort(); });
    SortBySizeItem().Click([this](auto const&, auto const&) { fileSort_ = FileSort::Size; applyFileFilterAndSort(); });
    FileList().ContainerContentChanging([this](auto const&, ContainerContentChangingEventArgs const& e) {
        if (e.InRecycleQueue()) return;
        auto root = e.ItemContainer().ContentTemplateRoot().try_as<FrameworkElement>();
        if (!root) return;
        auto lbl = root.FindName(L"FileSizeLabel").try_as<TextBlock>();
        if (!lbl) return;
        const int idx = e.ItemIndex();
        if (idx >= 0 && static_cast<size_t>(idx) < files_->size())
            lbl.Text(formatCompactBytes((*files_)[idx].bytes));
        else
            lbl.Text(L"");
    });
    BrowserSplit().RegisterPropertyChangedCallback(SplitView::IsPaneOpenProperty(),[this](auto const&,auto const&){updatePaneCommands();});
    BrowserSplit().PaneClosing([this](auto const&,auto const&) {
        if(focusWithin(FilePane())||focusWithin(SidebarDivider()))SidebarToggle().Focus(FocusState::Programmatic);
    });
    SidebarDivider().DragStarted([this](auto const&,DragStartedEventArgs const&) {
        sidebarDragStart_=sidebarWidth_;
    });
    SidebarDivider().DragDelta([this](auto const&,DragDeltaEventArgs const& e) {
        surface_->input();
        setSidebarWidth(BrowserSplit().OpenPaneLength()+e.HorizontalChange(),true);
    });
    SidebarDivider().DragCompleted([this](auto const&,DragCompletedEventArgs const& e) {
        if(e.Canceled())setSidebarWidth(sidebarDragStart_,true);
        saveSettings();
    });
    SidebarDivider().KeyDown([this](auto const&,KeyRoutedEventArgs const& e) {
        const auto key=e.Key();
        const double step=GetKeyState(VK_SHIFT)<0?4:16;
        if(key==VirtualKey::Left||key==VirtualKey::Right) {
            surface_->input();
            setSidebarWidth(BrowserSplit().OpenPaneLength()+(key==VirtualKey::Left?-step:step),true);
            e.Handled(true);
        } else if(key==VirtualKey::Home||key==VirtualKey::End) {
            setSidebarWidth(key==VirtualKey::Home?180:600,true);
            e.Handled(true);
        }
    });
    SidebarDivider().KeyUp([this](auto const&,KeyRoutedEventArgs const& e) {
        if(e.Key()==VirtualKey::Left||e.Key()==VirtualKey::Right||e.Key()==VirtualKey::Home||e.Key()==VirtualKey::End)
            saveSettings();
    });
    ThemeButton().Click([this](auto const&, auto const&) { toggleTheme(); });
    CloseButton().Click([this](auto const&, auto const&) { command(135); });
    CompactFind().Click([this](auto const&,auto const&){toggleFind();});
    CompactTheme().Click([this](auto const&,auto const&){toggleTheme();});
    CompactClose().Click([this](auto const&,auto const&){command(135);});
    PreviousButton().Click([this](auto const&, auto const&) { command(130); });
    NextButton().Click([this](auto const&, auto const&) { command(131); });
    ZoomOutButton().Click([this](auto const&, auto const&) {
        if (surface_) {
            if (!diagnostics_.empty()) surface_->setZoom(surface_->zoom() / 1.2);
            else surface_->smoothZoomBy(1.0 / 1.2);
        }
    });
    ZoomInButton().Click([this](auto const&, auto const&) {
        if (surface_) {
            if (!diagnostics_.empty()) surface_->setZoom(surface_->zoom() * 1.2);
            else surface_->smoothZoomBy(1.2);
        }
    });
    FitPageItem().Click([this](auto const&, auto const&) { command(122); });
    FitWidthItem().Click([this](auto const&, auto const&) { command(123); });
    ActualSizeItem().Click([this](auto const&, auto const&) { command(124); });
    DoubleSizeItem().Click([this](auto const&, auto const&) { surface_->setZoom(2); });
    PaperNormalItem().Click([this](auto const&, auto const&) { setPaperTheme(xsf::PaperTheme::Normal); });
    PaperSepiaItem().Click([this](auto const&, auto const&) { setPaperTheme(xsf::PaperTheme::Sepia); });
    PaperDarkItem().Click([this](auto const&, auto const&) { setPaperTheme(xsf::PaperTheme::Dark); });
    PaperMidnightItem().Click([this](auto const&, auto const&) { setPaperTheme(xsf::PaperTheme::Midnight); });
    FullscreenItem().Click([this](auto const&, auto const&) { toggleFullscreen(); });
    ExitFullscreenButton().Click([this](auto const&, auto const&) { toggleFullscreen(); });
    SelectToolButton().Click([this](auto const&, auto const&) {
        const bool on = SelectToolButton().IsChecked().Value();
        if (on && snapshotMode_) { snapshotMode_ = false; SnapshotToolButton().IsChecked(false); }
        SelectTextItem().IsChecked(on);
        if (!on && surface_) surface_->clearSelection();
        updatePageTextDemand();
    });
    SnapshotToolButton().Click([this](auto const&, auto const&) {
        snapshotMode_ = SnapshotToolButton().IsChecked().Value();
        if (snapshotMode_) {
            SelectTextItem().IsChecked(false);
            SelectToolButton().IsChecked(false);
            StatusText().Text(L"Drag a rectangle on the page to copy a crisp high-DPI image.");
        } else if (surface_) {
            surface_->setSnapshotMarquee(std::nullopt);
            StatusText().Text(L"Snapshot cancelled.");
        }
        updateCanvasCursor(0, 0, false);
    });
    SnapshotItem().Click([this](auto const&, auto const&) {
        snapshotMode_ = true;
        SnapshotToolButton().IsChecked(true);
        SelectTextItem().IsChecked(false);
        SelectToolButton().IsChecked(false);
        StatusText().Text(L"Drag a rectangle on the page to copy a crisp high-DPI image.");
    });
    const RadioButton modes[]{ViewSingle(),ViewScroll(),ViewTwoUp(),ViewGrid()};
    const RadioMenuFlyoutItem compactModes[]{CompactSingle(),CompactScroll(),CompactTwoUp(),CompactGrid()};
    for(int i=0;i<4;++i)compactModes[i].Click([this,i](auto const&,auto const&){command(110+i);});
    for(int i=0;i<4;++i)
        modes[i].Checked([this,i](auto const&,auto const&) {
            if(!updating_){if(comparison_)closeCompare();surface_->setMode(static_cast<scout::ViewMode>(i));}
        });
    PageBox().KeyDown([this](auto const&, KeyRoutedEventArgs const& e) {
        if (e.Key() == VirtualKey::Enter) { command(133); e.Handled(true); }
    });
    FolderPath().KeyDown([this](auto const&, KeyRoutedEventArgs const& e) {
        if (e.Key() == VirtualKey::Enter) { folder(FolderPath().Text().c_str()); e.Handled(true); }
    });
    FolderTree().Expanding([this](auto const&, TreeViewExpandingEventArgs const& e) {
        if(auto it=folderIds_.find(e.Node());it!=folderIds_.end())enumerate(it->second,false);
    });
    FolderTree().ItemInvoked([this](auto const&, TreeViewItemInvokedEventArgs const& e) {
        auto node = e.InvokedItem().try_as<TreeViewNode>();
        if(auto it=folderIds_.find(node);it!=folderIds_.end())enumerate(it->second,true);
    });
    FileList().SelectionChanged([this](auto const&, auto const&) { if (!updating_) fileTimer_.Start(); });
    FileList().ItemClick([this](auto const&, ItemClickEventArgs const& e) {
        fileTimer_.Stop();
        open(scout::joinPath(folder_, unbox_value<hstring>(e.ClickedItem()).c_str()));
        dismissFileOverlay();
    });
    VerticalBar().ValueChanged([this](auto const&,RangeBaseValueChangedEventArgs const& e) {
        if (!updating_ && surface_) surface_->pan(surface_->x(), e.NewValue());
    });
    HorizontalBar().ValueChanged([this](auto const&,RangeBaseValueChangedEventArgs const& e) {
        if (!updating_ && surface_) surface_->pan(e.NewValue(), surface_->y());
    });
    bindViewGestures(ComparePanel(),true);
    Root().KeyDown([this](auto const&, KeyRoutedEventArgs const& e) {
        if (e.Handled()) return;
        if (e.Key() == VirtualKey::Escape && snapshotMode_) {
            snapshotMode_ = snapshotDragging_ = false;
            SnapshotToolButton().IsChecked(false);
            if (surface_) surface_->setSnapshotMarquee(std::nullopt);
            e.Handled(true); return;
        }
        if (e.Key() == VirtualKey::Escape && fullscreen_) {
            toggleFullscreen(); e.Handled(true); return;
        }
        if(e.Key()==VirtualKey::Escape&&compact_&&BrowserSplit().IsPaneOpen()) {
            BrowserSplit().IsPaneOpen(false);SidebarToggle().Focus(FocusState::Keyboard);e.Handled(true);return;
        }
        const bool ctrl = GetKeyState(VK_CONTROL) < 0;
        const bool shift = GetKeyState(VK_SHIFT) < 0;
        const bool alt = GetKeyState(VK_MENU) < 0;
        auto source=e.OriginalSource().try_as<TextBox>();
        if(source && !ctrl && !alt && e.Key()!=VirtualKey::F9 && e.Key()!=VirtualKey::F5 && e.Key()!=VirtualKey::F11 && e.Key()!=VirtualKey::F3) return;
        if(!ctrl && !alt && e.Key()!=VirtualKey::F9 && e.Key()!=VirtualKey::F5 && e.Key()!=VirtualKey::F11 && e.Key()!=VirtualKey::F3) {
            auto focused=FocusManager::GetFocusedElement(Root().XamlRoot()).try_as<DependencyObject>();
            while(focused) {
                if(focused==FileList()||focused==ContactSheet()||focused==FolderTree()||focused==OutlineTree()||focused==PageThumbsList()||focused==DockedSearchTree()||focused==FindResults()||focused==PageReader())return;
                focused=VisualTreeHelper::GetParent(focused);
            }
        }
        if(key(e.Key(),ctrl,shift,alt)) e.Handled(true);
    });
    Root().ActualThemeChanged([this](auto const&, auto const&) {
        const bool dark=Root().ActualTheme()==ElementTheme::Dark;
        for(auto& tab:tabs_)tab->surface->setDark(dark);
        if(comparison_)comparison_->setDark(dark);
        AppWindow().TitleBar().ButtonForegroundColor(dark?Windows::UI::Color{255,255,255,255}:Windows::UI::Color{255,20,20,20});
        AppWindow().TitleBar().ButtonBackgroundColor(Windows::UI::Color{0,0,0,0});
        updateThemeGlyph();
        requestFrame();
    });
    Root().Loaded([this](auto const&, auto const&) {
        const bool dark=Root().ActualTheme()==ElementTheme::Dark;
        for(auto& tab:tabs_)tab->surface->setDark(dark);
        updateThemeGlyph();
        if(applySavedMaximize_){applySavedMaximize_=false;ShowWindow(hwnd_,SW_MAXIMIZE);}
        updateWindowLayout();
        resizeSurface(); refreshUi();
        // Pre-warm the primary sandboxed renderer asynchronously right after shell load so first PDF open is instant.
        DispatcherQueue().TryEnqueue([weak=get_weak()] {
            if (auto self = weak.get(); self && !self->stopped_ && self->surface_ && self->surface_->path().empty()) {
                self->surface_->prewarm();
            }
        });
    });
    Root().SizeChanged([this](auto const&,auto const&) { updateWindowLayout(); });
    VerticalBar().SizeChanged([this](auto const&,auto const&){updateSearchMarkers();});
    DocumentArea().DragOver([](auto const&, DragEventArgs const& e) {
        if(e.DataView().Contains(Windows::ApplicationModel::DataTransfer::StandardDataFormats::StorageItems()))
            e.AcceptedOperation(Windows::ApplicationModel::DataTransfer::DataPackageOperation::Copy);
    });
    DocumentArea().Drop([weak=get_weak()](auto const&, DragEventArgs const& e) -> fire_and_forget {
        auto target=weak;
        auto deferral=e.GetDeferral();
        try {
            auto items=co_await e.DataView().GetStorageItemsAsync();
            if(auto self=target.get();self&&items.Size()) {
                auto first=items.GetAt(0);
                if(first.IsOfType(Windows::Storage::StorageItemTypes::Folder))self->folder(first.Path().c_str());
                else {
                    self->folder(fs::path(first.Path().c_str()).parent_path().wstring());
                    self->open(first.Path().c_str());
                    for(uint32_t i=1;i<items.Size();++i) {
                        auto next=items.GetAt(i);
                        if(!next.IsOfType(Windows::Storage::StorageItemTypes::Folder))
                            self->openInNewTab(next.Path().c_str());
                    }
                }
            }
        } catch(hresult_error const& error) { if(auto self=target.get())self->showError(error.message().c_str()); }
        deferral.Complete();
    });
    Closed([this](auto const&, auto const&) { saveSettings(); saveSession(); stop(); });
    Activated([this](auto const&,WindowActivatedEventArgs const& e){
        if(e.WindowActivationState()!=WindowActivationState::Deactivated&&!stopped_) {
            updateRecent(true);
            if(surface_)surface_->onWindowActivated();
            if(comparison_)comparison_->onWindowActivated();
        }
    });
    wchar_t drives[512]{}; const DWORD n=GetLogicalDriveStringsW(512,drives);
    if(n && n<512) for(auto p=drives; *p; p+=wcslen(p)+1) addFolder(nullptr,p,p);
    int argc=0; auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    std::vector<std::wstring> initialPaths;
    for(int i=1;i<argc;++i) {
        if(wcscmp(argv[i],L"--diagnostics")==0 && i+1<argc) diagnostics_=argv[++i];
        else if(argv[i][0]!=L'-') initialPaths.emplace_back(argv[i]);
    }
    LocalFree(argv);
    if (!diagnostics_.empty() && surface_) surface_->setDiagnosticsMode(true);
    if(diagnostics_.empty()) singleInstance_.registerPrimary(hwnd_);
    loadSettings();
    applySavedGeometry();
    initializeReader();
    initializePrinting();
    if (!initialPaths.empty()) {
        for(size_t i=0;i<initialPaths.size();++i) {
            if(i==0) open(initialPaths[i]);
            else openInNewTab(initialPaths[i]);
        }
    } else if (diagnostics_.empty() && restoreSession_) {
        restoreSession();
    }
    refreshUi();
}
MainWindow::~MainWindow() { stop(); }
void MainWindow::stop() {
    if(stopped_)return; stopped_=true;
    singleInstance_.unregister();
    if(framePending_){CompositionTarget::Rendering(frameToken_);framePending_=false;}
    if(chromeTimer_)chromeTimer_.Stop();
    if(geomSaveTimer_)geomSaveTimer_.Stop();
    if(printProgress_) {
        printProgress_->source->close("Print cancelled because the window closed.");
        finishPrintThread();
        printProgress_.reset();
    }
    cancelWipe();
    remember();
    if(history_&&historyDirty_)try{history_->save();}catch(const std::exception& e){OutputDebugStringW(scout::wide(e.what()).c_str());}
    if(maintenanceTimer_)maintenanceTimer_.Stop();if(findTimer_)findTimer_.Stop();
    if(pageThumbTimer_)pageThumbTimer_.Stop();
    thumbnails_.reset();pageThumbRenderer_.reset();
    if(comparison_)comparison_->stop();comparison_.reset();
    if(frameTimer_)frameTimer_.Stop(); if(fileTimer_)fileTimer_.Stop();
    if(folderTimer_)folderTimer_.Stop();folderQueue_.clear();
    if(browser_)browser_->stop();
    for(auto& tab:tabs_)if(tab&&tab->surface)tab->surface->stop();
    tabs_.clear();surface_=nullptr;
    if(graphics_)graphics_->discard();
    if(hwnd_)RemoveWindowSubclass(hwnd_,subclass,1);
}
void MainWindow::updateThemeGlyph() {
    const bool dark = Root().ActualTheme() == ElementTheme::Dark;
    ThemeGlyph().Glyph(dark ? L"\xE706" : L"\xE708");
    ToolTipService::SetToolTip(ThemeButton(), box_value(dark ? L"Switch to light theme" : L"Switch to dark theme"));
}
void MainWindow::setPaperTheme(xsf::PaperTheme theme) {
    paperTheme_ = theme;
    PaperNormalItem().IsChecked(theme == xsf::PaperTheme::Normal);
    PaperSepiaItem().IsChecked(theme == xsf::PaperTheme::Sepia);
    PaperDarkItem().IsChecked(theme == xsf::PaperTheme::Dark);
    PaperMidnightItem().IsChecked(theme == xsf::PaperTheme::Midnight);
    for (auto& tab : tabs_) if (tab && tab->surface) tab->surface->setPaperTheme(theme);
    if (comparison_) comparison_->setPaperTheme(theme);
    saveSettings();
    requestFrame();
}
void MainWindow::toggleFullscreen() {
    fullscreen_ = !fullscreen_;
    if (fullscreen_) {
        preFullscreenSidebar_ = BrowserSplit().IsPaneOpen();
        if (BrowserSplit().IsPaneOpen()) BrowserSplit().IsPaneOpen(false);
        TitleRow().Height(GridLength{0, GridUnitType::Pixel});
        ToolbarRow().Height(GridLength{0, GridUnitType::Pixel});
        StatusRow().Height(GridLength{0, GridUnitType::Pixel});
        DocumentTabs().Visibility(Visibility::Collapsed);
        ToolbarHost().Visibility(Visibility::Collapsed);
        StatusBar().Visibility(Visibility::Collapsed);
        ExitFullscreenButton().Visibility(Visibility::Visible);
        AppWindow().SetPresenter(Microsoft::UI::Windowing::AppWindowPresenterKind::FullScreen);
    } else {
        AppWindow().SetPresenter(Microsoft::UI::Windowing::AppWindowPresenterKind::Overlapped);
        TitleRow().Height(GridLength{42, GridUnitType::Pixel});
        ToolbarRow().Height(GridLength{0, GridUnitType::Auto});
        StatusRow().Height(GridLength{28, GridUnitType::Pixel});
        DocumentTabs().Visibility(Visibility::Visible);
        ToolbarHost().Visibility(Visibility::Visible);
        StatusBar().Visibility(Visibility::Visible);
        ExitFullscreenButton().Visibility(Visibility::Collapsed);
        if (!compact_ && preFullscreenSidebar_) BrowserSplit().IsPaneOpen(true);
    }
    updatePaneCommands();
    resizeSurface();
    requestFrame();
}
void MainWindow::setSidebarTab(int tab) {
    sidebarTab_ = std::clamp(tab, 0, 3);
    updating_ = true;
    NavFilesTab().IsChecked(sidebarTab_ == 0);
    NavOutlineTab().IsChecked(sidebarTab_ == 1);
    NavPagesTab().IsChecked(sidebarTab_ == 2);
    NavSearchTab().IsChecked(sidebarTab_ == 3);
    updating_ = false;
    FilesView().Visibility(sidebarTab_ == 0 ? Visibility::Visible : Visibility::Collapsed);
    OutlineView().Visibility(sidebarTab_ == 1 ? Visibility::Visible : Visibility::Collapsed);
    PagesView().Visibility(sidebarTab_ == 2 ? Visibility::Visible : Visibility::Collapsed);
    SearchView().Visibility(sidebarTab_ == 3 ? Visibility::Visible : Visibility::Collapsed);
    if (sidebarTab_ == 1 && surface_ && surface_->count() > 0) {
        if (activeTab_ < tabs_.size() && !tabs_[activeTab_]->outlineRequested) {
            tabs_[activeTab_]->outlineRequested = true;
            surface_->requestOutline();
        }
        populateOutlineTree();
    } else if (sidebarTab_ == 2) {
        refreshPageThumbnails();
    } else if (sidebarTab_ == 3) {
        updateFindResults();
    }
}
void MainWindow::updateBreadcrumb() {
    breadcrumbPaths_.clear();
    std::vector<Windows::Foundation::IInspectable> crumbs;
    if (folder_.empty()) {
        crumbs.push_back(box_value(L"Files"));
    } else {
        fs::path p(folder_);
        std::vector<std::pair<std::wstring, std::wstring>> parts;
        while (!p.empty()) {
            std::wstring label = p.filename().wstring();
            if (label.empty()) label = p.wstring();
            parts.push_back({label, p.wstring()});
            auto parent = p.parent_path();
            if (parent == p) break;
            p = parent;
        }
        std::reverse(parts.begin(), parts.end());
        // Keep last 4 segments visible so breadcrumb stays compact inside the sidebar
        const size_t start = parts.size() > 4 ? parts.size() - 4 : 0;
        for (size_t i = start; i < parts.size(); ++i) {
            crumbs.push_back(box_value(parts[i].first));
            breadcrumbPaths_.push_back(parts[i].second);
        }
    }
    FolderBreadcrumb().ItemsSource(single_threaded_vector<Windows::Foundation::IInspectable>(std::move(crumbs)));
}
void MainWindow::applyFileFilterAndSort() {
    std::vector<scout::FileEntry> list = allFiles_ ? *allFiles_ : std::vector<scout::FileEntry>{};
    std::wstring filter = FileFilterBox().Text().c_str();
    while (!filter.empty() && filter.front() == L' ') filter.erase(filter.begin());
    while (!filter.empty() && filter.back() == L' ') filter.pop_back();
    if (!filter.empty()) {
        std::wstring lowerFilter = filter;
        for (auto& ch : lowerFilter) ch = static_cast<wchar_t>(towlower(ch));
        std::erase_if(list, [&](const scout::FileEntry& e) {
            std::wstring lowerName = e.name;
            for (auto& ch : lowerName) ch = static_cast<wchar_t>(towlower(ch));
            return lowerName.find(lowerFilter) == std::wstring::npos;
        });
    }
    if (fileSort_ == FileSort::Name) {
        std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0; });
    } else if (fileSort_ == FileSort::Date) {
        std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) {
            return a.modified != b.modified ? a.modified > b.modified : StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
        });
    } else if (fileSort_ == FileSort::Size) {
        std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) {
            return a.bytes != b.bytes ? a.bytes > b.bytes : StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
        });
    }
    files_ = std::make_shared<const std::vector<scout::FileEntry>>(std::move(list));
    updating_ = true;
    FileList().ItemsSource(make<xsf::FileItems>(files_));
    if (ContactSheetItem().IsChecked()) ContactSheet().ItemsSource(make<xsf::FileItems>(files_));
    updating_ = false;
    FileCount().Text(std::to_wstring(files_->size()));
}
void MainWindow::initializeTabs() {
    DocumentTabs().AddTabButtonClick([this](auto const&,auto const&) { createTab(true); });
    DocumentTabs().TabCloseRequested([this](auto const&,TabViewTabCloseRequestedEventArgs const& args) {
        uint32_t idx=0;
        if(DocumentTabs().TabItems().IndexOf(args.Tab(),idx)) closeTab(idx);
    });
    DocumentTabs().SelectionChanged([this](auto const&,SelectionChangedEventArgs const&) {
        if(tabSwitching_||stopped_)return;
        syncTabOrder();
        const int idx=DocumentTabs().SelectedIndex();
        if(idx>=0&&static_cast<size_t>(idx)<tabs_.size()&&static_cast<size_t>(idx)!=activeTab_)
            selectTab(static_cast<size_t>(idx));
    });
    DocumentTabs().TabItemsChanged([this](auto const&,auto const&) {
        if(!tabSwitching_&&!stopped_) syncTabOrder();
    });
}
void MainWindow::syncTabOrder() {
    auto items=DocumentTabs().TabItems();
    if(items.Size()!=tabs_.size())return;
    std::vector<std::unique_ptr<DocumentTab>> reordered;
    reordered.reserve(tabs_.size());
    const uint64_t activeId=activeTab_<tabs_.size()?tabs_[activeTab_]->id:0;
    for(uint32_t i=0;i<items.Size();++i) {
        auto tabItem=items.GetAt(i).try_as<TabViewItem>();
        auto it=std::find_if(tabs_.begin(),tabs_.end(),[&](auto const& t){return t&&t->item==tabItem;});
        if(it==tabs_.end())return;
        reordered.push_back(std::move(*it));
    }
    tabs_=std::move(reordered);
    for(size_t i=0;i<tabs_.size();++i)if(tabs_[i]->id==activeId){activeTab_=i;break;}
}
void MainWindow::updateTabHeader(size_t index) {
    if(stopped_||index>=tabs_.size())return;
    auto& tab=*tabs_[index];
    const auto& path=tab.surface->path();
    const std::wstring header=path.empty()?L"New tab":fs::path(path).filename().wstring();
    if(unbox_value_or<hstring>(tab.item.Header(),L"")!=header) tab.item.Header(box_value(header));
    ToolTipService::SetToolTip(tab.item,box_value(path.empty()?L"New tab (Ctrl+T)":path));
}
void MainWindow::showTabContextMenu(TabViewItem const& tabItem, uint64_t tabId) {
    size_t idx = tabs_.size();
    for (size_t i = 0; i < tabs_.size(); ++i) if (tabs_[i]->id == tabId) { idx = i; break; }
    if (idx >= tabs_.size()) return;
    const std::wstring path = tabs_[idx]->surface->path();
    MenuFlyout menu;
    MenuFlyoutItem closeOne; closeOne.Text(L"Close tab");
    closeOne.Click([this, tabId](auto const&, auto const&) {
        for (size_t i = 0; i < tabs_.size(); ++i) if (tabs_[i]->id == tabId) { closeTab(i); break; }
    });
    MenuFlyoutItem closeOthers; closeOthers.Text(L"Close other tabs");
    closeOthers.IsEnabled(tabs_.size() > 1);
    closeOthers.Click([this, tabId](auto const&, auto const&) {
        for (size_t i = 0; i < tabs_.size(); ++i) if (tabs_[i]->id == tabId) { closeOtherTabs(i); break; }
    });
    MenuFlyoutItem closeRight; closeRight.Text(L"Close tabs to the right");
    closeRight.IsEnabled(idx + 1 < tabs_.size());
    closeRight.Click([this, tabId](auto const&, auto const&) {
        for (size_t i = 0; i < tabs_.size(); ++i) if (tabs_[i]->id == tabId) { closeTabsToRight(i); break; }
    });
    MenuFlyoutItem reopenItem; reopenItem.Text(L"Reopen closed tab");
    reopenItem.IsEnabled(!closedTabHistory_.empty());
    reopenItem.Click([this](auto const&, auto const&) { reopenClosedTab(); });
    menu.Items().Append(closeOne);
    menu.Items().Append(closeOthers);
    menu.Items().Append(closeRight);
    menu.Items().Append(reopenItem);
    if (!path.empty()) {
        menu.Items().Append(MenuFlyoutSeparator{});
        MenuFlyoutItem copyPath; copyPath.Text(L"Copy file path");
        copyPath.Click([this, path](auto const&, auto const&) {
            Windows::ApplicationModel::DataTransfer::DataPackage data;
            data.SetText(path);
            Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(data);
            StatusText().Text(L"Copied file path.");
        });
        MenuFlyoutItem reveal; reveal.Text(L"Show in Explorer");
        reveal.Click([path](auto const&, auto const&) {
            std::wstring arg = L"/select,\"" + path + L"\"";
            ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
        });
        menu.Items().Append(copyPath);
        menu.Items().Append(reveal);
        if (idx != activeTab_ && surface_ && surface_->count() > 0) {
            MenuFlyoutItem cmp; cmp.Text(L"Compare with active tab");
            cmp.Click([this, path](auto const&, auto const&) { compareFile(path); });
            menu.Items().Append(cmp);
        }
    }
    menu.ShowAt(tabItem);
}
void MainWindow::closeOtherTabs(size_t keepIndex) {
    if (keepIndex >= tabs_.size()) return;
    const uint64_t keepId = tabs_[keepIndex]->id;
    for (size_t i = tabs_.size(); i-- > 0; ) {
        if (tabs_[i]->id != keepId) closeTab(i);
    }
}
void MainWindow::closeTabsToRight(size_t fromIndex) {
    while (tabs_.size() > fromIndex + 1) closeTab(tabs_.size() - 1);
}
void MainWindow::reopenClosedTab() {
    if (closedTabHistory_.empty()) return;
    std::wstring path = std::move(closedTabHistory_.back());
    closedTabHistory_.pop_back();
    openInNewTab(path);
}
void MainWindow::updateBudgets() {
    size_t activeSurfaces=0;
    for(auto const& t:tabs_)if(t&&t->surface&&t->surface->count()>0)++activeSurfaces;
    if(comparison_)++activeSurfaces;
    const size_t divisor=std::max<size_t>(1,activeSurfaces);
    const auto limit=std::max<size_t>(4*scout::MiB,budget_.pixelBytes()/divisor);
    if(limit!=appliedBudget_) {
        appliedBudget_=limit;
        for(auto const& t:tabs_)if(t&&t->surface)t->surface->setBudget(limit);
        if(comparison_)comparison_->setBudget(limit);
    }
}
void MainWindow::bindSurfacePanel(const SwapChainPanel& panel) {
    panel.SizeChanged([this](auto const&,auto const&){resizeSurface();});
    panel.CompositionScaleChanged([this](auto const&,auto const&){resizeSurface();});
    bindViewGestures(panel,false);
    panel.PointerPressed([this,panel](auto const&,PointerRoutedEventArgs const& e) {
        if(!surface_||e.Pointer().PointerDeviceType()==Microsoft::UI::Input::PointerDeviceType::Touch)return;
        auto point=e.GetCurrentPoint(panel); auto position=point.Position();
        auto props=point.Properties();
        if(props.IsXButton1Pressed()){surface_->back();e.Handled(true);return;}
        if(props.IsXButton2Pressed()){surface_->forward();e.Handled(true);return;}
        if(props.IsRightButtonPressed()) {
            contextExternalUrl_=surface_->externalLinkAt(position.X*surface_->dpi(),position.Y*surface_->dpi());
            return;
        }
        if(!props.IsLeftButtonPressed()&&!props.IsMiddleButtonPressed())return;
        CanvasFocus().Focus(FocusState::Pointer);
        if(snapshotMode_&&props.IsLeftButtonPressed()) {
            snapshotDragging_=true;
            snapshotStart_=position;
            panel.CapturePointer(e.Pointer());
            const float px=static_cast<float>(position.X*surface_->dpi()), py=static_cast<float>(position.Y*surface_->dpi());
            surface_->setSnapshotMarquee(D2D1::RectF(px,py,px,py));
            e.Handled(true);return;
        }
        if(props.IsLeftButtonPressed()) {
            const uint64_t now=GetTickCount64();
            const double cx=std::max(4.0,GetSystemMetrics(SM_CXDOUBLECLK)/surface_->dpi());
            const double cy=std::max(4.0,GetSystemMetrics(SM_CYDOUBLECLK)/surface_->dpi());
            if(now-lastClickAt_<=GetDoubleClickTime()&&
               std::abs(position.X-lastClickPos_.X)<=cx&&std::abs(position.Y-lastClickPos_.Y)<=cy) {
                clickCount_=clickCount_>=3?1:clickCount_+1;
            } else {
                clickCount_=1;
            }
            lastClickAt_=now;lastClickPos_=position;
            const double px=position.X*surface_->dpi(), py=position.Y*surface_->dpi();
            if(surface_->mode()!=scout::ViewMode::Grid&&surface_->copyAllowed()&&
               (clickCount_==2||clickCount_==3)&&
               surface_->linkAt(px,py)<0&&surface_->externalLinkAt(px,py).empty()) {
                panning_=mouseDragging_=selectionDragging_=autoSelectDragging_=false;
                if(clickCount_==2)surface_->selectWord(px,py);
                else surface_->selectLine(px,py);
                e.Handled(true);return;
            }
        }
        const bool shiftDown=GetKeyState(VK_SHIFT)<0;
        const bool spaceDown=GetKeyState(VK_SPACE)<0;
        if((SelectTextItem().IsChecked()||shiftDown)&&props.IsLeftButtonPressed()&&!spaceDown) {
            selectionDragging_=true;autoSelectDragging_=false;
            surface_->selectText(position.X*surface_->dpi(),position.Y*surface_->dpi(),true);
            panel.CapturePointer(e.Pointer());
            updateCanvasCursor(position.X,position.Y);
            e.Handled(true);return;
        }
        if(surface_->mode()==scout::ViewMode::Grid) {
            const int page=surface_->hit(position.X*surface_->dpi(),position.Y*surface_->dpi());
            if(page>=0)surface_->select(page);
        }
        // Smart default: if left-clicking a non-overflowing page (no pan range) without Space/middle button,
        // dragging beyond threshold seamlessly selects text instead of doing nothing.
        const bool canPan=surface_->extentWidth()>surface_->width()+1||surface_->extentHeight()>surface_->height()+1;
        autoSelectDragging_=props.IsLeftButtonPressed()&&!spaceDown&&!canPan&&
                            surface_->mode()!=scout::ViewMode::Grid&&surface_->copyAllowed()&&
                            surface_->linkAt(position.X*surface_->dpi(),position.Y*surface_->dpi())<0&&
                            surface_->externalLinkAt(position.X*surface_->dpi(),position.Y*surface_->dpi()).empty();
        panning_=true;mouseDragging_=false;panStart_=position;panX_=surface_->x();panY_=surface_->y();
    });
    panel.PointerMoved([this,panel](auto const&,PointerRoutedEventArgs const& e) {
        if(!surface_)return;
        auto p=e.GetCurrentPoint(panel).Position();
        if(snapshotDragging_) {
            const double d=surface_->dpi();
            const float x0=static_cast<float>(std::min(snapshotStart_.X,p.X)*d);
            const float y0=static_cast<float>(std::min(snapshotStart_.Y,p.Y)*d);
            const float x1=static_cast<float>(std::max(snapshotStart_.X,p.X)*d);
            const float y1=static_cast<float>(std::max(snapshotStart_.Y,p.Y)*d);
            surface_->setSnapshotMarquee(D2D1::RectF(x0,y0,x1,y1));
            e.Handled(true);return;
        }
        if(selectionDragging_) {
            surface_->selectText(p.X*surface_->dpi(),p.Y*surface_->dpi(),false);
            updateCanvasCursor(p.X,p.Y);
            e.Handled(true);return;
        }
        if(!panning_) {
            updateCanvasCursor(p.X,p.Y);
            return;
        }
        if(!mouseDragging_) {
            if(std::abs(p.X-panStart_.X)<4&&std::abs(p.Y-panStart_.Y)<4)return;
            if(autoSelectDragging_) {
                autoSelectDragging_=false;panning_=false;selectionDragging_=true;
                surface_->selectText(panStart_.X*surface_->dpi(),panStart_.Y*surface_->dpi(),true);
                surface_->selectText(p.X*surface_->dpi(),p.Y*surface_->dpi(),false);
                panel.CapturePointer(e.Pointer());
                updateCanvasCursor(p.X,p.Y);
                e.Handled(true);return;
            }
            mouseDragging_=true;panel.CapturePointer(e.Pointer());
            updateCanvasCursor(p.X,p.Y);
        }
        surface_->pan(panX_+(panStart_.X-p.X)*surface_->dpi(),panY_+(panStart_.Y-p.Y)*surface_->dpi());
        e.Handled(true);
    });
    panel.PointerReleased([this,panel](auto const&,PointerRoutedEventArgs const& e) {
        if(!surface_||e.Pointer().PointerDeviceType()==Microsoft::UI::Input::PointerDeviceType::Touch)return;
        auto p=e.GetCurrentPoint(panel).Position();
        if(snapshotDragging_) {
            snapshotDragging_=false;snapshotMode_=false;
            SnapshotToolButton().IsChecked(false);
            panel.ReleasePointerCapture(e.Pointer());
            surface_->setSnapshotMarquee(std::nullopt);
            const double d=surface_->dpi();
            if(std::abs(p.X-snapshotStart_.X)>=6&&std::abs(p.Y-snapshotStart_.Y)>=6) {
                StatusText().Text(L"Rendering high-DPI snapshot...");
                surface_->requestSnapshot(snapshotStart_.X*d,snapshotStart_.Y*d,p.X*d,p.Y*d,216.0f);
            }
            updateCanvasCursor(p.X,p.Y);
            e.Handled(true);return;
        }
        if(selectionDragging_){selectionDragging_=false;panel.ReleasePointerCapture(e.Pointer());updateCanvasCursor(p.X,p.Y);e.Handled(true);return;}
        autoSelectDragging_=false;
        if(!mouseDragging_&&!SelectTextItem().IsChecked()) {
            const double px=p.X*surface_->dpi(), py=p.Y*surface_->dpi();
            if(!surface_->followLink(px,py)) {
                auto extUrl=surface_->externalLinkAt(px,py);
                if(!extUrl.empty()) {
                    confirmOpenExternalLink(std::move(extUrl));
                } else if(clickCount_==1&&!surface_->pageText().selection().empty()) {
                    surface_->clearSelection();
                }
            }
        }
        panning_=false;
        if(mouseDragging_){mouseDragging_=false;panel.ReleasePointerCapture(e.Pointer());e.Handled(true);}
        updateCanvasCursor(p.X,p.Y);
    });
    panel.PointerExited([this](auto const&,auto const&){updateCanvasCursor(0,0,true);});
    panel.PointerCaptureLost([this](auto const&,auto const&){panning_=mouseDragging_=selectionDragging_=autoSelectDragging_=snapshotDragging_=false;updateCanvasCursor(0,0,true);});
    panel.Tapped([this,panel](auto const&,TappedRoutedEventArgs const& e) {
        if(!surface_||e.PointerDeviceType()!=Microsoft::UI::Input::PointerDeviceType::Touch)return;
        CanvasFocus().Focus(FocusState::Pointer);
        const auto point=e.GetPosition(panel);
        if(surface_->mode()!=scout::ViewMode::Grid&&!SelectTextItem().IsChecked())
            surface_->followLink(point.X*surface_->dpi(),point.Y*surface_->dpi());
        if(surface_->mode()==scout::ViewMode::Grid) {
            const int page=surface_->hit(point.X*surface_->dpi(),point.Y*surface_->dpi());
            if(page>=0)surface_->select(page);
        }
    });
    panel.DoubleTapped([this](auto const&,DoubleTappedRoutedEventArgs const& e) {
        if(surface_&&surface_->mode()==scout::ViewMode::Grid){surface_->setMode(scout::ViewMode::Single);e.Handled(true);}
    });
}
size_t MainWindow::createTab(bool switchTo, std::wstring const& pathToOpen) {
    auto tab=std::make_unique<DocumentTab>();
    tab->id=++nextTabId_;
    if(tabs_.empty()) {
        tab->panel=PdfPanel();
    } else {
        SwapChainPanel panel;
        panel.ManipulationMode(ManipulationModes::TranslateX|ManipulationModes::TranslateY|ManipulationModes::Scale|ManipulationModes::TranslateInertia);
        panel.Visibility(Visibility::Collapsed);
        CanvasHost().Children().Append(panel);
        tab->panel=panel;
    }
    bindSurfacePanel(tab->panel);
    tab->surface=std::make_unique<xsf::PdfSurface>(hwnd_,tab->panel,graphics_);
    if (!diagnostics_.empty()) tab->surface->setDiagnosticsMode(true);
    const uint64_t id=tab->id;
    tab->surface->setDark(Root().ActualTheme()==ElementTheme::Dark);
    tab->surface->setCoverPage(coverPage_);
    tab->surface->setPaperTheme(paperTheme_);
    tab->surface->requestFrame=[this,id](bool interaction) {
        if(activeTab_<tabs_.size()&&tabs_[activeTab_]->id==id) requestFrame(interaction);
    };
    tab->surface->changed=[this,id] {
        if(stopped_)return;
        if(activeTab_<tabs_.size()&&tabs_[activeTab_]->id==id) {
            updateTabHeader(activeTab_);
            refreshUi();
        } else {
            for(size_t i=0;i<tabs_.size();++i)if(tabs_[i]->id==id){updateTabHeader(i);break;}
        }
        updateBudgets();
    };
    tab->surface->interactionChanged=[this,id] {
        if(!stopped_&&activeTab_<tabs_.size()&&tabs_[activeTab_]->id==id) scheduleChromeSync();
    };
    tab->surface->pageTextChanged=[this,id] {
        if(!stopped_&&activeTab_<tabs_.size()&&tabs_[activeTab_]->id==id) updatePageReader();
    };
    tab->surface->viewInput=[this,id](bool page) {
        if(activeTab_<tabs_.size()&&tabs_[activeTab_]->id==id) link_.input(scout::ComparePane::Before,page);
    };
    tab->surface->snapshotReady=[this,id](const scout::RenderResult& res) {
        if(!stopped_&&activeTab_<tabs_.size()&&tabs_[activeTab_]->id==id) copySnapshotToClipboard(res);
    };
    tab->surface->identityReady=[this,id] {
        if(!history_||stopped_)return;
        for(auto& t:tabs_) {
            if(t->id!=id)continue;
            const auto gen=t->surface->generation();
            if(t->restoredGeneration==gen||!t->surface->canAutoRestore())return;
            t->restoredGeneration=gen;
            if(activeTab_<tabs_.size()&&tabs_[activeTab_]->id==id) restoredGeneration_=gen;
            if(auto state=history_->get(t->surface->path(),t->surface->fileIdentity()))
                t->surface->restore(*state);
            return;
        }
    };
    TabViewItem item;
    item.Header(box_value(L"New tab"));
    item.Content(nullptr);
    SymbolIconSource icon; icon.Symbol(Symbol::Document);
    item.IconSource(icon);
    item.PointerPressed([this,id](auto const&,PointerRoutedEventArgs const& e) {
        auto pt=e.GetCurrentPoint(nullptr);
        if(!pt.Properties().IsMiddleButtonPressed())return;
        for(size_t i=0;i<tabs_.size();++i)if(tabs_[i]->id==id){closeTab(i);e.Handled(true);return;}
    });
    item.RightTapped([this,item,id](auto const&,RightTappedRoutedEventArgs const& e) {
        showTabContextMenu(item, id);
        e.Handled(true);
    });
    tab->item=item;
    tabSwitching_=true;
    DocumentTabs().TabItems().Append(item);
    tabs_.push_back(std::move(tab));
    const size_t newIndex=tabs_.size()-1;
    if(tabs_.size()==1) {
        activeTab_=0;
        surface_=tabs_[0]->surface.get();
        DocumentTabs().SelectedIndex(0);
    }
    tabSwitching_=false;
    updateTabHeader(newIndex);
    if(switchTo&&newIndex!=activeTab_) selectTab(newIndex);
    if(!pathToOpen.empty()) {
        if(activeTab_==newIndex) open(pathToOpen);
        else {
            tabs_[newIndex]->surface->open(pathToOpen);
            updateTabHeader(newIndex);
        }
    }
    updateBudgets();
    return newIndex;
}
void MainWindow::selectTab(size_t index) {
    if(stopped_||index>=tabs_.size())return;
    if(index==activeTab_&&surface_==tabs_[index]->surface.get())return;
    tabSwitching_=true;
    if(activeTab_<tabs_.size()&&surface_) {
        remember();
        auto& prev=*tabs_[activeTab_];
        prev.findQuery=FindBox().Text().c_str();
        prev.findFlags=currentSearchFlags();
        prev.findOpen=FindBar().Visibility()==Visibility::Visible;
        prev.selectText=SelectTextItem().IsChecked();
        prev.shownOutline=shownOutline_;
        prev.restoredGeneration=restoredGeneration_;
        prev.panel.Visibility(Visibility::Collapsed);
        Automation::AutomationProperties::SetAutomationId(prev.panel,L"");
        // Immediately release GPU bitmaps on hidden tab while preserving CPU cache for instant return
        prev.surface->maintenance(false, true);
    }
    findTimer_.Stop();
    fileTimer_.Stop();
    panning_=mouseDragging_=selectionDragging_=autoSelectDragging_=snapshotDragging_=false;
    snapshotMode_=false; SnapshotToolButton().IsChecked(false);
    activeTab_=index;
    auto& next=*tabs_[activeTab_];
    surface_=next.surface.get();
    next.panel.Visibility(Visibility::Visible);
    Automation::AutomationProperties::SetAutomationId(next.panel,L"PdfCanvas");
    DocumentTabs().SelectedIndex(static_cast<int>(activeTab_));
    // Preserve comparison when switching tabs instead of destroying it; show compare chrome only on owner tab.
    if (comparison_) {
        const bool isCompareOwner = (next.id == compareOwnerTabId_);
        CompareBar().Visibility(isCompareOwner ? Visibility::Visible : Visibility::Collapsed);
        CompareLabels().Visibility(isCompareOwner ? Visibility::Visible : Visibility::Collapsed);
        CompareArea().Visibility(isCompareOwner ? Visibility::Visible : Visibility::Collapsed);
        if (!isCompareOwner) {
            SecondaryColumn().Width(GridLength{0, GridUnitType::Pixel});
            CompareScroll().Visibility(Visibility::Collapsed);
            CompareHorizontal().Visibility(Visibility::Collapsed);
        } else {
            comparisonLayout();
        }
    }
    restoredGeneration_=next.restoredGeneration;
    rememberedPath_=next.rememberedPath;
    rememberedState_=next.rememberedState;
    SelectTextItem().IsChecked(next.selectText);
    SelectToolButton().IsChecked(next.selectText);
    FindBox().Text(next.findQuery);
    FindMatchCase().IsChecked((next.findFlags & scout::SearchMatchCase) != 0);
    FindWholeWord().IsChecked((next.findFlags & scout::SearchWholeWord) != 0);
    FindBar().Visibility(next.findOpen?Visibility::Visible:Visibility::Collapsed);
    shownOutline_=next.shownOutline;
    shownFindRequest_=0; shownDockedFindRequest_=0; shownMarkerRequest_=0;
    if (sidebarTab_ == 1) {
        if (surface_->count() > 0 && !next.outlineRequested) {
            next.outlineRequested = true;
            surface_->requestOutline();
        }
        populateOutlineTree();
    } else if (sidebarTab_ == 2) {
        refreshPageThumbnails();
    }
    Title(surface_->path().empty()?L"XsfPDF":fs::path(surface_->path()).filename().wstring()+L" - XsfPDF");
    tabSwitching_=false;
    updatePageTextDemand();
    updateCanvasCursor(0,0,true);
    resizeSurface();
    refreshUi();
    updatePageReader();
    updateSearchMarkers();
    requestFrame();
}
void MainWindow::closeTab(size_t index) {
    if(stopped_||index>=tabs_.size())return;
    const uint64_t closingId = tabs_[index]->id;
    const std::wstring closingPath = tabs_[index]->surface->path();
    if (printProgress_ && printProgress_->ownerTabId == closingId) {
        printProgress_->source->close("Print cancelled because its tab was closed.");
        finishPrintThread();
        printProgress_.reset();
        updatePrinting();
    }
    if (comparison_ && compareOwnerTabId_ == closingId) closeCompare();
    if (!closingPath.empty()) {
        closedTabHistory_.push_back(closingPath);
        if (closedTabHistory_.size() > 16) closedTabHistory_.erase(closedTabHistory_.begin());
    }
    if(tabs_.size()<=1) {
        ++resumeRequest_;remember();closeCompare();surface_->close();
        tabs_[0]->outlineRequested=false;tabs_[0]->shownOutline.clear();shownOutline_.clear();
        updating_=true;
        if(FileList().SelectedIndex()!=-1)FileList().SelectedIndex(-1);
        if(ContactSheet().SelectedIndex()!=-1)ContactSheet().SelectedIndex(-1);
        updating_=false;
        populateOutlineTree();refreshPageThumbnails();updateSearchMarkers();
        Title(L"XsfPDF");recentNotice(L"");updateTabHeader(0);updateRecent(true);updateBudgets();
        return;
    }
    const bool closingActive=index==activeTab_;
    if(closingActive){remember();}
    tabSwitching_=true;
    auto removed=std::move(tabs_[index]);
    tabs_.erase(tabs_.begin()+static_cast<std::ptrdiff_t>(index));
    uint32_t tabUiIdx=0;
    if(DocumentTabs().TabItems().IndexOf(removed->item,tabUiIdx))
        DocumentTabs().TabItems().RemoveAt(tabUiIdx);
    uint32_t panelIdx=0;
    if(CanvasHost().Children().IndexOf(removed->panel,panelIdx))
        CanvasHost().Children().RemoveAt(panelIdx);
    removed->surface->stop();
    removed.reset();
    size_t nextActive=activeTab_;
    if(closingActive) nextActive=std::min(index,tabs_.size()-1);
    else if(index<activeTab_) --nextActive;
    activeTab_=nextActive;
    surface_=nullptr;
    tabSwitching_=false;
    selectTab(nextActive);
    updateBudgets();
}
void MainWindow::cycleTab(int delta) {
    if(tabs_.size()<=1)return;
    const size_t n=tabs_.size();
    const size_t next=(activeTab_+n+(delta<0?n-1:1))%n;
    selectTab(next);
}
void MainWindow::openInNewTab(std::wstring const& path) {
    if(path.empty())return;
    if(folder_.empty()) {
        std::error_code ec;auto full=fs::absolute(path,ec);
        if(!ec)folder(full.parent_path().wstring());
    }
    if(surface_&&surface_->path().empty()&&!surface_->loading()) {
        open(path);
    } else {
        createTab(true,path);
    }
}
void MainWindow::flushSurfaces() {
    if(stopped_||!surface_)return;
    const bool showComp = comparison_ && activeTab_ < tabs_.size() && tabs_[activeTab_]->id == compareOwnerTabId_;
    if (showComp) syncComparison();
    surface_->flush();
    if (showComp) comparison_->flush();
}
void MainWindow::requestFrame(bool interaction) {
    if(stopped_||framePending_||inputFramePending_)return;
    if(interaction) {
        inputFramePending_=true;
        if(DispatcherQueue().TryEnqueue([weak=get_weak()] {
            if(auto self=weak.get()){self->inputFramePending_=false;self->flushSurfaces();}
        }))return;
        inputFramePending_=false;
    }
    framePending_=true;
    frameToken_=CompositionTarget::Rendering([this](auto const&,auto const&) {
        CompositionTarget::Rendering(frameToken_);framePending_=false;
        flushSurfaces();
    });
}
void MainWindow::scheduleChromeSync() {
    if(stopped_)return;
    chromePending_=true;
    if(chromeTimer_&&!chromeTimer_.IsRunning()) chromeTimer_.Start();
}
void MainWindow::syncInteractionChrome() {
    if(stopped_||!surface_)return;
    chromePending_=false;
    updating_=true;
    auto* s=surface_;
    const bool loaded=s->count()>0;
    const auto pageText=std::to_wstring(s->page()+1);
    if(PageBox().FocusState()==FocusState::Unfocused&&PageBox().Text()!=pageText) PageBox().Text(pageText);
    const std::wstring zoom=s->fit()==xsf::PdfSurface::Fit::Page?L"Fit page":
        s->fit()==xsf::PdfSurface::Fit::Width?L"Fit width":std::to_wstring(static_cast<int>(std::round(s->zoom()*100)))+L"%";
    if(unbox_value_or<hstring>(ZoomMenu().Content(),L"")!=zoom) ZoomMenu().Content(box_value(zoom));
    auto syncBar=[&](ScrollBar const& bar,double extent,double viewport,double offset) {
        const double maxVal=std::max(0.0,extent-viewport);
        if(bar.Maximum()!=maxVal) bar.Maximum(maxVal);
        if(bar.ViewportSize()!=viewport) bar.ViewportSize(viewport);
        bar.LargeChange(viewport*0.85);bar.SmallChange(48*s->dpi());
        if(bar.Value()!=offset) bar.Value(offset);
        const bool en=maxVal>0;if(bar.IsEnabled()!=en) bar.IsEnabled(en);
    };
    syncBar(VerticalBar(),s->extentHeight(),s->height(),s->y());
    syncBar(HorizontalBar(),s->extentWidth(),s->width(),s->x());
    if(loaded) {
        const std::wstring status=L"Page "+std::to_wstring(s->page()+1)+L" of "+std::to_wstring(s->count())+
            L"    "+std::to_wstring(static_cast<int>(std::round(s->zoom()*100)))+L"%"+
            (s->rotation()?L"    "+std::to_wstring(s->rotation())+L"\x00B0":L"");
        if(StatusText().Text()!=status) StatusText().Text(status);
    }
    if(comparison_&&activeTab_<tabs_.size()&&tabs_[activeTab_]->id==compareOwnerTabId_) {
        auto syncComp=[this](ScrollBar const& bar,double extent,double viewport,double offset) {
            const double maxVal=std::max(0.0,extent-viewport);
            if(bar.Maximum()!=maxVal) bar.Maximum(maxVal);
            if(bar.ViewportSize()!=viewport) bar.ViewportSize(viewport);
            if(bar.Value()!=offset) bar.Value(offset);
            const bool en=maxVal>0;if(bar.IsEnabled()!=en) bar.IsEnabled(en);
        };
        syncComp(CompareScroll(),comparison_->extentHeight(),comparison_->height(),comparison_->y());
        syncComp(CompareHorizontal(),comparison_->extentWidth(),comparison_->width(),comparison_->x());
    }
    updating_=false;
}
void MainWindow::resizeSurface() {
    if(stopped_||!surface_)return;
    const auto& panel=tabs_[activeTab_]->panel;
    const double dpi=panel.CompositionScaleX();
    if(dpi>0) {
        surface_->resize(static_cast<int>(std::ceil(panel.ActualWidth()*dpi)),
                         static_cast<int>(std::ceil(panel.ActualHeight()*dpi)),dpi);
    }
    if(comparison_&&activeTab_<tabs_.size()&&tabs_[activeTab_]->id==compareOwnerTabId_) {
        const double otherDpi=ComparePanel().CompositionScaleX();
        if(otherDpi>0)comparison_->resize(static_cast<int>(std::ceil(ComparePanel().ActualWidth()*otherDpi)),
                                          static_cast<int>(std::ceil(ComparePanel().ActualHeight()*otherDpi)),otherDpi);
    }
    updateWipe();
}
void MainWindow::showError(std::wstring const& text) {
    if(text==lastShownError_)return;
    lastShownError_=text;
    ErrorBar().Message(text); ErrorBar().IsOpen(!text.empty());
}
void MainWindow::refreshUi() {
    if(stopped_||!surface_)return;
    if(chromeTimer_)chromeTimer_.Stop();
    chromePending_=false;
    updating_=true;
    auto text=[](TextBlock const& target,std::wstring const& value) { if(target.Text()!=value)target.Text(value); };
    auto setEnabled=[](Control const& c,bool en) { if(c.IsEnabled()!=en)c.IsEnabled(en); };
    auto s=surface_; const bool loaded=s->count()>0;
    text(PageCount(),L"/ "+std::to_wstring(s->count()));
    const auto pageStr=std::to_wstring(s->page()+1);
    if(PageBox().FocusState()==FocusState::Unfocused && PageBox().Text()!=pageStr)
        PageBox().Text(pageStr);
    const std::wstring zoom=s->fit()==xsf::PdfSurface::Fit::Page?L"Fit page":
        s->fit()==xsf::PdfSurface::Fit::Width?L"Fit width":std::to_wstring(static_cast<int>(std::round(s->zoom()*100)))+L"%";
    if(unbox_value_or<hstring>(ZoomMenu().Content(),L"")!=zoom)ZoomMenu().Content(box_value(zoom));
    const RadioButton modes[]{ViewSingle(),ViewScroll(),ViewTwoUp(),ViewGrid()};
    if(!modes[static_cast<int>(s->mode())].IsChecked().Value()) modes[static_cast<int>(s->mode())].IsChecked(true);
    const RadioMenuFlyoutItem compactModes[]{CompactSingle(),CompactScroll(),CompactTwoUp(),CompactGrid()};
    if(!compactModes[static_cast<int>(s->mode())].IsChecked()) compactModes[static_cast<int>(s->mode())].IsChecked(true);
    for(auto button:{PreviousButton(),NextButton(),ZoomOutButton(),ZoomInButton(),CloseButton(),RotateCwButton()})setEnabled(button,loaded);
    setEnabled(PageBox(),loaded); setEnabled(ZoomMenu(),loaded);
    setEnabled(SelectToolButton(), loaded && s->copyAllowed());
    setEnabled(SnapshotToolButton(), loaded);
    if(CompactClose().IsEnabled()!=loaded)CompactClose().IsEnabled(loaded);
    if(DocumentPropertiesItem().IsEnabled()!=loaded)DocumentPropertiesItem().IsEnabled(loaded);
    if(RotateCwItem().IsEnabled()!=loaded)RotateCwItem().IsEnabled(loaded);
    if(RotateCcwItem().IsEnabled()!=loaded)RotateCcwItem().IsEnabled(loaded);
    if(SnapshotItem().IsEnabled()!=loaded)SnapshotItem().IsEnabled(loaded);
    if(SelectAllItem().IsEnabled()!=(loaded&&s->copyAllowed()))SelectAllItem().IsEnabled(loaded&&s->copyAllowed());
    if(BackItem().IsEnabled()!=s->canBack())BackItem().IsEnabled(s->canBack());
    if(ForwardItem().IsEnabled()!=s->canForward())ForwardItem().IsEnabled(s->canForward());
    auto syncBar=[&](ScrollBar const& bar,double extent,double viewport,double offset) {
        const double maxVal=std::max(0.0,extent-viewport);
        if(bar.Maximum()!=maxVal)bar.Maximum(maxVal);
        if(bar.ViewportSize()!=viewport)bar.ViewportSize(viewport);
        bar.LargeChange(viewport*0.85);bar.SmallChange(48*s->dpi());
        if(bar.Value()!=offset)bar.Value(offset);
        const bool en=maxVal>0;if(bar.IsEnabled()!=en)bar.IsEnabled(en);
    };
    syncBar(VerticalBar(),s->extentHeight(),s->height(),s->y());
    syncBar(HorizontalBar(),s->extentWidth(),s->width(),s->x());
    const auto emptyVis=loaded?Visibility::Collapsed:Visibility::Visible;
    if(EmptyState().Visibility()!=emptyVis)EmptyState().Visibility(emptyVis);
    const auto contVis=s->path().empty()&&!displayedRecent_.empty()?Visibility::Visible:Visibility::Collapsed;
    if(ContinueSection().Visibility()!=contVis)ContinueSection().Visibility(contVis);
    text(EmptyTitle(),s->loading()?L"Opening your document...":s->error().empty()?L"Just you and your document.":L"This PDF couldn't be opened.");
    text(EmptyDetail(),s->loading()?fs::path(s->path()).filename().wstring():L"Open a PDF or browse a folder.\nNo imports. No library to manage.");
    const auto openBtnVis=s->loading()?Visibility::Collapsed:Visibility::Visible;
    if(EmptyOpenButton().Visibility()!=openBtnVis)EmptyOpenButton().Visibility(openBtnVis);
    text(StatusText(),s->loading()?L"Opening...":loaded?
        L"Page "+std::to_wstring(s->page()+1)+L" of "+std::to_wstring(s->count())+L"    "+std::to_wstring(static_cast<int>(std::round(s->zoom()*100)))+L"%"+
        (s->rotation()?L"    "+std::to_wstring(s->rotation())+L"\x00B0":L""):L"Ready");
    showError(!s->error().empty()?s->error():folderError_);
    updateTabHeader(activeTab_);
    updating_=false;
    if (sidebarTab_ == 2) refreshPageThumbnails();
    updateReader();
}
void MainWindow::open(std::wstring const& path) {
    ++resumeRequest_;recentNotice(L"");
    remember();rememberedState_.reset();shownOutline_.clear();outlineNodePages_.clear();OutlineTree().RootNodes().Clear();
    if(activeTab_<tabs_.size()){
        tabs_[activeTab_]->rememberedState.reset();
        tabs_[activeTab_]->shownOutline.clear();
        tabs_[activeTab_]->outlineRequested=false;
    }
    if(comparison_&&activeTab_<tabs_.size()&&tabs_[activeTab_]->id==compareOwnerTabId_)closeCompare();
    fileTimer_.Stop(); surface_->input();
    const int selected=FileList().SelectedIndex();
    if(selected>=0 && selected<static_cast<int>(files_->size()) &&
       _wcsicmp(scout::joinPath(folder_,(*files_)[selected].name).c_str(),path.c_str())!=0) {
        updating_=true;FileList().SelectedIndex(-1);updating_=false;
    }
    if(folder_.empty()) {
        std::error_code ec; auto full=fs::absolute(path,ec);
        if(!ec)folder(full.parent_path().wstring());
    }
    surface_->open(path);
    updateTabHeader(activeTab_);
    Title(fs::path(path).filename().wstring()+L" - XsfPDF");
    updateJumpList(path);
    updateSearchMarkers();
}
void MainWindow::updateJumpList(std::wstring const& path) {
    if (!diagnostics_.empty() || path.empty()) return;
    SHAddToRecentDocs(SHARD_PATHW, path.c_str());
}
uint64_t MainWindow::addFolder(TreeViewNode parent,std::wstring const& path,std::wstring const& label) {
    TreeViewNode node; node.Content(box_value(label)); node.HasUnrealizedChildren(true);
    const auto id=++nextFolder_;
    folders_.emplace(id,FolderNode{node,path});
    folderIds_.emplace(node,id);
    if(parent)parent.Children().Append(node); else FolderTree().RootNodes().Append(node);
    return id;
}
void MainWindow::folder(std::wstring const& path) {
    if(path.empty())return;
    std::error_code ec; auto absolute=fs::absolute(path,ec).lexically_normal().wstring();
    if(ec){folderError_=scout::wide(ec.message());refreshUi();return;}
    for(auto const& [id,info]:folders_)
        if(_wcsicmp(info.path.c_str(),absolute.c_str())==0){enumerate(id,true);return;}
    auto label=fs::path(absolute).filename().wstring(); if(label.empty())label=absolute;
    const auto id=addFolder(nullptr,absolute,label); enumerate(id,true); folders_.at(id).node.IsExpanded(true);
}
void MainWindow::enumerate(uint64_t id,bool select,bool refresh) {
    auto found=folders_.find(id);if(found==folders_.end())return;
    if(!select&&found->second.children){
        queueFolderBatch({id,found->second.revision,id==selectedFolder_?selection_:0});return;
    }
    if(!select&&(found->second.loaded||(found->second.loading&&
        (!found->second.scanSelection||found->second.scanSelection==selection_))))return;
    const bool reexpand=refresh&&found->second.node.IsExpanded();
    if(refresh) {
        const auto parent=found->second.node;
        std::vector<TreeViewNode> nodes;
        for(auto node:parent.Children())nodes.push_back(node);
        for(size_t i=0;i<nodes.size();++i) {
            const auto children=nodes[i].Children();for(auto child:children)nodes.push_back(child);
            auto it=folderIds_.find(nodes[i]);
            if(it!=folderIds_.end()){folders_.erase(it->second);folderIds_.erase(it);}
        }
        parent.HasUnrealizedChildren(true);parent.Children().Clear();
        found->second.loaded=false;found->second.children.reset();
    }
    if(select) {
        thumbnailQueue_.clear();thumbnailViews_.clear();thumbnailCache_.clear();thumbnailLru_.clear();thumbnailFailures_.clear();thumbnailFailureOrder_.clear();thumbnailActive_.clear();
        if(thumbnails_)thumbnails_->cancel();
        fileTimer_.Stop(); selectedFolder_=id;folder_=found->second.path;++selection_;
        FolderPath().Text(folder_);updateBreadcrumb();FolderTree().SelectedNode(found->second.node);folderError_.clear();
        updating_=true;FileList().ItemsSource(nullptr);ContactSheet().ItemsSource(nullptr);
        allFiles_=std::make_shared<const std::vector<scout::FileEntry>>();
        files_=allFiles_;updating_=false;
        FileCount().Text(L"...");refreshUi();
    }
    auto& info=found->second;
    info.loading=true;info.scanSelection=select?selection_:0;
    browser_->enumerate(id,info.scanSelection,++info.revision,info.path);
    if(reexpand)info.node.IsExpanded(true);
}
void MainWindow::receiveFolders() {
    for(auto& result:browser_->drain()) {
        auto it=folders_.find(result.node);
        if(it==folders_.end()||it->second.revision!=result.revision)continue;
        auto& info=it->second;info.loading=false;
        scout::FolderTicket ticket{result.node,result.revision,result.selection};
        if(result.cancelled||!ticket.current(info.revision,selectedFolder_,selection_))continue;
        if(result.selection) {
            allFiles_=std::make_shared<const std::vector<scout::FileEntry>>(std::move(result.files));folderError_=result.error;
            applyFileFilterAndSort();
            refreshUi();
        }else if(!result.error.empty()){folderError_=result.error;refreshUi();}
        if(!info.loaded&&result.error.empty()) {
            if(!info.children)info.children.emplace(scout::FolderBatch{std::move(result.folders)});
            if(info.children->names.empty()){info.children.reset();info.loaded=true;info.node.HasUnrealizedChildren(false);}
            else if(info.node.IsExpanded())queueFolderBatch(ticket);
        }
    }
}
void MainWindow::queueFolderBatch(scout::FolderTicket ticket) {
    std::erase_if(folderQueue_,[&](auto const& t){return t.node==ticket.node;});
    folderQueue_.push_back(ticket);if(!folderTimer_.IsRunning())folderTimer_.Start();
}
void MainWindow::appendFolderBatch() {
    if(!folderQueue_.empty()&&!stopped_) {
        const auto ticket=folderQueue_.front();folderQueue_.pop_front();
        if(auto it=folders_.find(ticket.node);it!=folders_.end()) {
            auto& info=it->second;
            if(info.children&&ticket.current(info.revision,selectedFolder_,selection_)&&info.node.IsExpanded()) {
                ++folderBatches_;
                if(info.children->appendSlice([&](auto const& name){addFolder(info.node,scout::joinPath(info.path,name),name);})) {
                    info.children.reset();info.loaded=true;info.node.HasUnrealizedChildren(false);
                }else folderQueue_.push_back(ticket);
            }
        }
    }
    if(folderQueue_.empty())folderTimer_.Stop();
}
void MainWindow::choose(bool directory) {
    com_ptr<IFileOpenDialog> picker;
    HRESULT hr=CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,__uuidof(IFileOpenDialog),picker.put_void());
    if(SUCCEEDED(hr))hr=picker->SetOptions(FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|(directory?FOS_PICKFOLDERS:(FOS_FILEMUSTEXIST|FOS_STRICTFILETYPES)));
    COMDLG_FILTERSPEC filter{L"PDF documents (*.pdf)",L"*.pdf"};
    if(SUCCEEDED(hr)&&!directory)hr=picker->SetFileTypes(1,&filter);
    if(SUCCEEDED(hr))hr=picker->Show(hwnd_);
    if(hr==HRESULT_FROM_WIN32(ERROR_CANCELLED))return;
    if(SUCCEEDED(hr)) {
        com_ptr<IShellItem> item;hr=picker->GetResult(item.put());
        if(SUCCEEDED(hr)) {
            PWSTR path=nullptr;hr=item->GetDisplayName(SIGDN_FILESYSPATH,&path);
            if(SUCCEEDED(hr)) {
                std::wstring name=path;CoTaskMemFree(path);
                if(directory){folder(name);setSidebarTab(0);if(compact_&&!BrowserSplit().IsPaneOpen())toggleSidebar();}
                else {folder(fs::path(name).parent_path().wstring());open(name);dismissFileOverlay();}
                return;
            }
        }
    }
    showError(L"Windows file picker failed: "+std::to_wstring(static_cast<unsigned>(hr)));
}
void MainWindow::toggleSidebar() {
    surface_->input();
    BrowserSplit().IsPaneOpen(!BrowserSplit().IsPaneOpen());
    if(!compact_) {widePaneOpen_=BrowserSplit().IsPaneOpen();saveSettings();}
    else if(BrowserSplit().IsPaneOpen())FolderPath().Focus(FocusState::Programmatic);
    requestFrame();
}
bool MainWindow::focusWithin(DependencyObject const& element) {
    auto root=Root().XamlRoot();if(!root)return false;
    auto focused=FocusManager::GetFocusedElement(root).try_as<DependencyObject>();
    while(focused){if(focused==element)return true;focused=VisualTreeHelper::GetParent(focused);}
    return false;
}
void MainWindow::dismissFileOverlay() {
    if(compact_&&BrowserSplit().IsPaneOpen()){
        BrowserSplit().IsPaneOpen(false);CanvasFocus().Focus(FocusState::Programmatic);
    }
}
void MainWindow::updatePaneCommands() {
    SidebarResizeHost().Visibility(!compact_&&!fullscreen_&&BrowserSplit().IsPaneOpen()?Visibility::Visible:Visibility::Collapsed);
    const auto label=BrowserSplit().IsPaneOpen()?L"Hide file browser":L"Show file browser";
    Automation::AutomationProperties::SetName(SidebarToggle(),label);
    ToolTipService::SetToolTip(SidebarToggle(),box_value(std::wstring(label)+L" (F9)"));
}
void MainWindow::updateWindowLayout() {
    const double width=Root().ActualWidth();if(width<=0)return;
    const bool narrow=width<900;
    const bool showExtraTools=width>=1060;
    const auto extraVis=showExtraTools?Visibility::Visible:Visibility::Collapsed;
    if(SelectToolButton().Visibility()!=extraVis)SelectToolButton().Visibility(extraVis);
    if(SnapshotToolButton().Visibility()!=extraVis)SnapshotToolButton().Visibility(extraVis);
    if(PaperModeButton().Visibility()!=extraVis)PaperModeButton().Visibility(extraVis);
    if(narrow!=compact_) {
        if(narrow&&(focusWithin(LayoutStrip())||focusWithin(ThemeButton())||focusWithin(CloseButton())||focusWithin(FindButton())||focusWithin(RotateCwButton())))
            ReaderMenu().Focus(FocusState::Programmatic);
        if((narrow||!widePaneOpen_)&&(focusWithin(FilePane())||focusWithin(SidebarDivider())))
            SidebarToggle().Focus(FocusState::Programmatic);
        compact_=narrow;
        const auto wide=narrow?Visibility::Collapsed:Visibility::Visible;
        const auto overflow=narrow?Visibility::Visible:Visibility::Collapsed;
        LayoutStrip().Visibility(wide);ThemeButton().Visibility(wide);CloseButton().Visibility(wide);FindButton().Visibility(wide);RotateCwButton().Visibility(wide);
        CompactLayouts().Visibility(overflow);CompactFind().Visibility(overflow);CompactTheme().Visibility(overflow);
        CompactClose().Visibility(overflow);CompactSeparator().Visibility(overflow);
        CompareBar().Orientation(narrow?Orientation::Vertical:Orientation::Horizontal);
        BrowserSplit().DisplayMode(narrow?SplitViewDisplayMode::Overlay:SplitViewDisplayMode::Inline);
        BrowserSplit().IsPaneOpen(!narrow&&widePaneOpen_&&!quickLook_&&!fullscreen_);
        updatePaneCommands();
    }
    setSidebarWidth(sidebarWidth_,false);
}
void MainWindow::setSidebarWidth(double width,bool remember) {
    const double reserve=compact_?48.0:320.0;
    const double maximum=Root().ActualWidth()>0?std::clamp(Root().ActualWidth()-reserve,180.0,600.0):600;
    if(remember)sidebarWidth_=std::clamp(width,180.0,maximum);
    const double actual=std::clamp(remember?sidebarWidth_:width,180.0,maximum);
    if(BrowserSplit().OpenPaneLength()!=actual)BrowserSplit().OpenPaneLength(actual);
    SidebarResizeHost().Margin(Thickness{actual-6,0,0,0});
}
void MainWindow::toggleTheme() {
    Root().RequestedTheme(Root().ActualTheme()==ElementTheme::Dark?ElementTheme::Light:ElementTheme::Dark);
    updateThemeGlyph();
    saveSettings();
}
void MainWindow::wheelView(xsf::PdfSurface& view,double turns,bool control,bool horizontal,double x,double y,bool smooth) {
    if(control){
        ++wheelZooms_;
        if(smooth&&diagnostics_.empty()) view.smoothZoomBy(std::pow(1.2,turns),x,y);
        else view.setZoom(view.zoom()*std::pow(1.2,turns),x,y);
    }
    else if(horizontal) {
        if(smooth&&diagnostics_.empty()) view.smoothPanBy(-turns*96*view.dpi(),0);
        else view.pan(view.x()-turns*96*view.dpi(),view.y());
    }
    else if((view.mode()==scout::ViewMode::Single||view.mode()==scout::ViewMode::TwoUp)&&
            view.extentHeight()<=view.height()+1&&std::abs(turns)>=0.5)
        view.stepPage(turns>0?-1:1);
    else {
        if(smooth&&diagnostics_.empty()) view.smoothPanBy(0,-turns*96*view.dpi());
        else view.pan(view.x(),view.y()-turns*96*view.dpi());
    }
}
void MainWindow::bindViewGestures(const SwapChainPanel& panel,bool after) {
    auto active=[this,after]{return after?comparison_.get():surface_;};
    auto* touch=after?&afterTouch_:&beforeTouch_;
    panel.PointerWheelChanged([this,active](auto const& sender,PointerRoutedEventArgs const& e) {
        auto* s=active();if(!s)return;
        auto point=e.GetCurrentPoint(sender.template as<UIElement>());const auto p=point.Position();
        const auto mods=e.KeyModifiers();
        const bool ctrl=(mods&VirtualKeyModifiers::Control)!=VirtualKeyModifiers::None||GetKeyState(VK_CONTROL)<0;
        const bool shift=(mods&VirtualKeyModifiers::Shift)!=VirtualKeyModifiers::None||GetKeyState(VK_SHIFT)<0;
        wheelView(*s,point.Properties().MouseWheelDelta()/120.0,ctrl,shift||point.Properties().IsHorizontalMouseWheel(),p.X*s->dpi(),p.Y*s->dpi(),true);
        e.Handled(true);
    });
    panel.ManipulationStarted([this,active,touch,after](auto const&,auto const&) {
        auto* s=active();if(!s)return;
        s->cancelAnimation();
        *touch={};touch->overflowX=s->extentWidth()>s->width()+1;touch->overflowY=s->extentHeight()>s->height()+1;
        touch->mode=s->mode();touch->document=s->path();++touchGestures_;
        if(!after)CanvasFocus().Focus(FocusState::Pointer);
    });
    panel.ManipulationDelta([this,active,touch,after](auto const&,ManipulationDeltaRoutedEventArgs const& e) {
        auto* s=active();if(!s||(!after&&panning_))return;
        if(touch->swiped||s->path()!=touch->document||s->mode()!=touch->mode) {e.Complete();e.Handled(true);return;}
        const auto d=e.Delta();
        if(std::abs(d.Scale-1)>0.001) {
            if(!touch->pinched)++touchPinches_;
            touch->pinched=true;const auto p=e.Position();
            s->setZoom(s->zoom()*d.Scale,p.X*s->dpi(),p.Y*s->dpi());
        }else if(!touch->pinched) {
            const double x=s->x()-(touch->overflowX?d.Translation.X*s->dpi():0);
            const double y=s->y()-(touch->overflowY?d.Translation.Y*s->dpi():0);
            if(x!=s->x()||y!=s->y())s->pan(x,y);
        }
        e.Handled(true);
    });
    auto finish=[this,active,touch](auto const&,auto const& e) {
        auto* s=active();if(!s||touch->decided||s->path()!=touch->document||s->mode()!=touch->mode)return;
        touch->decided=true;const auto t=e.Cumulative().Translation;const auto v=e.Velocities().Linear;
        const int direction=scout::swipePageDirection(touch->mode,t.X,t.Y,v.X,v.Y,touch->overflowX,touch->overflowY,touch->pinched);
        if(direction) {
            touch->swiped=true;++swipeTurns_;
            s->stepPage(direction);
        }
    };
    panel.ManipulationInertiaStarting(finish);
    panel.ManipulationCompleted(finish);
}
void MainWindow::command(int id) {
    if(!surface_)return;
    switch(id) {
    case 100:choose(false);break;
    case 101:choose(true);break;
    case 102:if(!folder_.empty())folder(fs::path(folder_).parent_path().wstring());break;
    case 103:if(selectedFolder_)enumerate(selectedFolder_,true,true);if(!surface_->path().empty())open(surface_->path());break;
    case 104:folder(FolderPath().Text().c_str());break;
    case 110:case 111:case 112:case 113:if(comparison_)closeCompare();surface_->setMode(static_cast<scout::ViewMode>(id-110));break;
    case 120:surface_->setZoom(surface_->zoom()/1.2);break;
    case 121:surface_->setZoom(surface_->zoom()*1.2);break;
    case 122:surface_->setFit(xsf::PdfSurface::Fit::Page);break;
    case 123:surface_->setFit(xsf::PdfSurface::Fit::Width);break;
    case 124:surface_->setZoom(1);break;
    case 130:surface_->stepPage(-1);break;
    case 131:surface_->stepPage(1);break;
    case 133:{
        const std::wstring text=PageBox().Text().c_str();wchar_t* end=nullptr;long page=wcstol(text.c_str(),&end,10);
        if(text.empty()||*end||page<1||page>surface_->count())showError(L"Enter a page number within this PDF.");
        else surface_->navigate(static_cast<int>(page)-1);
        break;
    }
    case 134:toggleSidebar();break;
    case 135:closeTab(activeTab_);break;
    case 136:toggleTheme();break;
    case 140:surface_->requestOutline();break;
    case 141:surface_->nextMatch(1);break;
    case 142:surface_->nextMatch(-1);break;
    case 143:surface_->cancel();break;
    case 144:surface_->retry();break;
    case 145:closeCompare();break;
    case 146:surface_->recoverGraphics();break;
    case 147:surface_->rotate(90);break;
    case 148:surface_->rotate(-90);break;
    case 149:
        coverPage_=!coverPage_;CoverPageItem().IsChecked(coverPage_);
        for(auto& tab:tabs_)tab->surface->setCoverPage(coverPage_);
        saveSettings();break;
    case 150:createTab(true);break;
    case 151:cycleTab(1);break;
    case 152:selectAllText();break;
    case 153:showDocumentProperties();break;
    case 154:setPaperTheme(static_cast<xsf::PaperTheme>((static_cast<int>(paperTheme_)+1)%4));break;
    case 155:toggleFullscreen();break;
    case 156:surface_->back();break;
    case 157:surface_->forward();break;
    case 158:reopenClosedTab();break;
    }
}
bool MainWindow::key(VirtualKey k,bool ctrl,bool shift,bool alt) {
    if(alt) {
        if(k==VirtualKey::Left){surface_->back();return true;}
        if(k==VirtualKey::Right){surface_->forward();return true;}
        return false;
    }
    if(static_cast<int>(k)==VK_OEM_PLUS){command(121);return true;}
    if(static_cast<int>(k)==VK_OEM_MINUS){command(120);return true;}
    if(ctrl) {
        if(k==VirtualKey::F){showFind(true);return true;}
        if(k==VirtualKey::Number0||k==VirtualKey::NumberPad0){command(124);return true;}
        if(k==VirtualKey::C){
            auto focused=FocusManager::GetFocusedElement(Root().XamlRoot());
            if(focused.try_as<TextBox>()||focused.try_as<PasswordBox>())return false;
            copyText();return true;
        }
        if(k==VirtualKey::A){
            auto focused=FocusManager::GetFocusedElement(Root().XamlRoot());
            if(focused.try_as<TextBox>()||focused.try_as<PasswordBox>())return false;
            selectAllText();return true;
        }
        if(k==VirtualKey::R){surface_->rotate(shift?-90:90);return true;}
        if(k==VirtualKey::D){showDocumentProperties();return true;}
        if(k==VirtualKey::T){if(shift)reopenClosedTab();else createTab(true);return true;}
        if(k==VirtualKey::Tab){cycleTab(shift?-1:1);return true;}
        if(k==VirtualKey::O){choose(shift);return true;}
        if(k>=VirtualKey::Number1&&k<=VirtualKey::Number4){command(110+static_cast<int>(k)-static_cast<int>(VirtualKey::Number1));return true;}
        if(k==VirtualKey::W){command(135);return true;}
        if(k==VirtualKey::G){PageBox().Focus(FocusState::Keyboard);PageBox().SelectAll();return true;}
        if(k==VirtualKey::L){if(!BrowserSplit().IsPaneOpen())toggleSidebar();setSidebarTab(0);FolderPath().Focus(FocusState::Keyboard);FolderPath().SelectAll();return true;}
    }
    switch(k) {
    case VirtualKey::Escape:
        if(quickLook_){quickLook(false);return true;}
        if(FindBar().Visibility()==Visibility::Visible){showFind(false);return true;}
        if(fullscreen_){toggleFullscreen();return true;}
        return false;
    case VirtualKey::F3:surface_->nextMatch(shift?-1:1);return true;
    case VirtualKey::F9:toggleSidebar();return true;
    case VirtualKey::F5:command(103);return true;
    case VirtualKey::F11:toggleFullscreen();return true;
    case VirtualKey::Enter:
        if(surface_->mode()==scout::ViewMode::Grid){surface_->setMode(scout::ViewMode::Single);return true;}
        return false;
    case VirtualKey::F:command(122);return true;
    case VirtualKey::W:command(123);return true;
    case VirtualKey::A:command(124);return true;
    case VirtualKey::Add:command(121);return true;
    case VirtualKey::Subtract:command(120);return true;
    case VirtualKey::Left:command(130);return true;
    case VirtualKey::Right:command(131);return true;
    case VirtualKey::Home:surface_->navigate(0);return true;
    case VirtualKey::End:surface_->navigate(surface_->count()-1);return true;
    case VirtualKey::Up:surface_->pan(surface_->x(),surface_->y()-48*surface_->dpi());return true;
    case VirtualKey::Down:surface_->pan(surface_->x(),surface_->y()+48*surface_->dpi());return true;
    case VirtualKey::PageUp:case VirtualKey::PageDown:case VirtualKey::Space:{
        const bool back=k==VirtualKey::PageUp||(k==VirtualKey::Space&&shift);
        if((surface_->mode()==scout::ViewMode::Single||surface_->mode()==scout::ViewMode::TwoUp)&&surface_->extentHeight()<=surface_->height()+1)command(back?130:131);
        else surface_->pan(surface_->x(),surface_->y()+(back?-1:1)*surface_->height()*0.85);
        return true;
    }
    default:return false;
    }
}
void MainWindow::loadSettings() {
    PWSTR local=nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&local)))return;
    const fs::path appDir = fs::path(local)/L"XsfPDF";
    CoTaskMemFree(local);
    settings_=(appDir/L"settings.ini").wstring();
    sessionPath_=(appDir/L"session.txt").wstring();
    if(!diagnostics_.empty())settings_=diagnostics_+L".settings";
    std::ifstream input{fs::path(settings_)};std::string line;
    bool hasX=false,hasY=false,hasW=false,hasH=false;
    scout::WindowGeometry geom{};
    auto parseInt=[](const std::string& s,size_t offset,int& out) -> bool {
        const char* start=s.c_str()+offset;char* end=nullptr;
        const long v=std::strtol(start,&end,10);
        if(end==start||*end!='\0'||v<-32768||v>32768)return false;
        out=static_cast<int>(v);return true;
    };
    while(std::getline(input,line)) {
        if(!line.empty()&&line.back()=='\r')line.pop_back();
        if(line=="sidebar=0")widePaneOpen_=false;
        if(line=="theme=dark")Root().RequestedTheme(ElementTheme::Dark);
        if(line=="theme=light")Root().RequestedTheme(ElementTheme::Light);
        if(line=="coverPage=1")coverPage_=true;
        if(line=="restoreSession=0")restoreSession_=false;
        if(line.rfind("paperTheme=",0)==0) {
            int pt=0;
            if(parseInt(line,11,pt)&&pt>=0&&pt<=3) paperTheme_=static_cast<xsf::PaperTheme>(pt);
        }
        if(line.rfind("sidebarWidth=",0)==0) {
            const char* start=line.c_str()+13;char* end=nullptr;
            const double width=std::strtod(start,&end);
            if(end!=start&&*end=='\0'&&std::isfinite(width)&&width>=180&&width<=600)sidebarWidth_=width;
            else OutputDebugStringW(L"XsfPDF: invalid saved sidebar width; using the default.\n");
        }
        if(diagnostics_.empty()) {
            if(line.rfind("windowX=",0)==0)hasX=parseInt(line,8,geom.x);
            else if(line.rfind("windowY=",0)==0)hasY=parseInt(line,8,geom.y);
            else if(line.rfind("windowWidth=",0)==0)hasW=parseInt(line,12,geom.width);
            else if(line.rfind("windowHeight=",0)==0)hasH=parseInt(line,13,geom.height);
            else if(line=="windowMaximized=1")geom.maximized=true;
        }
    }
    if(diagnostics_.empty()&&hasX&&hasY&&hasW&&hasH&&geom.width>0&&geom.height>0) {
        geom.valid=true;savedGeometry_=geom;
    }
    RestoreSessionItem().IsChecked(restoreSession_);
    PaperNormalItem().IsChecked(paperTheme_ == xsf::PaperTheme::Normal);
    PaperSepiaItem().IsChecked(paperTheme_ == xsf::PaperTheme::Sepia);
    PaperDarkItem().IsChecked(paperTheme_ == xsf::PaperTheme::Dark);
    PaperMidnightItem().IsChecked(paperTheme_ == xsf::PaperTheme::Midnight);
    for(auto& tab:tabs_){tab->surface->setCoverPage(coverPage_);tab->surface->setPaperTheme(paperTheme_);}
    BrowserSplit().IsPaneOpen(!compact_&&widePaneOpen_);
    updateWindowLayout();updatePaneCommands();updateThemeGlyph();
}
void MainWindow::applySavedGeometry() {
    if(!diagnostics_.empty()||!savedGeometry_.valid||!hwnd_)return;
    RECT desired{savedGeometry_.x,savedGeometry_.y,
                 savedGeometry_.x+savedGeometry_.width,savedGeometry_.y+savedGeometry_.height};
    HMONITOR mon=MonitorFromRect(&desired,MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{sizeof(info)};
    RECT work{};
    if(mon&&GetMonitorInfoW(mon,&info))work=info.rcWork;
    else SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    const UINT dpi=GetDpiForWindow(hwnd_);
    const auto clamped=scout::clampWindowGeometry(savedGeometry_,work,MulDiv(640,dpi,96),MulDiv(480,dpi,96));
    SetWindowPos(hwnd_,nullptr,clamped.x,clamped.y,clamped.width,clamped.height,SWP_NOZORDER|SWP_NOACTIVATE);
    applySavedMaximize_=clamped.maximized;
}
void MainWindow::saveSettings() {
    if(settings_.empty())return;
    const fs::path target(settings_);
    std::error_code ec;fs::create_directories(target.parent_path(),ec);
    if(ec){OutputDebugStringW((L"XsfPDF preferences: "+scout::wide(ec.message())+L"\n").c_str());return;}
    fs::path temporary=target;
    temporary+=L".tmp."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(++settingsSaveSeq_);
    {
        std::ofstream out{temporary,std::ios::trunc};
        out<<"sidebar="<<(widePaneOpen_?1:0)
           <<"\nsidebarWidth="<<sidebarWidth_
           <<"\ntheme="<<(Root().RequestedTheme()==ElementTheme::Dark?"dark":Root().RequestedTheme()==ElementTheme::Light?"light":"system")
           <<"\ncoverPage="<<(coverPage_?1:0)
           <<"\npaperTheme="<<static_cast<int>(paperTheme_)
           <<"\nrestoreSession="<<(restoreSession_?1:0);
        if(diagnostics_.empty()&&hwnd_&&IsWindow(hwnd_)) {
            WINDOWPLACEMENT wp{sizeof(wp)};
            if(GetWindowPlacement(hwnd_,&wp)) {
                const auto& r=wp.rcNormalPosition;
                if(r.right>r.left&&r.bottom>r.top) {
                    out<<"\nwindowX="<<r.left<<"\nwindowY="<<r.top
                       <<"\nwindowWidth="<<(r.right-r.left)<<"\nwindowHeight="<<(r.bottom-r.top)
                       <<"\nwindowMaximized="<<(wp.showCmd==SW_SHOWMAXIMIZED?1:0);
                }
            }
        }
        out<<'\n';
        out.flush();
        if(!out) {
            out.close();
            fs::remove(temporary,ec);
            OutputDebugStringW(L"XsfPDF: could not write appearance preferences.\n");
            return;
        }
    }
    if(!MoveFileExW(temporary.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        fs::remove(temporary,ec);
        OutputDebugStringW(L"XsfPDF: could not atomically replace appearance preferences.\n");
    }
}
void MainWindow::saveSession() {
    if (!diagnostics_.empty() || sessionPath_.empty()) return;
    const fs::path target(sessionPath_);
    std::error_code ec;
    if (!restoreSession_) { fs::remove(target, ec); return; }
    fs::create_directories(target.parent_path(), ec);
    if (ec) return;
    fs::path temp = target;
    temp += L".tmp." + std::to_wstring(GetCurrentProcessId());
    {
        std::ofstream out{temp, std::ios::trunc};
        size_t activeSaved = 0, savedCount = 0;
        std::vector<std::wstring> paths;
        for (size_t i = 0; i < tabs_.size() && paths.size() < 16; ++i) {
            if (tabs_[i] && tabs_[i]->surface && !tabs_[i]->surface->path().empty()) {
                if (i == activeTab_) activeSaved = paths.size();
                paths.push_back(tabs_[i]->surface->path());
            }
        }
        savedCount = paths.size();
        out << activeSaved << '\n';
        for (const auto& p : paths) out << std::quoted(scout::utf8(p)) << '\n';
        out.flush();
        if (!out) { out.close(); fs::remove(temp, ec); return; }
        if (!savedCount) { out.close(); fs::remove(temp, ec); fs::remove(target, ec); return; }
    }
    if (!MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        fs::remove(temp, ec);
    }
}
void MainWindow::restoreSession() {
    if (!diagnostics_.empty() || sessionPath_.empty()) return;
    std::error_code ec;
    if (!fs::exists(sessionPath_, ec) || fs::file_size(sessionPath_, ec) > 128 * 1024) return;
    std::ifstream in{fs::path(sessionPath_)};
    const auto [paths,savedActive]=scout::readSession(in,[&](auto const& path){return fs::exists(path,ec);});
    if (paths.empty()) return;
    for (size_t i = 0; i < paths.size(); ++i) {
        if (i == 0) open(paths[i]);
        else createTab(false, paths[i]);
    }
    if (savedActive < tabs_.size() && savedActive != activeTab_) selectTab(savedActive);
}
void MainWindow::diagnostics() {
    if(diagnostics_.empty()||!surface_)return;
    if(chromePending_)syncInteractionChrome();
    surface_->maintenance(IsIconic(hwnd_)!=0);
    if(comparison_)comparison_->maintenance(IsIconic(hwnd_)!=0);
    PROCESS_MEMORY_COUNTERS_EX memory{sizeof(memory)};
    GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),sizeof(memory));
    size_t visibleThumbnails=0;
    if(ContactSheet().Visibility()==Visibility::Visible)
        for(auto const& [path,image]:thumbnailViews_)if(image.Source()) {
            const auto origin=image.TransformToVisual(ContactSheet()).TransformPoint({0,0});
            if(origin.Y>=0&&origin.Y+image.ActualHeight()<=ContactSheet().ActualHeight()&&
               origin.X>=0&&origin.X+image.ActualWidth()<=ContactSheet().ActualWidth())++visibleThumbnails;
        }
    size_t allWorkerBytes=0;
    for(auto const& t:tabs_)if(t&&t->surface)allWorkerBytes+=t->surface->workerPrivateBytes();
    if(comparison_)allWorkerBytes+=comparison_->workerPrivateBytes();
    if(thumbnails_)allWorkerBytes+=thumbnails_->privateBytes();
    if(pageThumbRenderer_)allWorkerBytes+=pageThumbRenderer_->privateBytes();
    Media::Imaging::WriteableBitmap firstThumb{nullptr};
    if(auto it=pageThumbViews_.find(0);it!=pageThumbViews_.end())
        firstThumb=it->second.Source().try_as<Media::Imaging::WriteableBitmap>();
    double lastMarkerTop=-1;
    for(auto marker:SearchMarkers().Children())lastMarkerTop=std::max(lastMarkerTop,Canvas::GetTop(marker));
    std::ofstream out{fs::path(diagnostics_)};
    out<<"{\"ui\":\"WinUI 3\","<<surface_->diagnostics()
       <<",\"tabCount\":"<<tabs_.size()<<",\"activeTab\":"<<activeTab_
       <<",\"displayIntervalMs\":"<<refreshIntervalMs_
       <<",\"sidebarVisible\":"<<(BrowserSplit().IsPaneOpen()?"true":"false")
       <<",\"sidebarTab\":"<<sidebarTab_
       <<",\"railWorkerPid\":"<<(pageThumbRenderer_?pageThumbRenderer_->pid():0)
       <<",\"railPages\":"<<pageThumbsCount_
       <<",\"firstThumbWidth\":"<<(firstThumb?firstThumb.PixelWidth():0)
       <<",\"firstThumbHeight\":"<<(firstThumb?firstThumb.PixelHeight():0)
       <<",\"markerTrackHeight\":"<<VerticalBar().ActualHeight()<<",\"lastMarkerTop\":"<<lastMarkerTop
       <<",\"fullscreen\":"<<(fullscreen_?"true":"false")
       <<",\"compactLayout\":"<<(compact_?"true":"false")<<",\"wideSidebarVisible\":"<<(widePaneOpen_?"true":"false")
       <<",\"sidebarWidth\":"<<BrowserSplit().OpenPaneLength()<<",\"preferredSidebarWidth\":"<<sidebarWidth_
       <<",\"theme\":"<<xsf::json(Root().ActualTheme()==ElementTheme::Dark?L"Dark":L"Light")
       <<",\"folder\":"<<xsf::json(folder_)<<",\"folderError\":"<<xsf::json(folderError_)
       <<",\"files\":"<<files_->size()<<",\"folderNodes\":"<<folders_.size()
       <<",\"folderBatches\":"<<folderBatches_<<",\"folderBatchesQueued\":"<<folderQueue_.size()
       <<",\"touchGestures\":"<<touchGestures_<<",\"touchPinches\":"<<touchPinches_
       <<",\"swipeTurns\":"<<swipeTurns_<<",\"wheelZoomEvents\":"<<wheelZooms_
       <<",\"comparisonOpen\":"<<(comparison_?"true":"false")<<",\"comparisonPage\":"<<(comparison_?comparison_->page()+1:0)
       <<",\"comparisonReady\":"<<(comparison_&&comparison_->count()&&!comparison_->loading()?"true":"false")
       <<",\"comparisonWorkerPid\":"<<(comparison_?comparison_->workerPid():0)
       <<",\"totalWorkerPrivateBytes\":"<<allWorkerBytes
       <<",\"comparisonZoom\":"<<(comparison_?comparison_->zoom():0)
       <<",\"comparisonWidth\":"<<(comparison_?comparison_->width():0)<<",\"comparisonHeight\":"<<(comparison_?comparison_->height():0)
       <<",\"comparisonMode\":"<<xsf::json(compareMode_==CompareMode::Wipe?L"Wipe":compareMode_==CompareMode::Overlay?L"Overlay":compareMode_==CompareMode::Difference?L"Difference":L"Side by side")
       <<",\"comparisonLinked\":"<<(LinkViews().IsChecked().Value()?"true":"false")<<",\"wipeFraction\":"<<wipe_.fraction()
       <<",\"comparisonSurface\":"<<(comparison_?"{"+comparison_->diagnostics()+"}":"null")
       <<",\"thumbnailCacheCount\":"<<thumbnailCache_.size()
       <<",\"visibleThumbnailCount\":"<<visibleThumbnails
       <<",\"copyRequests\":"<<copyRequests_<<",\"copySucceeded\":"<<copySucceeded_
       <<",\"quickLook\":"<<(quickLook_?"true":"false")
       <<",\"privateBytes\":"<<memory.PrivateUsage<<",\"workingSetBytes\":"<<memory.WorkingSetSize
       <<",\"handles\":"<<GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS)<<"}";
    out.flush();if(!out)showError(L"Could not write diagnostic snapshot.");
}
LRESULT CALLBACK MainWindow::subclass(HWND h,UINT message,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
    auto* self=reinterpret_cast<MainWindow*>(data);
    if(message==WM_GETMINMAXINFO) {
        auto* info=reinterpret_cast<MINMAXINFO*>(lp);
        const auto result=DefSubclassProc(h,message,wp,lp);
        const auto dpi=GetDpiForWindow(h);
        info->ptMinTrackSize={MulDiv(640,dpi,96),MulDiv(480,dpi,96)};
        if(!self->diagnostics_.empty()) {
            info->ptMaxTrackSize={16384,16384};
        }
        return result;
    }
    if(message==WM_EXITSIZEMOVE&&self->diagnostics_.empty()&&!self->fullscreen_&&self->geomSaveTimer_) {
        self->geomSaveTimer_.Start();
    }
    if(message==scout::RenderMessage){
        for(auto& t:self->tabs_)if(t&&t->surface)t->surface->receive();
        if(self->comparison_)self->comparison_->receive();
        self->receiveThumbnails();
        self->receivePageThumbs();
        return 0;
    }
    if(message==WM_APP+5){for(auto& t:self->tabs_)if(t&&t->surface)t->surface->inspectFile();if(self->comparison_)self->comparison_->inspectFile();return 0;}
    if(message==WM_POWERBROADCAST&&(wp==PBT_APMRESUMEAUTOMATIC||wp==PBT_APMRESUMESUSPEND)) {
        if(self->graphics_)self->graphics_->discard();
        for(auto& t:self->tabs_)if(t&&t->surface)t->surface->recoverGraphics();
        if(self->comparison_)self->comparison_->recoverGraphics();
    }
    if(message==WM_SIZE&&self->surface_) {
        const bool minimized=wp==SIZE_MINIMIZED;
        for(size_t i=0;i<self->tabs_.size();++i)
            if(self->tabs_[i]&&self->tabs_[i]->surface)
                self->tabs_[i]->surface->maintenance(minimized||(i!=self->activeTab_&&self->tabs_.size()>4), i!=self->activeTab_);
        if(self->comparison_)self->comparison_->maintenance(minimized);
    }
    if(message==scout::BrowseMessage){self->receiveFolders();return 0;}
    if(message==WM_APP+30){self->diagnostics();return 0;}
    if(message==WM_APP+31&&!self->diagnostics_.empty()&&self->surface_){self->surface_->resetInputTiming();return 0;}
    if(message==WM_COMMAND&& !self->diagnostics_.empty()){self->command(LOWORD(wp));return 0;}
    if(message==WM_COPYDATA) {
        auto* c=reinterpret_cast<COPYDATASTRUCT*>(lp);
        if(c&&c->cbData>=2&&c->cbData<=65536&&c->cbData%2==0&&c->lpData) {
            auto* p=static_cast<wchar_t*>(c->lpData);
            if(!p[c->cbData/2-1]) {
                if(c->dwData==1)self->open(p);
                else if(c->dwData==2)self->folder(p);
                else if(c->dwData==3&&!self->diagnostics_.empty()){self->PageBox().Text(p);self->command(133);}
                else if(c->dwData==4&&!self->diagnostics_.empty()&&self->surface_){self->surface_->find(p);}
                else if(c->dwData==5&&!self->diagnostics_.empty()){self->compareFile(p);}
                else if(c->dwData==scout::SingleInstance::OpenTabData) {
                    if(*p)self->openInNewTab(p);
                    if(IsIconic(h))ShowWindow(h,SW_RESTORE);
                    SetForegroundWindow(h);
                }
                else if(c->dwData==scout::SingleInstance::ActivateData) {
                    if(IsIconic(h))ShowWindow(h,SW_RESTORE);
                    SetForegroundWindow(h);
                }
                else return FALSE;
                return TRUE;
            }
        }
        return FALSE;
    }
    if(message==WM_MOUSEWHEEL && !(self->compact_&&self->BrowserSplit().IsPaneOpen()) &&
       ((LOWORD(wp)&MK_CONTROL)||!self->diagnostics_.empty()) && self->surface_ &&
       self->activeTab_<self->tabs_.size() && self->tabs_[self->activeTab_]->panel.XamlRoot()) {
        POINT p{static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))};
        ScreenToClient(h,&p);
        auto route=[&](const SwapChainPanel& panel,xsf::PdfSurface& s,bool after) {
            const auto origin=panel.TransformToVisual(self->Root()).TransformPoint({0,0});
            const double dpi=s.dpi(),x=p.x-origin.X*dpi,y=p.y-origin.Y*dpi;
            if(x<0||y<0||x>=s.width()||y>=s.height())return false;
            if(after&&self->compareMode_==CompareMode::Wipe&&x/dpi<self->wipe_.cut(panel.ActualWidth(),dpi))return false;
            self->wheelView(s,static_cast<short>(HIWORD(wp))/120.0,(LOWORD(wp)&MK_CONTROL)!=0,(LOWORD(wp)&MK_SHIFT)!=0,x,y,false);
            return true;
        };
        if(self->comparison_&&self->compareMode_!=CompareMode::Overlay&&self->compareMode_!=CompareMode::Difference&&
           route(self->ComparePanel(),*self->comparison_,true))return 0;
        if(route(self->tabs_[self->activeTab_]->panel,*self->surface_,false))return 0;
    }
    if(message==WM_MOUSEWHEEL&&!self->diagnostics_.empty()&&self->surface_&&!(self->compact_&&self->BrowserSplit().IsPaneOpen())) {
        const double turns=static_cast<short>(HIWORD(wp))/120.0;
        if(!(LOWORD(wp)&MK_CONTROL)) {
            self->surface_->pan(self->surface_->x(),self->surface_->y()-turns*96*self->surface_->dpi());
            return 0;
        }
    }
    return DefSubclassProc(h,message,wp,lp);
}
}
