# FFmpegRoot is retained for existing callers. Static checks do not add it to PATH.
param([string]$FFmpegRoot,[string]$Archive)
$ErrorActionPreference='Stop'
$root=(Resolve-Path "$PSScriptRoot/..").Path
$version=(Get-Content "$root/VERSION" -Raw).Trim()
$name="doc2frame-$version-windows-x64-integration"
$tmp=Join-Path "$root/dist" ([guid]::NewGuid().ToString('N'))
New-Item $tmp -ItemType Directory|Out-Null
if(!$Archive){$Archive="$root/dist/$name.zip"}
tar.exe -xf $Archive -C $tmp
if($LASTEXITCODE){throw 'Extraction failed'}
$package=Join-Path $tmp $name
$dlls=@(Get-ChildItem $package -Recurse -Filter *.dll)
if(($dlls.Name | Sort-Object) -join ',' -ne 'decksdk.dll,doc2frame-pdfium.dll'){throw 'Unexpected runtime'}
$hashes=Get-Content "$package/SHA256.json" -Raw|ConvertFrom-Json
foreach($p in $hashes.PSObject.Properties){
 if((Get-FileHash -LiteralPath "$package/$($p.Name)").Hash -ne $p.Value){throw "Hash mismatch $($p.Name)"}
}
cmake -S "$package/examples/consumer" -B "$tmp/client" -G 'NMake Makefiles' "-DCMAKE_PREFIX_PATH=$package" -DCMAKE_BUILD_TYPE=Release
if($LASTEXITCODE){throw 'Configure consumer failed'}
cmake --build "$tmp/client"
if($LASTEXITCODE){throw 'Build consumer failed'}
python "$root/tools/static_contract.py" "$tmp/client"
if($LASTEXITCODE){throw 'Static PPTX and ordinal contract failed'}
python "$root/tools/pdf_fixture.py" "$tmp/sample.pdf"
if($LASTEXITCODE){throw 'PDF fixture failed'}
& "$tmp/client/document.exe" "$tmp/sample.pdf"
if($LASTEXITCODE){throw 'PDF contract failed'}
& "$tmp/client/pages.exe" "$tmp/sample.pdf"
if($LASTEXITCODE){throw "C++17 document rendering failed"}
& "$tmp/client/abi.exe"
if($LASTEXITCODE){throw 'External C ABI test failed'}
Write-Output 'Integration ZIP passed inventory, C11 ABI, PDF and C++17 rendering without FFmpeg.'
