param([Parameter(Mandatory=$true)][string]$FFmpegRoot)
$ErrorActionPreference='Stop'
$root=(Resolve-Path "$PSScriptRoot/..").Path
$version=(Get-Content "$root/VERSION" -Raw).Trim()
$name="doc2frame-$version-windows-x64-integration"
$tmp=Join-Path "$root/dist" ([guid]::NewGuid().ToString('N'))
New-Item $tmp -ItemType Directory|Out-Null
tar.exe -xf "$root/dist/$name.zip" -C $tmp
if($LASTEXITCODE){throw 'Extraction failed'}
$package=Join-Path $tmp $name
$dlls=@(Get-ChildItem $package -Recurse -Filter *.dll)
if($dlls.Count -ne 1 -or $dlls[0].Name -ne 'decksdk.dll'){throw 'Unexpected runtime'}
$hashes=Get-Content "$package/SHA256.json" -Raw|ConvertFrom-Json
foreach($p in $hashes.PSObject.Properties){
 if((Get-FileHash -LiteralPath "$package/$($p.Name)").Hash -ne $p.Value){throw "Hash mismatch $($p.Name)"}
}
cmake -S "$package/examples/consumer" -B "$tmp/client" -G 'NMake Makefiles' "-DCMAKE_PREFIX_PATH=$package" -DCMAKE_BUILD_TYPE=Release
if($LASTEXITCODE){throw 'Configure consumer failed'}
cmake --build "$tmp/client"
if($LASTEXITCODE){throw 'Build consumer failed'}
$env:PATH="$FFmpegRoot/bin;$env:PATH"
& "$tmp/client/abi.exe"
if($LASTEXITCODE){throw 'External C ABI test failed'}
Write-Output 'Integration ZIP passed inventory, C11 runtime and C++17 build checks.'
