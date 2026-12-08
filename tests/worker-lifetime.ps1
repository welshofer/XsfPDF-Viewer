$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot -Parent
$output=Join-Path $root 'build\owner-worker.txt'
$owner=Start-Process (Join-Path $root 'build\winui-bin\worker_tests.exe') -ArgumentList "`"$(Join-Path $PSScriptRoot 'fixtures')`" --owner" -RedirectStandardOutput $output -PassThru
$child=$null
try {
    $deadline=(Get-Date).AddSeconds(15)
    do {
        if($owner.HasExited){throw 'Owner harness exited before the worker was ready.'}
        $text=''
        if(Test-Path $output) {
            $content=Get-Content $output -Raw
            if($null -ne $content){$text=$content.Trim()}
        }
        if($text -match '^\d+$'){$child=Get-Process -Id ([int]$text) -ErrorAction Stop;break}
        Start-Sleep -Milliseconds 50
    }while((Get-Date)-lt$deadline)
    if(!$child){throw 'Owner-bound helper was not observed.'}
    Stop-Process -Id $owner.Id
    if(!$child.WaitForExit(3000)){throw 'Renderer survived abnormal owner exit.'}
    Write-Host 'PASS renderer exits with an abnormally terminated owner via kill-on-close job'
}finally{
    if(!$owner.HasExited){Stop-Process -Id $owner.Id}
    if($child -and !$child.HasExited){Stop-Process -Id $child.Id}
    if(Test-Path $output){Remove-Item -LiteralPath $output}
}
