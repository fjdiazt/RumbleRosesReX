param($LocalFiles="$PWD/out/discovery/packages", $Model="$PWD/out/dlss-probe/dx-bridge/game/host64/nvngx_dlssnr.dll",
      [switch]$StageTest,[switch]$Direct,[string]$PolicyExe="$PWD/out/graphics/tests/policy.exe")
$ErrorActionPreference = 'Stop'
$root = Join-Path $PWD "out/graphics/check-$([guid]::NewGuid())"
$dest = "$root/rrxx-graphics"
New-Item -ItemType Directory "$root/pkg" -Force | Out-Null
if ($Direct) {
  'RRXXTuneV1 fixture' | Set-Content "$root/pkg/OptiScaler-RRXX.dll"
  Copy-Item out/graphics/feeder/LICENSE "$root/pkg/Feeder-MIT.txt"
  Copy-Item out/graphics/DLSS/LICENSE.txt "$root/pkg/NVIDIA-SDK.txt"
} else {
  Copy-Item dlss5/templates/ReShade*.ini "$root/pkg"
  'client-test' | Set-Content "$root/pkg/rrxx_graphics.addon64"
}
'host-test' | Set-Content "$root/pkg/dlss5-feed-host64.exe"
New-Item -ItemType Directory "$root/game" | Out-Null
$game="$root/game/rumble_roses_xx.exe"
$gameBytes=if ($Direct) {'RRXX_DIRECT_D3D12_V1 RRXX_GRAPHICS_TEST_ONLY'} else {'RRXX_GRAPHICS_TEST_ONLY'}
$gameBytes | Set-Content $game
if ($StageTest) {
  $build="$PWD/out/graphics/game-ON"
  $addon="$build/rrxx_graphics.addon64"
  if ($Direct) {
    $build="$PWD/out/graphics/game-direct"
    if (!(Select-String -Quiet -LiteralPath "$build/CMakeCache.txt" -Pattern '^RRXX_DIRECT_D3D12:BOOL=ON$')) {throw 'Expected Direct'}
    if ((git -C out/graphics/feeder rev-parse HEAD) -ne '3c09eabcd138a68d144b6cc396a23e6b493eea4d') {throw 'Wrong Feeder'}
  }
  if (!(Select-String -Quiet -LiteralPath "$build/CMakeCache.txt" -Pattern '^RRXX_GRAPHICS_TEST_MODES:BOOL=ON$')) {
    throw 'Expected isolated graphics test build'
  }
  Copy-Item "$build/rumble_roses_xx.exe","$build/*.dll" "$root/game" -Force
  if (!$Direct) {Copy-Item $addon "$root/pkg" -Force}
  Copy-Item "$PWD/out/graphics/feeder/host/dlss5-feed-host64.exe" "$root/pkg" -Force
  $opti="$PWD/out/graphics/optisrc/x64/Release/OptiScaler.dll"
  if (![Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($opti)).Contains('RRXXTuneV1')) {
    throw 'Build OptiScaler with dlss5/optiscaler-rrxx.patch first'
  }
  Copy-Item $opti "$root/pkg/OptiScaler-RRXX.dll"
}
$manifest=@{schema=1;protocol='5252000C';game=(Get-FileHash "$root/game/rumble_roses_xx.exe").Hash;files=@{}}
if ($Direct) {$manifest.schema=2; $manifest.backend='direct-d3d12'}
foreach($f in Get-ChildItem "$root/pkg" -File){$manifest.files[$f.Name]=(Get-FileHash $f.FullName).Hash}
$manifest|ConvertTo-Json|Set-Content "$root/pkg/manifest.json"
Compress-Archive "$root/pkg/*" "$root/check.zip"
$hash = (Get-FileHash "$root/check.zip").Hash
if ($StageTest) {
  dotnet publish launcher/RRXXLauncher.csproj -c Release -o "$root/test-launcher" "-p:GraphicsPackageSha256=$hash"
  if ($LASTEXITCODE) {throw 'publish failed'}
  Copy-Item "$root/test-launcher/RRXX Launcher.exe" $root
  Rename-Item -LiteralPath "$root/check.zip" -NewName 'TEST-ONLY.zip'
  Write-Output "Private test fixture only. Never distribute $root"
  return
}
$argsSetup = @{Package="$root/check.zip"; ExpectedSha256=$hash; Destination=$dest; LocalFiles=$LocalFiles; NoPause=$true}
function Install-Test { & ./dlss5/setup-dlss5.ps1 @argsSetup @args }
function Reject-Test {
  $failed=$false
  try { Install-Test @args } catch { $failed=$true }
  if (!$failed) { throw "unexpected setup success" }
  if ((Get-FileHash "$dest/manifest.txt").Hash -ne $script:prior) { throw "lost old install" }
}
function Check-Inventory([switch]$WithModel,[switch]$Reject) {
  $env:TEST_GRAPHICS_ROOT=$dest
  $options=@()
  if($Direct){$options+='--direct'}
  if($WithModel){$options+='--fp16'}
  & $PolicyExe @options
  if ($Reject -ne ($LASTEXITCODE -eq 3) -or $LASTEXITCODE -notin 0,3) {throw "inventory exit $LASTEXITCODE"}
}
Install-Test
if ($Direct) {
  foreach ($f in 'host/dxgi.dll','client','host/ReShade64.dll') {
    if (Test-Path "$dest/$f") { throw "Unexpected direct dependency $f" }
  }
  foreach ($f in 'host/winmm.dll','host/nvngx_dlss.dll','host/OptiScaler.ini','host/dlss5-feed-host64.exe','licenses/Feeder-MIT.txt','licenses/NVIDIA-SDK.txt','licenses/OptiScaler-GPL-3.0.txt') {
    if (!(Test-Path "$dest/$f")) { throw "Missing component $f" }
  }
} elseif (!(Test-Path "$dest/host/OptiScaler/dlssnr/README.md")) { throw 'missing component tree' }
if (!(Test-Path "$dest/host/nvngx_dlss.dll") -or (Test-Path "$dest/host/nvngx_dlssnr.dll")) {throw 'AA install'}
Check-Inventory
$hasModel=$Model -and (Test-Path -LiteralPath $Model)
if ($hasModel) {Install-Test -Fp16 $Model} else {Write-Warning 'FP16 unavailable'}
$prior=(Get-FileHash "$dest/manifest.txt").Hash
Copy-Item ./dlss5/setup-dlss5.ps1 "$root/setup.ps1"
New-Item "$root/setup.ps1.cancel" -ItemType File | Out-Null
$cancelled=$false
try { & "$root/setup.ps1" @argsSetup } catch { $cancelled=$_.Exception.Message -eq 'Cancelled' }
if (!$cancelled -or (Get-FileHash "$dest/manifest.txt").Hash -ne $prior) {throw 'cancel failed'}
Reject-Test -Fp16 "$root/check.zip"
Reject-Test -Signed "$root/check.zip"
[IO.Directory]::Move($dest,"$dest.previous")
Reject-Test -Fp16 "$root/check.zip"
Copy-Item "$root/check.zip" "$root/valid.zip"
function Restore-Archive {
  Copy-Item "$root/valid.zip" "$root/check.zip" -Force
  $argsSetup.ExpectedSha256=$hash
}
'wrong game' | Set-Content $game
Reject-Test
$cross=if($Direct){'RRXX_GRAPHICS_TEST_ONLY'}else{'RRXX_GRAPHICS_TEST_ONLY RRXX_DIRECT_D3D12_V1'}
$cross|Set-Content $game
$manifest.game=(Get-FileHash $game).Hash
$manifest|ConvertTo-Json|Set-Content "$root/pkg/manifest.json"
Compress-Archive "$root/pkg/*" "$root/check.zip" -Force
$argsSetup.ExpectedSha256=(Get-FileHash "$root/check.zip").Hash
Reject-Test
$gameBytes|Set-Content $game
Restore-Archive
$zip=[IO.Compression.ZipFile]::Open("$root/check.zip",'Update')
try { $zip.CreateEntry('../foreign.exe') | Out-Null } finally { $zip.Dispose() }
$argsSetup.ExpectedSha256=(Get-FileHash "$root/check.zip").Hash
Reject-Test
Restore-Archive
$argsSetup.ExpectedSha256='0'*64
Reject-Test
Restore-Archive
$lock=[IO.File]::Open("$dest/.lock",'Open','Read','Read')
try { Reject-Test } finally { $lock.Dispose() }
if ($Direct) {
  'proxy'|Set-Content "$dest/host/dxgi.dll"
  Check-Inventory -Reject
  Install-Test
  if(Test-Path "$dest/host/dxgi.dll"){throw 'proxy after repair'}
}
if ($hasModel -and (Get-FileHash "$dest/models/fp16/nvngx_dlssnr.dll").Hash -ne (Get-FileHash $Model).Hash) {throw 'model'}
Check-Inventory -WithModel:$hasModel
"offline setup OK"
