# Target only this checkout's staged viewer and generated fixtures. Never send
# global input, use the clipboard or consult the user's settings/history.
param([string]$ProbeDesktop)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class ReaderProbe {
 [StructLayout(LayoutKind.Sequential,CharSet=CharSet.Unicode)] struct Startup {
   public int size;public string reserved,desktop,title;public int x,y,w,h,cols,rows,fill,flags;
   public short show,reserved2;public IntPtr data,input,output,error;
 }
 [StructLayout(LayoutKind.Sequential)] struct Child {public IntPtr process,thread;public int pid,tid;}
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern bool CreateProcess(string app,System.Text.StringBuilder command,IntPtr pa,IntPtr ta,bool inherit,uint flags,IntPtr env,string cwd,ref Startup si,out Child child);
 [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
 public static int Start(string exe,string args,string desktop) {
   var si=new Startup{size=Marshal.SizeOf(typeof(Startup)),desktop=desktop};Child child;
   if(!CreateProcess(exe,new System.Text.StringBuilder("\""+exe+"\" "+args),IntPtr.Zero,IntPtr.Zero,false,0,IntPtr.Zero,null,ref si,out child))
     throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
   CloseHandle(child.process);CloseHandle(child.thread);return child.pid;
 }
 delegate bool EnumProc(IntPtr w,IntPtr p);
 [DllImport("user32.dll")] static extern bool EnumThreadWindows(int tid,EnumProc cb,IntPtr p);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr w,System.Text.StringBuilder text,int n);
 public static IntPtr Window(int pid) {
   IntPtr window=IntPtr.Zero;
   foreach(System.Diagnostics.ProcessThread t in System.Diagnostics.Process.GetProcessById(pid).Threads){
     EnumThreadWindows(t.Id,delegate(IntPtr w,IntPtr p) {
       var name=new System.Text.StringBuilder(256);GetClassName(w,name,256);
       if(name.ToString()=="WinUIDesktopWin32WindowClass"){window=w;return false;}return true;
     },IntPtr.Zero);
     if(window!=IntPtr.Zero)break;
   }
   return window;
 }
 [StructLayout(LayoutKind.Sequential)] struct Data {public IntPtr Kind;public int Size;public IntPtr Text;}
 [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr w,uint m,IntPtr wp,IntPtr lp,uint flags,uint timeout,out IntPtr reply);
 [DllImport("user32.dll")] public static extern bool ShowWindowAsync(IntPtr w,int command);
 [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr w);
 [StructLayout(LayoutKind.Sequential)] struct Gui {public int size,flags;public IntPtr active,focus,capture,menu,move,caret;public int l,t,r,b;}
 [DllImport("user32.dll")] static extern bool GetGUIThreadInfo(uint thread,ref Gui gui);
 [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr w,out uint pid);
 [DllImport("user32.dll")] static extern bool PostMessage(IntPtr w,uint msg,IntPtr wp,IntPtr lp);
 public static void Enter(IntPtr window,int expectedPid) {
   uint pid;var gui=new Gui{size=Marshal.SizeOf(typeof(Gui))};
   if(!GetGUIThreadInfo(GetWindowThreadProcessId(window,out pid),ref gui)||gui.focus==IntPtr.Zero||
      GetWindowThreadProcessId(gui.focus,out pid)==0||pid!=(uint)expectedPid)
     throw new Exception("No focused window belonging to the test process.");
   if(!PostMessage(gui.focus,0x100,(IntPtr)13,(IntPtr)0x001C0001)||
      !PostMessage(gui.focus,0x101,(IntPtr)13,(IntPtr)unchecked((int)0xC01C0001)))
     throw new Exception("Could not post Enter to the test window.");
 }
 public static void Text(IntPtr w,int kind,string text) {
   IntPtr p=Marshal.StringToHGlobalUni(text),d=Marshal.AllocHGlobal(Marshal.SizeOf(typeof(Data)));
   try {
     Marshal.StructureToPtr(new Data{Kind=(IntPtr)kind,Size=(text.Length+1)*2,Text=p},d,false);IntPtr result;
     if(SendMessageTimeout(w,0x4a,IntPtr.Zero,d,2,3000,out result)==IntPtr.Zero||result==IntPtr.Zero)throw new Exception("Test viewer rejected input.");
   }finally{Marshal.FreeHGlobal(d);Marshal.FreeHGlobal(p);}
 }
}
'@
$exe=(Resolve-Path "$PSScriptRoot\..\build\winui-bin\XsfPDF.exe").Path
$fixtures=(Resolve-Path "$PSScriptRoot\fixtures").Path
foreach($name in 'Showcase.pdf','Scanned.pdf','Restricted.pdf','Second.pdf'){
    if(!(Test-Path -LiteralPath (Join-Path $fixtures $name))){throw "Missing generated fixture: $name. Run the native tests first."}
}
$run=Join-Path "$PSScriptRoot\..\build\reader-uia" ([guid]::NewGuid().ToString('N'))
[void](New-Item -ItemType Directory -Force $run)
$diag=Join-Path $run 'diagnostics.json'
$arguments="--diagnostics `"$diag`" `"$(Join-Path $fixtures 'Showcase.pdf')`""
$proc=if($ProbeDesktop){Get-Process -Id ([ReaderProbe]::Start($exe,$arguments,$ProbeDesktop))}
      else {Start-Process $exe -ArgumentList $arguments -PassThru}
