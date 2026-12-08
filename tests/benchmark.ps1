param(
    [string]$Executable=(Join-Path $PSScriptRoot '..\build\winui-bin\XsfPDF.exe'),
    [string]$Label='baseline',
    [switch]$IncludeScans
)
$ErrorActionPreference='Stop'
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class BenchNative {
 [StructLayout(LayoutKind.Sequential)] struct Data { public IntPtr Kind; public int Size; public IntPtr Text; }
 public delegate bool EnumProc(IntPtr w,IntPtr p);
 [DllImport("user32.dll")] static extern bool EnumThreadWindows(int tid,EnumProc cb,IntPtr p);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr w,System.Text.StringBuilder text,int n);
 public static IntPtr FindWindow(int pid) {
   IntPtr found=IntPtr.Zero;
   foreach(System.Diagnostics.ProcessThread t in System.Diagnostics.Process.GetProcessById(pid).Threads) {
     EnumThreadWindows(t.Id,(w,p)=>{var s=new System.Text.StringBuilder(256);GetClassName(w,s,256);if(s.ToString()=="WinUIDesktopWin32WindowClass"){found=w;return false;}return true;},IntPtr.Zero);
     if(found!=IntPtr.Zero)break;
   }
   return found;
 }
 [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr h,uint m,IntPtr w,IntPtr l,uint flags,uint timeout,out IntPtr result);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
 public static void Send(IntPtr h,uint m,int w=0) {IntPtr r;if(SendMessageTimeout(h,m,(IntPtr)w,IntPtr.Zero,2,3000,out r)==IntPtr.Zero)throw new Exception("Test shell unresponsive.");}
 public static void Open(IntPtr h,string path) {
   IntPtr p=Marshal.StringToHGlobalUni(path),d=Marshal.AllocHGlobal(Marshal.SizeOf(typeof(Data)));
   try{Marshal.StructureToPtr(new Data{Kind=(IntPtr)1,Size=(path.Length+1)*2,Text=p},d,false);IntPtr r;
     if(SendMessageTimeout(h,0x4a,IntPtr.Zero,d,2,3000,out r)==IntPtr.Zero)throw new Exception("Open timed out.");
   }finally{Marshal.FreeHGlobal(p);Marshal.FreeHGlobal(d);}
 }
}
'@
$dir=Join-Path $PSScriptRoot 'benchmark-results'
New-Item -ItemType Directory -Force $dir|Out-Null
$runs=[Collections.Generic.List[object]]::new()
$owned=[Collections.Generic.List[object]]::new()
function Snapshot($app) {
    if($app.process.HasExited){throw 'Test viewer exited.'}
    [BenchNative]::Send($app.hwnd,0x801e)
    Get-Content $app.diag -Raw|ConvertFrom-Json
}
function GpuUsage([int]$processId) {
    try {
        $paths=@("\GPU Process Memory(pid_${processId}_*)\Local Usage","\GPU Process Memory(pid_${processId}_*)\Non Local Usage")
        $samples=(Get-Counter -Counter $paths -ErrorAction Stop).CounterSamples
        $local=($samples|Where-Object {$_.Path -match '\\local usage$'}|Measure-Object CookedValue -Sum).Sum
        $nonlocal=($samples|Where-Object {$_.Path -match '\\non local usage$'}|Measure-Object CookedValue -Sum).Sum
        return [pscustomobject]@{available=$true;localBytes=$local;nonLocalBytes=$nonlocal}
    }catch {return [pscustomobject]@{available=$false;reason='Windows GPU process counters unavailable for this test process.'}}
}
function Launch([int]$index) {
    $file=Join-Path $dir "live-$index.json"
    foreach($suffix in '','.history','.settings'){if(Test-Path -LiteralPath "$file$suffix"){Remove-Item -LiteralPath "$file$suffix"}}
    $clock=[Diagnostics.Stopwatch]::StartNew()
    $p=Start-Process $Executable -ArgumentList "--diagnostics `"$file`"" -PassThru
    $app=[pscustomobject]@{process=$p;hwnd=[IntPtr]::Zero;diag=$file;startupMs=0}
    $owned.Add($app)
    if(!$p.WaitForInputIdle(20000)){throw 'Launch input timeout.'}
    do{$p.Refresh();if($p.HasExited){throw 'Launch failed.'};$app.hwnd=[BenchNative]::FindWindow($p.Id);if($app.hwnd -eq [IntPtr]::Zero){Start-Sleep -Milliseconds 10}}while($app.hwnd -eq [IntPtr]::Zero -and $clock.ElapsedMilliseconds -lt 20000)
    do{$s=Snapshot $app;if($s.frames -gt 0){break};Start-Sleep -Milliseconds 10}while($clock.ElapsedMilliseconds -lt 20000)
    $app.startupMs=$clock.Elapsed.TotalMilliseconds
    return $app
}
function NativeReady($app,[string]$path) {
    $deadline=(Get-Date).AddSeconds(30)
    do {
        $s=Snapshot $app
        if($s.error){throw $s.error}
        if($s.document -eq $path -and !$s.loading -and !$s.pendingPaint -and !$s.missingVisibleTiles -and $s.nativeFrameComplete){return $s}
        Start-Sleep -Milliseconds 20
    }while((Get-Date)-lt$deadline)
    throw "Native cache warm-up timed out: $path"
}
function CachedInteractions($app) {
    if((Snapshot $app).PSObject.Properties.Name -notcontains 'inputNativeCacheSamples') {
        return @{available=$false;reason='Build has no isolated successful-submit/cache diagnostics.'}
    }
    $pdf=Join-Path $PSScriptRoot 'fixtures\Showcase.pdf'
    [BenchNative]::Open($app.hwnd,$pdf)
    $null=NativeReady $app $pdf
    [BenchNative]::Send($app.hwnd,0x111,110) # single page
    [BenchNative]::Send($app.hwnd,0x111,124) # actual size
    $view=NativeReady $app $pdf
    $result=[ordered]@{available=$true;fixture='Showcase.pdf';viewWidth=$view.viewWidth;viewHeight=$view.viewHeight}
    foreach($gesture in 'zoom','pan') {
        if($gesture -eq 'zoom') {
            $message=0x111;$out=121;$back=120
        } else {
            $message=0x20a
            $out=if($view.layoutHeight-$view.viewHeight-$view.offsetY -ge $view.offsetY){-120*65536}else{120*65536}
            $back=-$out
        }
        # Refine both endpoints before measuring. A cache miss or a coalesced-away
        # endpoint is reported, not silently counted as a fast cached sample.
        [BenchNative]::Send($app.hwnd,$message,$out);$other=NativeReady $app $pdf
        if(($gesture -eq 'zoom' -and $other.zoom -eq $view.zoom) -or ($gesture -eq 'pan' -and $other.offsetY -eq $view.offsetY)){
            throw "$gesture warm-up did not move the view."
        }
        [BenchNative]::Send($app.hwnd,$message,$back);$view=NativeReady $app $pdf
        [BenchNative]::Send($app.hwnd,0x801f)
        $before=Snapshot $app
        if($before.inputSamples -ne 0){throw 'Input phase counters did not reset.'}
        for($i=0;$i -lt 20;$i++) {
            [BenchNative]::Send($app.hwnd,$message,$out);Start-Sleep -Milliseconds 24
            [BenchNative]::Send($app.hwnd,$message,$back);Start-Sleep -Milliseconds 24
        }
        $view=NativeReady $app $pdf
        $qualified=$view.inputSamples -eq 40 -and $view.inputNativeCacheSamples -eq 40 -and $view.displayIntervalMs -gt 0
        $result[$gesture]=[ordered]@{
            sent=40;successfulInputSubmits=$view.inputSamples;nativeCacheSubmits=$view.inputNativeCacheSamples
            inputToSubmitP95Ms=$view.inputToFrameP95Ms;inputToSubmitMaxMs=$view.inputToFrameMaxMs
            displayIntervalMs=$view.displayIntervalMs;busyPresents=$view.busyPresents-$before.busyPresents
            qualified=$qualified;withinOneRefresh=($qualified -and $view.inputToFrameP95Ms -le $view.displayIntervalMs)
        }
    }
    return $result
}
try {
    for($run=0;$run -lt 3;$run++) {
        $app=Launch $run
        $opens=@()
        $fixtures=@('Showcase.pdf','Busy vectors.pdf','Many pages.pdf','Landscape.pdf','Huge page.pdf','Second.pdf','Showcase.pdf')
        if($IncludeScans){$fixtures+='Scanned.pdf'}
        foreach($fixture in $fixtures) {
            $clock=[Diagnostics.Stopwatch]::StartNew()
            $path=Join-Path $PSScriptRoot "fixtures\$fixture"
            [BenchNative]::Open($app.hwnd,$path)
            $first=0
            do {
                $s=Snapshot $app
                if($s.error){throw $s.error}
                if($s.document -eq $path -and !$first -and $s.firstPaintMs -gt 0){$first=$clock.Elapsed.TotalMilliseconds}
                if($first -and !$s.loading -and !$s.pendingPaint -and $s.pages -gt 0 -and !$s.missingVisibleTiles -and $s.nativeFrameComplete){break}
                Start-Sleep -Milliseconds 20
            }while($clock.ElapsedMilliseconds -lt 60000)
            if($clock.ElapsedMilliseconds -ge 60000){throw 'Render benchmark timeout.'}
            $readyMs=$clock.Elapsed.TotalMilliseconds
            if($s.PSObject.Properties.Name -contains 'crispPresentedMs') {
                $deadline=(Get-Date).AddSeconds(2)
                while($s.crispPresentedMs -eq 0 -and (Get-Date)-lt$deadline){Start-Sleep -Milliseconds 8;$s=Snapshot $app}
            }
            $opens+=[pscustomobject]@{fixture=$fixture;firstObservedSubmissionMs=$first;crispObservedReadyMs=$readyMs;reportedFirstSubmitMs=$s.firstPaintMs;reportedCrispSubmitMs=$s.crispSubmitMs;privateBytes=$s.privateBytes;gpuCacheBytes=$s.gpuBytes;rendererBytes=$s.rendererBytes;presentedMs=$s.firstPresentedMs;crispPresentedMs=$s.crispPresentedMs}
        }
        for($i=0;$i -lt 20;$i++){[BenchNative]::Send($app.hwnd,0x111,121);Start-Sleep -Milliseconds 24;[BenchNative]::Send($app.hwnd,0x111,120);Start-Sleep -Milliseconds 24}
        Start-Sleep -Milliseconds 400
        $s=Snapshot $app
        $gpu=GpuUsage $app.process.Id
        $helper=if($s.workerPid){Get-Process -Id $s.workerPid -ErrorAction SilentlyContinue}else{$null}
        $workerCpu=if($helper){$helper.TotalProcessorTime.TotalMilliseconds}else{0}
        $app.process.Refresh();$cpu=$app.process.TotalProcessorTime.TotalMilliseconds
        Start-Sleep -Seconds 2;$app.process.Refresh()
        if($helper){$helper.Refresh()}
        $end=Snapshot $app
        $runs.Add([pscustomobject]@{run=$run;launch=$app.startupMs;opens=$opens;displayIntervalMs=$s.displayIntervalMs;inputP95Ms=$s.inputToFrameP95Ms;maxFrameMs=$s.maxFrameMs;privateBytes=$s.privateBytes;handles=$app.process.HandleCount;workerHandles=if($helper){$helper.HandleCount}else{0};idleCpuMs=$app.process.TotalProcessorTime.TotalMilliseconds-$cpu;workerIdleCpuMs=if($helper){$helper.TotalProcessorTime.TotalMilliseconds-$workerCpu}else{0};idleNewFrames=$end.frames-$s.frames;idleFrameAttempts=if($null -ne $s.frameAttempts){$end.frameAttempts-$s.frameAttempts}else{$null};workerBytes=$s.workerPrivateBytes;gpuProcessCounters=$gpu;gpuLocalBytes=$s.gpuLocalCommittedBytes;cachedInteractions=(CachedInteractions $app)})
        [BenchNative]::Send($app.hwnd,0x10)
        if(!$app.process.WaitForExit(10000)){throw 'Benchmark viewer failed to close.'}
    }
    $multi=@()
    for($i=0;$i -lt 3;$i++) {
        $app=Launch (10+$i);[BenchNative]::Open($app.hwnd,(Join-Path $PSScriptRoot 'fixtures\Showcase.pdf'))
        Start-Sleep -Milliseconds 500;$multi+=$app
    }
    $sum=0;$workers=0;$handles=0;$workerHandles=0
    foreach($app in $multi){
        $s=Snapshot $app;$sum+=$s.privateBytes;$workers+=$s.workerPrivateBytes;$app.process.Refresh();$handles+=$app.process.HandleCount
        if($s.workerPid){$helper=Get-Process -Id $s.workerPid -ErrorAction Stop;$workerHandles+=$helper.HandleCount}
    }
    $result=[pscustomobject]@{label=$Label;appSha256=(Get-FileHash -LiteralPath $Executable -Algorithm SHA256).Hash;helperSha256=(Get-FileHash -LiteralPath (Join-Path (Split-Path $Executable -Parent) 'XsfPDF.Renderer.exe') -Algorithm SHA256).Hash;coldDefinition='First process launch; OS file cache not flushed. Subsequent launches are warm. No personal documents used.';presentationCaveat='Observed-ready includes polling. Input-to-submit is not physical scanout. DXGI observations, when available, are separate.';runs=$runs;threeWindows=[pscustomobject]@{uiPrivateBytes=$sum;workerPrivateBytes=$workers;uiHandles=$handles;workerHandles=$workerHandles}}
    $result|ConvertTo-Json -Depth 9|Set-Content (Join-Path $dir "$Label.json") -Encoding UTF8
    $result.runs|Select-Object run,launch,inputP95Ms,privateBytes,idleCpuMs|Format-Table -AutoSize
    $result.threeWindows|Format-List
}finally{
    foreach($app in $owned){if(!$app.process.HasExited){[void][BenchNative]::PostMessage($app.hwnd,0x10,[IntPtr]::Zero,[IntPtr]::Zero);if(!$app.process.WaitForExit(10000)){Stop-Process -Id $app.process.Id}}}
}
