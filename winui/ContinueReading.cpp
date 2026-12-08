#include "pch.h"
#include "MainWindow.xaml.h"

using namespace winrt;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using scout::ReadingHistory;

namespace winrt::XsfPDF::implementation {
void MainWindow::recentNotice(const std::wstring& text) {
    RecentNotice().Text(text);
    RecentNotice().Visibility(text.empty()?Visibility::Collapsed:Visibility::Visible);
}

void MainWindow::updateRecent(bool reload) {
    if(!history_)return;
    std::vector<ReadingHistory::Entry> entries;
    try {
        if(reload)history_->refresh();
        entries=history_->recent();
        ShowRecentItem().IsChecked(!history_->hidden());
    }catch(const std::exception& e){recentNotice(scout::wide(e.what()));}

    if(entries!=displayedRecent_) {
        if(focusWithin(ContinueSection()))EmptyOpenButton().Focus(FocusState::Programmatic);
        RecentEntries().Children().Clear();
        displayedRecent_=entries;
        for(const auto& entry:entries) {
            const auto name=std::filesystem::path(entry.path).filename().wstring();
            const auto page=L"Page "+std::to_wstring(static_cast<int64_t>(entry.state.page)+1);
            Button button;
            button.HorizontalAlignment(HorizontalAlignment::Stretch);
            button.HorizontalContentAlignment(HorizontalAlignment::Stretch);
            button.MinHeight(36);
            Automation::AutomationProperties::SetName(button,name+L", "+page);
            Grid row;ColumnDefinition fileColumn,pageColumn;
            fileColumn.Width({1,GridUnitType::Star});pageColumn.Width({1,GridUnitType::Auto});
            row.ColumnDefinitions().Append(fileColumn);row.ColumnDefinitions().Append(pageColumn);row.ColumnSpacing(8);
            TextBlock label,pageLabel;
            label.Text(name);label.TextTrimming(TextTrimming::CharacterEllipsis);
            pageLabel.Text(page);Grid::SetColumn(pageLabel,1);
            row.Children().Append(label);row.Children().Append(pageLabel);button.Content(row);
            button.Click([this,entry](auto const&,auto const&){resumeRecent(entry);});
            RecentEntries().Children().Append(button);
        }
    }
    ContinueSection().Visibility(surface_->path().empty()&&!entries.empty()?Visibility::Visible:Visibility::Collapsed);
}

void MainWindow::setRecentHidden(bool hidden) {
    if(!history_)return;
    ++resumeRequest_;
    try {
        history_->setHidden(hidden);updateRecent(false);
        recentNotice(hidden?L"Continue Reading hidden. Show it again from Reading tools.":L"");
    }catch(const std::exception& e){ShowRecentItem().IsChecked(!history_->hidden());showError(scout::wide(e.what()));}
}

void MainWindow::clearHistory() {
    if(!history_)return;
    ++resumeRequest_;
    try {
        history_->clear();historyDirty_=false;
        rememberedPath_=surface_->path();rememberedState_=surface_->readingState();
        updateRecent(false);recentNotice(L"Reading history cleared.");StatusText().Text(L"Reading history cleared.");
    }catch(const std::exception& e){showError(scout::wide(e.what()));}
}

fire_and_forget MainWindow::resumeRecent(ReadingHistory::Entry entry) {
    auto weak=get_weak();auto queue=DispatcherQueue();const auto ticket=++resumeRequest_;
    recentNotice(L"Checking the saved file...");
    co_await resume_background();
    const auto available=ReadingHistory::check(entry);
    queue.TryEnqueue([weak,ticket,available,entry=std::move(entry)] {
        auto self=weak.get();
        if(!self||self->stopped_||self->resumeRequest_!=ticket)return;
        self->updateRecent(true);
        if(std::none_of(self->displayedRecent_.begin(),self->displayedRecent_.end(),[&](const auto& e){
            return e.path==entry.path&&e.state.identity==entry.state.identity;
        })){self->recentNotice(L"Reading history changed. Choose a current entry.");return;}
        if(available!=ReadingHistory::Availability::Same) {
            self->recentNotice(available==ReadingHistory::Availability::Changed?
                L"This PDF changed since you read it. Use Open PDF to open the new version without its old position.":
                L"This PDF is missing or unavailable. Use Open PDF to locate it, or try again later.");
            return;
        }
        self->open(entry.path);self->CanvasFocus().Focus(FocusState::Programmatic);
    });
}
}
