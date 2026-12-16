<#
  Snapshot of dwm.exe's GPU allocations on the NVIDIA adapter, from a short wpr GPU trace
  (DxgKrnl allocation rundown, event 35). Writes a JSON list of {handle, size, w, h, fmt}.
    dwm-allocs.ps1 -Out a.json
  Needs admin (kernel trace). Compare two snapshots with dwm-allocs-diff.py.
#>
param([Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$etl = Join-Path $env:TEMP 'dwm-allocs.etl'
wpr -cancel 2>$null | Out-Null
wpr -start GPU -filemode | Out-Null
Start-Sleep 2
wpr -stop $etl | Out-Null
$dwm = (Get-Process dwm).Id
$ev = Get-WinEvent -Path $etl -Oldest -FilterXPath "*[System[Provider[@Name='Microsoft-Windows-DxgKrnl'] and (EventID=35 or EventID=38)]]"
# 35 = allocation (creator process), 38 = a process's reference to an allocation (own or opened shared)
$alloc = @{}; $refs = @()
foreach ($e in $ev) {
    $x = [xml]$e.ToXml(); $d = @{}; foreach ($n in $x.Event.EventData.Data) { $d[$n.Name] = $n.'#text' }
    if ($e.Id -eq 35) { $alloc[$d.hVidMmGlobalAlloc] = $d }
    elseif ([Convert]::ToInt32($d.hProcessId, 16) -eq $dwm) { $refs += $d.hVidMmGlobalAlloc }
}
$rows = foreach ($h in ($refs | Sort-Object -Unique)) {
    $d = $alloc[$h]; if (-not $d) { continue }
    [pscustomobject]@{ h = $h; adapter = $d.pDxgAdapter; size = [int64]$d.allocSize; w = [int]$d.Width; ht = [int]$d.Height; fmt = [int]$d.Format; seg = $d.PreferredSegment
                       owner = [Convert]::ToInt32($d.hProcessId, 16); own = ([Convert]::ToInt32($d.hProcessId, 16) -eq $dwm) }
}
$rows | ConvertTo-Json -Compress | Set-Content $Out
Remove-Item $etl -ErrorAction SilentlyContinue
"{0} dwm allocations, {1:N0} MB -> {2}" -f @($rows).Count, (($rows | Measure-Object size -Sum).Sum / 1MB), $Out
