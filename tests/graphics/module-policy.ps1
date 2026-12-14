function Assert-Modules($items, [string]$optiPath, [string]$optiHash) {
    # ReShade64.dll from the pinned 6.8.0 add-on installer.
    $reshade='0CEE63F9C9F13F3AC909C5B4903F4DBB4B719A7AB3B4F13B0DEAF83C814B94F7'
    $dxgi=$false
    $opti=$false
    foreach ($item in $items) {
        if (!$item.path -or $item.sha256 -notmatch '^[0-9a-f]{64}$') {throw 'Incomplete module'}
        $name=[IO.Path]::GetFileName($item.path)
        if ($item.sha256 -eq $reshade -or $item.original -match '^ReShade' -or
            $name -match '^(ReShade(32|64)?\.dll|rrxx_graphics\.addon64)$') {throw "ReShade loaded $($item.path)"}
        if ($name -eq 'dxgi.dll' -or $item.original -eq 'dxgi.dll') {
            if ($item.path -ne "$env:SystemRoot\System32\dxgi.dll") {throw "Local DXGI $($item.path)"}
            $dxgi=$true
        }
        if ($optiPath -and $item.path -eq $optiPath -and $item.sha256 -eq $optiHash) { $opti=$true }
    }
    if (!$dxgi) {throw 'Missing system DXGI'}
    if ($optiPath -and !$opti) {throw 'Missing pinned OptiScaler'}
}
