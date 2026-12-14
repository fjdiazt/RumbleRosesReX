param([Parameter(Mandatory)][string]$FeedRoot)
$ErrorActionPreference='Stop'
$text=Get-Content "$FeedRoot/host/dlss5-feed-host64.cpp" -Raw
if ($text -match 'fence_out->Signal\(fm.n\)') {throw "Failed evaluation can signal success"}
foreach ($pattern in 'GetNamedPipeClientProcessId','GetAdapterLuid','if \(FAILED\(h.queue->Wait','if \(FAILED\(h.queue->Signal\(h.fence_out','fence_out->Signal\(UINT64_MAX\)','if \(!EndCommands\(\)\)') {
  if ($text -notmatch $pattern) {throw "Missing contract $pattern"}
}
$ipc=Get-Content "$FeedRoot/src/feed_ipc.h" -Raw
if ($ipc -notmatch 'FEED_IPC_VERSION\s+0x5252000C') { throw 'Stock version accepted' }
if (!$ipc.Contains('RRXXTuning tuning;') -or !$text.Contains('RRXXTuneV1') -or
    !$text.Contains('!tune(&fm.tuning)')) { throw 'Missing live tuning contract' }
if ($text -notmatch 'D3D12_BOX box = \{ 0, 0, 0, h\.width, h\.height, 1 \}') { throw 'Incomplete transport region' }
'Host source contract OK'
