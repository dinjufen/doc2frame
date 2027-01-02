# Run in an x64 MSVC developer shell after build.ps1. The input fixture must
# have the four mixed-rate media tracks on slide 5 used by the soak suite.
param(
    [Parameter(Mandatory=$true)][string]$MixedDeck,
    [Parameter(Mandatory=$true)][string]$FFmpegRoot,
    [string]$LoopDeck, # four looping 12 s clips on slide 5
    [ValidateRange(1,10000)][int]$Rounds=60
)
$ErrorActionPreference='Stop'
$root=(Resolve-Path "$PSScriptRoot/..").Path
$deck=(Resolve-Path $MixedDeck).Path
if($LoopDeck){$loop=(Resolve-Path $LoopDeck).Path}
$ff=(Resolve-Path $FFmpegRoot).Path
$target=if($env:CARGO_TARGET_DIR){(Resolve-Path $env:CARGO_TARGET_DIR).Path}else{"$root/target"}
$out="$root/build/texture-$([guid]::NewGuid().ToString('N'))"
$sim="$out/injected"
New-Item $sim -ItemType Directory -Force | Out-Null
Write-Output "Results $out"
Push-Location $out
try{
    $links=@()
    foreach($dll in 'avformat-62','avcodec-62','avutil-60','swresample-6','swscale-9'){
        $links+="/DELAYLOAD:$dll.dll","$target/$dll.lib"
        Copy-Item "$ff/bin/$dll.dll" $out
        Copy-Item "$ff/bin/$dll.dll" $sim
    }
    foreach($dir in $out,$sim){
        Copy-Item "$root/sdk/bin/fonts","$root/sdk/bin/deck-font.exe" $dir -Recurse
    }
    Copy-Item "$root/sdk/bin/decksdk.dll" $out
    cl.exe /nologo /O2 /MD /std:c++20 /EHsc "/I$root/sdk/include" "$root/tools/texture_host.cpp" "$root/sdk/lib/decksdk.lib" /Fe:host.exe
    if($LASTEXITCODE){throw 'Host build failed'}
    Copy-Item host.exe $sim
    # Compile a separate DLL. The production library has no injection switch.
    Copy-Item "$root/sdk/src/*.hpp","$root/sdk/src/*.inl","$root/sdk/src/deck.cpp" $sim
    $file="$sim/shared.inl"
    $text=[IO.File]::ReadAllText($file)
    $publish='check(slot->key->ReleaseSync(1));'
    if(!$text.Contains($publish)){throw 'Publication hook not found'}
    $delay=@'
    static std::atomic_uint sequence{};
    const auto seq=++sequence;
    char opt[8]{};
    GetEnvironmentVariableA("D2F_TEST_DEVICE_WAIT",opt,sizeof(opt));
    if(opt[0]=='2'){
        if(seq==710){Device::Lock hold(*device);Sleep(1307);}
    }else if(seq%140==50){
        if(opt[0]=='1'){
            Device::Lock hold(*device);
            Sleep(875);
        }else Sleep(875);
    }
'@
    [IO.File]::WriteAllText($file,$text.Replace($publish,$delay+$publish))
    cl.exe /nologo /O2 /MD /LD /EHsc /std:c++20 /utf-8 "/I$root/sdk/include" "/I$ff/include" "$sim/deck.cpp" "/Fe:$sim/decksdk.dll" /link "/DEF:$target/legacy.def" "$target/release/deckcore.lib" delayimp.lib @links winmm.lib kernel32.lib ntdll.lib userenv.lib ws2_32.lib dbghelp.lib advapi32.lib bcrypt.lib user32.lib ole32.lib gdi32.lib gdiplus.lib shell32.lib
    if($LASTEXITCODE){throw 'Injection build failed'}
    function Invoke-TextureRun([string]$exe,[string]$case,[int]$count,[int]$jumps,[int]$play,[int]$stall){
        $log="$out/$case.csv"
        $proc=Start-Process -FilePath $exe -WindowStyle Hidden -ArgumentList ('"'+$deck+'" '+$count+' '+$jumps+' '+$play+' '+$stall) -RedirectStandardOutput $log -RedirectStandardError "$out/$case.err" -PassThru
        if(!$proc.WaitForExit(60000+($play+5000)*$jumps*$count)){
            $proc.Kill()
            throw "Timeout $case"
        }
        if($proc.ExitCode){throw "Host failure $case"}
        $data=Import-Csv $log
        $active=@($data|Where-Object stage -eq 'active')
        $closed=@($data|Where-Object stage -eq 'release')
        if($active.Count -ne $count*$jumps -or $closed.Count -ne $count -or $data[-1].stage -ne 'idle'){throw "Incomplete $case"}
        $released=@($data|Where-Object {$_.stage -in 'close','release','destroy','idle'})
        if(@($released|Where-Object {[double]$_.dxgi_mib -gt 0}).Count){throw "GPU retained in $case"}
        if($case -in 'producer','device'){
            if([long]($active|Measure-Object output_us -Maximum).Maximum -lt 870000){throw 'Missing injection'}
        }
        if($case -eq 'device'){
            if([long]$active[1].reused -ne 0){throw 'Stalled device was retained across pages'}
            # While the device lock is held there can be no new composition.
            # Check recovery separately from the imposed 875 ms stall.
            if([long]($active|Measure-Object compose_us -Maximum).Maximum -lt 750000){throw 'Missing compositor stall'}
            if([long]$data[-1].max_gap_us -gt 1125000 -or [long]$data[-1].max_entry_us -gt 60000){throw 'Slow recovery'}
        }
        if($case -eq 'producer'){
            if([long]$active[-1].reused -eq 0){throw 'A slow publish reset a healthy decoder'}
            if([long]$data[-1].max_gap_us -gt 150000 -or [long]$data[-1].max_entry_us -gt 60000){throw 'Stalled publication'}
        }
        if($case -eq 'consumer' -and [long]$data[-1].max_after_us -gt 60000){throw 'Stale frame after callback'}
        if($case -eq 'boundary'){
            if([long]$active[-1].output_us -lt 1300000){throw 'Missing loop stall'}
            if([long]$data[-1].max_pcm_gap_us -gt 100000){throw 'Loop audio stalled'}
            $normal=Import-Csv "$out/normal.csv"
            if($normal[-1].pcm_signature -ne $data[-1].pcm_signature){throw 'Loop PCM mismatch'}
        }
        Write-Output "$case PASS"
    }
    $saved=$env:D2F_TEST_DEVICE_WAIT
    try{
        $env:D2F_TEST_DEVICE_WAIT='0'
        Invoke-TextureRun "$sim/host.exe" producer 1 4 2550 0
        $env:D2F_TEST_DEVICE_WAIT='1'
        Invoke-TextureRun "$sim/host.exe" device 1 4 2550 0
        if($LoopDeck){
            $mixed=$deck
            $deck=$loop
            $env:D2F_TEST_DEVICE_WAIT='2'
            Invoke-TextureRun "$out/host.exe" normal 1 1 25500 0
            Invoke-TextureRun "$sim/host.exe" boundary 1 1 25500 0
            $deck=$mixed
        }
    }finally{$env:D2F_TEST_DEVICE_WAIT=$saved}
    Invoke-TextureRun "$out/host.exe" consumer 2 3 2100 875
    Invoke-TextureRun "$out/host.exe" resident $Rounds 3 420 0
}finally{Pop-Location}
