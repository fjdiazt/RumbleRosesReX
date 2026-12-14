param([string]$Exe)
$ErrorActionPreference='Stop'
$tmp=New-Item -Type Directory -Path "$env:TEMP/rrxx-rows-$([guid]::NewGuid())"
Push-Location $tmp.FullName
try {
    $env:RRXX_TIMING=1
    & $Exe timing
    if($LASTEXITCODE){throw 'Identity check failed'}
    $file=Join-Path $tmp.FullName 'rrxx-intervals.bin'
    $data=[IO.File]::ReadAllBytes($file)
    if([BitConverter]::ToInt64($data,0) -ne 2 -or [BitConverter]::ToInt64($data,32) -ne 0 -or
       [BitConverter]::ToInt64($data,48) -ne 2){ throw 'Wrong dense rows' }
    Remove-Item -LiteralPath $file
} finally { Pop-Location }
Remove-Item -LiteralPath $tmp.FullName
