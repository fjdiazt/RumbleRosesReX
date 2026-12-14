param([Parameter(Mandatory)][int]$GameId, [int]$HelperId,
      [Parameter(Mandatory)][string]$Session,
      [Parameter(Mandatory)][ValidateSet('HelperOnly','Direct','DirectStock')][string]$Profile,
      [Parameter(Mandatory)][string]$Output)
$ErrorActionPreference='Stop'
. "$PSScriptRoot/module-policy.ps1"
function Read-Inventory($proc) {
    if (!$proc.MainModule.FileName) {throw 'Unreadable image'}
    $files=@(foreach ($m in $proc.Modules) {
        $path=$m.FileName
        if (!$path) {throw 'Unreadable module'}
        [ordered]@{path=$path; original=$m.FileVersionInfo.OriginalFilename; sha256=(Get-FileHash -LiteralPath $path).Hash}
    })
    if (!$files.Count -or $proc.HasExited) {throw 'Incomplete snapshot'}
    [ordered]@{pid=$proc.Id; started=$proc.StartTime.ToUniversalTime().ToString('o')
               startedTicks=$proc.StartTime.ToFileTimeUtc(); path=$proc.Path; modules=$files}
}
$game=Get-Process -Id $GameId
$root=Split-Path (Split-Path $game.Path)
if ($game.Path -ne "$root\game\rumble_roses_xx.exe" -or
    (Get-Content -Raw -LiteralPath "$root/probe-session.txt") -notmatch "^$GameId RRXX_Probe_\d+$") {
    throw 'Unowned game'
}
$sessionPath=(Resolve-Path -LiteralPath $Session).Path
$children=@(Get-CimInstance Win32_Process -Filter "ParentProcessId=$GameId AND Name='dlss5-feed-host64.exe'")
$result=[ordered]@{profile=$Profile; utc=[DateTime]::UtcNow.ToString('o'); game=Read-Inventory $game; helper=$null}
if ($Profile -ne 'HelperOnly') {
    Assert-Modules $result.game.modules
    $image=[Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($game.Path))
    $result.game.direct=$image.Contains('RRXX_DIRECT_D3D12_V1') -and $image.Contains('RRXX_GRAPHICS_TEST_ONLY')
    if (!$result.game.direct) {throw 'Not a Direct test executable'}
}
if ($Profile -eq 'DirectStock') {
    if ($HelperId -or $children.Count) { throw 'Unexpected helper' }
} else {
    if ($children.Count -ne 1 -or $children[0].ProcessId -ne $HelperId) {throw 'Wrong helper PID or parent'}
    $helper=Get-Process -Id $HelperId
    if ((Split-Path $sessionPath) -ne "$root\rrxx-graphics\sessions" -or
        (Split-Path -Leaf $sessionPath) -notmatch "^$GameId-\d+$" -or
        $helper.StartTime -lt $game.StartTime -or
        [IO.Path]::GetRelativePath($sessionPath,$helper.Path) -notmatch '^(aa|nr)(-\d+)?\\host64\\dlss5-feed-host64\.exe$') {
        throw 'Unexpected helper session'
    }
    $result.helper=Read-Inventory $helper
    $result.helper.parent=$GameId
    $dir=Split-Path $helper.Path
    $hash=(Get-FileHash -LiteralPath "$root\rrxx-graphics\host\winmm.dll").Hash
    $result.helper.opti=$hash
    Assert-Modules $result.helper.modules "$dir\winmm.dll" $hash
}
if ($game.HasExited -or ($helper -and $helper.HasExited)) {throw 'Session changed'}
$result.tick=[Diagnostics.Stopwatch]::GetTimestamp()
$result | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $Output -Encoding utf8
