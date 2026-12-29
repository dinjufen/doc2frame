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
  $eot='notices/libeot/source'
  $cs=Get-ChildItem "$eot/src" -Recurse -Filter *.c|Where-Object {$_.Name -ne 'eot2ttf.c'}|ForEach-Object {$_.FullName}
  cl.exe /nologo /O2 /MD /EHsc /std:c++20 /utf-8 /DDECOMPRESS_ON /DNDEBUG "/I$eot/inc" "/I$eot/src" "/I$eot/src/lzcomp" "/I$eot/src/util" "/I$eot/src/ctf" src/font_decode.cpp @cs /Fe:bin/deck-font.exe
  if($LASTEXITCODE){throw 'EOT helper failed'}
  cl.exe /nologo /O2 /MD /LD /EHsc /std:c++20 /utf-8 /Iinclude "/I$ff/include" src/deck.cpp /Fe:bin/decksdk.dll /Fo:deck.obj /link /IMPLIB:lib/decksdk.lib "$env:CARGO_TARGET_DIR/release/deckcore.lib" "/LIBPATH:$ff/lib" avformat.lib avcodec.lib avutil.lib swresample.lib swscale.lib winmm.lib kernel32.lib ntdll.lib userenv.lib ws2_32.lib dbghelp.lib advapi32.lib bcrypt.lib user32.lib ole32.lib gdi32.lib gdiplus.lib shell32.lib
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
