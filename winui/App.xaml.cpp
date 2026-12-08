#include "pch.h"
#include "App.xaml.h"
#include "MainWindow.xaml.h"
namespace winrt::XsfPDF::implementation {
static void reportStartupError(hresult_error const& error) {
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr,exe,static_cast<DWORD>(std::size(exe)));
    std::ofstream out(std::filesystem::path(exe).parent_path()/L"startup-error.txt");
    out<<"HRESULT 0x"<<std::hex<<static_cast<unsigned>(error.code())<<"\n"<<to_string(error.message())<<"\n";
    out.flush();
    OutputDebugStringW(error.message().c_str());
    MessageBoxW(nullptr,error.message().c_str(),L"XsfPDF could not start",MB_OK|MB_ICONERROR);
}
App::App() {
    InitializeComponent();
    UnhandledException([](auto const&, Microsoft::UI::Xaml::UnhandledExceptionEventArgs const& e) {
        OutputDebugStringW(e.Message().c_str());
        wchar_t exe[32768]{};
        GetModuleFileNameW(nullptr,exe,static_cast<DWORD>(std::size(exe)));
        std::ofstream out(std::filesystem::path(exe).parent_path()/L"startup-error.txt");
        out<<to_string(e.Message())<<'\n';
        out.flush();
        MessageBoxW(nullptr, e.Message().c_str(), L"XsfPDF UI error", MB_OK | MB_ICONERROR);
    });
}
void App::OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const&) {
    try {
        bool diagnosticsMode = false;
        std::vector<std::wstring> paths;
        int argc = 0;
        if (auto argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
            for (int i = 1; i < argc; ++i) {
                if (wcscmp(argv[i], L"--diagnostics") == 0 && i + 1 < argc) {
                    diagnosticsMode = true;
                    ++i;
                } else if (argv[i][0] != L'-') {
                    paths.emplace_back(argv[i]);
                }
            }
            LocalFree(argv);
        }
        scout::SingleInstance::StartupGate startupGate;
        if (!diagnosticsMode) {
            startupGate.acquire(5000);
            if (scout::SingleInstance::tryHandoff(paths)) {
                Exit();
                return;
            }
        }
        window_ = make<MainWindow>();
        window_.Activate();
    } catch(hresult_error const& error) { reportStartupError(error); Exit(); }
}
}