function Until([scriptblock]$check,[string]$why) {
    $deadline=(Get-Date).AddSeconds(25)
    do {
        if($proc.HasExited){throw "Test viewer exited ($($proc.ExitCode)): $why"}
        try{$value=&$check;if($value){return $value}}catch [System.Windows.Automation.ElementNotAvailableException]{}
        Start-Sleep -Milliseconds 80
    }while((Get-Date) -lt $deadline)
    throw "Timed out: $why"
}
function Element([string]$value,[switch]$Name) {
    $prop=if($Name){[System.Windows.Automation.AutomationElement]::NameProperty}else{[System.Windows.Automation.AutomationElement]::AutomationIdProperty}
    $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,[System.Windows.Automation.PropertyCondition]::new($prop,$value))
}
function InvokeElement($e){$e.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()}
function PageText {
    $e=Element PageText
    if($e){$e.GetCurrentPattern([System.Windows.Automation.TextPattern]::Pattern).DocumentRange.GetText(-1)}
}
function OpenFixture([string]$name){[ReaderProbe]::Text($hwnd,1,(Join-Path $fixtures $name))}
try {
    $hwnd=Until {$w=[ReaderProbe]::Window($proc.Id);if($w -ne [IntPtr]::Zero){$w}} 'staged document window'
    $root=[System.Windows.Automation.AutomationElement]::FromHandle($hwnd)
    InvokeElement (Until {Element ReadPage} 'visible Page text action')
    [void](Until {(PageText) -match 'XsfPDF / Page 1\b'} 'readable UIA TextPattern range')
    InvokeElement (Element ReaderMenu)
    InvokeElement (Until { $e=Element PrintDocument;if($e -and $e.Current.IsEnabled){$e} } 'enabled Print command')
    [void](Until {Element 'Choose printer...' -Name} 'print sizing setup')
    InvokeElement (Element 'Cancel' -Name)
    [void](Until {!(Element 'Choose printer...' -Name)} 'print setup cancelled without opening a printer')
    [void][ReaderProbe]::ShowWindowAsync($hwnd,6)
    [void](Until {[ReaderProbe]::IsIconic($hwnd) -and (PageText) -notmatch 'XsfPDF / Page' -and !(Element InternalPageLink)} 'minimize discards old text and links')
    [void][ReaderProbe]::ShowWindowAsync($hwnd,9)
    [void](Until {(PageText) -match 'XsfPDF / Page 1\b'} 'restored text re-extracted')
    $link=Until {Element InternalPageLink} 'internal link peer'
    if($link.Current.Name -notmatch 'go to page 12'){throw "Unlabelled internal link: $($link.Current.Name)"}
    $allLinks=$root.FindAll([System.Windows.Automation.TreeScope]::Descendants,
        [System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::AutomationIdProperty,'InternalPageLink'))
    if($allLinks.Count -ne 1){throw 'External action exposed alongside the internal link.'}
    InvokeElement $link
    [void](Until {(PageText) -match 'XsfPDF / Page 12\b' -and !(Element InternalPageLink)} 'invoked link moves to last page and clears old link')
    [void](Until {(Element PageText).Current.HasKeyboardFocus} 'focus returns to current text after link navigation')
    [ReaderProbe]::Text($hwnd,3,'7')
    [void](Until {(PageText) -match 'XsfPDF / Page 7\b'} 'page navigation updates text')
    InvokeElement (Element 'Find text' -Name)
    (Until {Element FindText} 'find box').GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue('page')
    [void](Until {(Element FindStatus).Current.Name -eq '24 matches'} 'bounded find totals')
    InvokeElement (Element 'Next match' -Name)
    [void](Until {(Element FindStatus).Current.Name -eq '1 of 24' -and (PageText) -match 'XsfPDF / Page 7\b'} 'first match starts on visible page')
    InvokeElement (Element 'Previous match' -Name)
    [void](Until {(Element FindStatus).Current.Name -eq '24 of 24' -and (PageText) -match 'XsfPDF / Page 6\b'} 'previous match wraps once')
    InvokeElement (Element 'Jump to search result' -Name)
    $group=Until {Element 'Page 7: 2 matches' -Name} 'visible-page results group'
    $group.GetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern).Expand()
    $item=Until {
        $tree=Element FindResults
        if($tree) {
            $items=$tree.FindAll([System.Windows.Automation.TreeScope]::Descendants,
                [System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::ControlTypeProperty,[System.Windows.Automation.ControlType]::TreeItem))
            foreach($candidate in $items) {
                if($candidate.Current.Name -match 'Page 7 of 12'){ return $candidate }
            }
        }
    } 'individual snippet jump targets'
    $item.SetFocus()
    [ReaderProbe]::Enter($hwnd,$proc.Id)
    [void](Until {(Element FindStatus).Current.Name -eq '2 of 24' -and (PageText) -match 'XsfPDF / Page 7\b'} 'keyboard jump to the second hit on page seven')
    $watched=Join-Path $run 'watched.pdf'
    Copy-Item (Join-Path $fixtures 'Second.pdf') $watched
    [ReaderProbe]::Text($hwnd,1,$watched)
    [void](Until {(PageText) -match 'Page 1 of 3' -and (Element InternalPageLink)} 'generated file before replacement')
    Copy-Item (Join-Path $fixtures 'Scanned.pdf') $watched -Force
    [void](Until {(PageText) -match 'changed on disk' -and !(Element InternalPageLink)} 'file replacement invalidates readable text and destinations')
    OpenFixture 'Restricted.pdf'
    $pw=Until {
        $root.FindFirst([System.Windows.Automation.TreeScope]::Descendants,
            [System.Windows.Automation.PropertyCondition]::new([System.Windows.Automation.AutomationElement]::IsPasswordProperty,$true))
    } 'fixture password field'
    $pw.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue('fixture-password')
    InvokeElement (Element 'Unlock' -Name)
    [void](Until {(PageText) -match 'does not permit' -and (PageText) -notmatch 'XsfPDF / Page' -and (Element InternalPageLink)} 'restricted text, permitted link')
    OpenFixture 'Second.pdf';OpenFixture 'Scanned.pdf'
    [void](Until {(PageText) -match 'No text layer' -and (PageText) -notmatch 'XsfPDF / Page' -and !(Element InternalPageLink)} 'raster-only page, without stale text or actions')
    InvokeElement (Element 'Close PDF' -Name)
    [void](Until {(PageText) -match 'No document is open' -and !(Element InternalPageLink)} 'closing invalidates the accessible page')
    Write-Host 'Reader UIA checks passed: TextPattern, print setup/cancel, focused Invoke link, minimize/restore, wrapped find, grouped Enter jump, replacement, restrictions, image-only scan and close.'
}catch{
    if($root){
        $ids=@($root.FindAll([System.Windows.Automation.TreeScope]::Descendants,[System.Windows.Automation.Condition]::TrueCondition)|
            ForEach-Object {$_.Current.AutomationId}|Where-Object {$_}|Select-Object -First 30)
        Write-Host "Staged window '$($root.Current.Name)' ($($root.Current.ClassName)); UIA IDs: $($ids -join ', ')"
    }
    throw
}finally{
    if(!$proc.HasExited){[void]$proc.CloseMainWindow();if(!$proc.WaitForExit(5000)){Stop-Process -Id $proc.Id}}
}
