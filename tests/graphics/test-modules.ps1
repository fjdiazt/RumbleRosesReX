$ErrorActionPreference='Stop'
. "$PSScriptRoot/module-policy.ps1"
$dxgi = @{path="$env:SystemRoot\System32\dxgi.dll";original='dxgi.dll';sha256='1'*64}
$opti = @{path='C:\owned\winmm.dll';original='OptiScaler.dll';sha256='2'*64}
$renamed = @{path='C:\owned\extra.dll';original='';sha256='0CEE63F9C9F13F3AC909C5B4903F4DBB4B719A7AB3B4F13B0DEAF83C814B94F7'}
function Reject-Modules($items) {
    try { Assert-Modules $items $opti.path $opti.sha256 } catch { return }
    throw 'Accepted invalid module inventory'
}
Assert-Modules @($dxgi)
Assert-Modules @($dxgi,$opti) $opti.path $opti.sha256
Reject-Modules @($dxgi,$opti,$renamed)
Reject-Modules @($dxgi,$opti,@{path='C:\owned\extra.dll';original='DXGI.dll';sha256='3'*64})
Reject-Modules @($dxgi,$opti,@{path='C:\owned\dxgi.dll';original='';sha256='3'*64})
Reject-Modules @($dxgi,$opti,@{path='C:\owned\other.dll';original='ReShade64.dll';sha256='3'*64})
Reject-Modules @($dxgi)
Reject-Modules @($opti)
$changed=$opti.Clone()
$changed.sha256='4'*64
Reject-Modules @($dxgi,$changed)
'Module policy OK'
