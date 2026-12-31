param([Parameter(Mandatory=$true)][string]$FFmpegRoot,[switch]$Offline)
$ErrorActionPreference='Stop'
$ff=(Resolve-Path $FFmpegRoot).Path
Push-Location "$PSScriptRoot/sdk"
try{
  if(!$env:CARGO_TARGET_DIR){$env:CARGO_TARGET_DIR="$PSScriptRoot/target"}
  $opts=@('build','--release','--locked','--lib')
  if($Offline){$opts+='--offline'}
  cargo @opts
  if($LASTEXITCODE){throw 'Rust build failed'}
  if(!(Test-Path bin/doc2frame-pdfium.dll)){
    if($Offline){throw 'Run python tools/pdfium_runtime.py before offline build'}
    python ../tools/pdfium_runtime.py
    if($LASTEXITCODE){throw 'PDFium setup failed'}
  }
  $eot='notices/libeot/source'
  $cs=Get-ChildItem "$eot/src" -Recurse -Filter *.c|Where-Object {$_.Name -ne 'eot2ttf.c'}|ForEach-Object {$_.FullName}
  cl.exe /nologo /O2 /MD /EHsc /std:c++20 /utf-8 /DDECOMPRESS_ON /DNDEBUG "/I$eot/inc" "/I$eot/src" "/I$eot/src/lzcomp" "/I$eot/src/util" "/I$eot/src/ctf" src/font_decode.cpp @cs /Fe:bin/deck-font.exe
  if($LASTEXITCODE){throw 'EOT helper failed'}
  # Keep the original rc2b ordinal assignments even with the new d2f_* names.
  $legacy=(Get-Content notices/abi-v1.json -Raw | ConvertFrom-Json).exports
  $legacy+=(Get-Content notices/rc2b-abi.json -Raw | ConvertFrom-Json).additional
  $ordinal=0
  [Array]::Sort($legacy,[StringComparer]::Ordinal)
  $exports=$legacy | ForEach-Object { "$_ @$((++$ordinal))" }
  @('EXPORTS')+$exports | Set-Content "$env:CARGO_TARGET_DIR/legacy.def" -Encoding ascii
  # GNU import archives supplied by FFmpeg may silently defeat MSVC /DELAYLOAD.
  # Create native import libraries from the actual DLL exports instead.
  $mediaLinks=@()
  foreach($dll in 'avformat-62','avcodec-62','avutil-60','swresample-6','swscale-9'){
    $names=@(dumpbin.exe /nologo /exports "$ff/bin/$dll.dll" | ForEach-Object {
      if($_ -match '^\s*\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]+\s+(\w+)'){ $Matches[1] }
    })
    if($LASTEXITCODE -or !$names.Count){throw "No exports for $dll"}
    @("LIBRARY $dll.dll","EXPORTS")+$names | Set-Content "$env:CARGO_TARGET_DIR/$dll.def" -Encoding ascii
    lib.exe /nologo /machine:x64 "/def:$env:CARGO_TARGET_DIR/$dll.def" "/out:$env:CARGO_TARGET_DIR/$dll.lib"
    if($LASTEXITCODE){throw "Import library failed for $dll"}
    $mediaLinks+="/DELAYLOAD:$dll.dll","$env:CARGO_TARGET_DIR/$dll.lib"
  }
  cl.exe /nologo /O2 /MD /LD /EHsc /std:c++20 /utf-8 /Iinclude "/I$ff/include" src/deck.cpp /Fe:bin/decksdk.dll /Fo:deck.obj /link "/DEF:$env:CARGO_TARGET_DIR/legacy.def" /IMPLIB:lib/decksdk.lib "$env:CARGO_TARGET_DIR/release/deckcore.lib" delayimp.lib @mediaLinks winmm.lib kernel32.lib ntdll.lib userenv.lib ws2_32.lib dbghelp.lib advapi32.lib bcrypt.lib user32.lib ole32.lib gdi32.lib gdiplus.lib shell32.lib
  if($LASTEXITCODE){throw 'DLL link failed'}
  cl.exe /nologo /O2 /MD /EHsc /std:c++20 /utf-8 /DUNICODE /D_UNICODE /Iinclude viewer/main.cpp lib/decksdk.lib /Fo:viewer.obj /Fe:bin/DeckPreview.exe /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib dxgi.lib d3d11.lib shell32.lib comdlg32.lib ole32.lib d2d1.lib dwrite.lib xaudio2.lib psapi.lib
  if($LASTEXITCODE){throw 'viewer failed'}
  foreach($dll in 'avformat-62','avcodec-62','avutil-60','swresample-6','swscale-9'){
    Copy-Item "$ff/bin/$dll.dll" bin/
  }
  cl.exe /nologo /MD /O2 /std:c11 /Iinclude examples/consumer/abi.c lib/decksdk.lib /Fe:bin/abi.exe
  if($LASTEXITCODE){throw 'C ABI client failed'}
  & ./bin/abi.exe
  if($LASTEXITCODE){throw 'C ABI check failed'}
}finally{Pop-Location}
