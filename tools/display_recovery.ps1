# Short, muted test in a hidden window. No display configuration or power APIs.
# Run from a Windows x64 Visual Studio developer shell after build.ps1.
param(
    [Parameter(Mandatory=$true)][string]$MixedDeck,
    [Parameter(Mandatory=$true)][string]$FFmpegRoot
)
$ErrorActionPreference='Stop'
$root=(Resolve-Path "$PSScriptRoot/..").Path
$deck=(Resolve-Path -LiteralPath $MixedDeck).Path
$ff=(Resolve-Path -LiteralPath $FFmpegRoot).Path
$out="$root/build/recovery-$([guid]::NewGuid().ToString('N'))"
New-Item $out -ItemType Directory | Out-Null
Write-Output "Results $out"
Push-Location $out
try {
    Copy-Item "$root/sdk/bin/decksdk.dll","$root/sdk/bin/deck-font.exe" .
    Copy-Item "$root/sdk/bin/fonts" . -Recurse
    foreach($dll in 'avformat-62','avcodec-62','avutil-60','swresample-6','swscale-9'){
        Copy-Item "$ff/bin/$dll.dll" .
    }
    $common=@('/nologo','/O2','/MD','/EHsc','/std:c++20','/utf-8',"/I$root/sdk/include","$root/sdk/lib/decksdk.lib")
    cl.exe @common /DUNICODE /D_UNICODE "$root/tools/display_recovery.cpp" /Fe:viewtest.exe /link user32.lib gdi32.lib dxgi.lib d3d11.lib shell32.lib comdlg32.lib ole32.lib d2d1.lib dwrite.lib xaudio2.lib psapi.lib
    if($LASTEXITCODE){throw 'Viewer harness build failed'}
    cl.exe @common "$root/tools/texture_host.cpp" /Fe:host.exe
    if($LASTEXITCODE){throw 'Host build failed'}
    function Invoke-RecoveryCase([string]$Exe,[string]$Options,[string]$Log){
        $proc=Start-Process -FilePath "$out/$Exe" -WindowStyle Hidden -ArgumentList ('"'+$deck+'" '+$Options) -RedirectStandardOutput "$out/$Log" -RedirectStandardError "$out/$Log.err" -PassThru
        if(!$proc.WaitForExit(60000)){
            $proc.Kill()
            throw "Timeout $Log"
        }
        if($proc.ExitCode){throw "Failed $Log"}
        Write-Output "$Log PASS"
    }
    Invoke-RecoveryCase 'viewtest.exe' '' 'viewer.log'
    Invoke-RecoveryCase 'host.exe' '2 2 1900 0' 'resident.csv'
    $rows=Import-Csv "$out/resident.csv"
    $release=@($rows|Where-Object {$_.stage -in 'close','release','destroy','idle'})
    if($release.Count -ne 6 -or $rows[-1].stage -ne 'idle'){throw 'Incomplete teardown'}
    if(@($release|Where-Object {[double]$_.dxgi_mib -gt 0}).Count){throw 'Nonzero local DXGI usage after teardown'}
    Write-Output 'Resource release PASS'
} finally { Pop-Location }
