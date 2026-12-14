# VRAM held by dwm and mirror on each GPU, plus each GPU's total. Averages a few samples.
param([string]$Label = "now", [int]$Samples = 3)

$rows = @{}
for ($i = 0; $i -lt $Samples; $i++) {
    $counters = Get-Counter '\GPU Process Memory(*)\Local Usage', '\GPU Adapter Memory(*)\Dedicated Usage' -ErrorAction SilentlyContinue
    foreach ($c in $counters.CounterSamples) {
        if ($c.InstanceName -notmatch 'luid_0x\w+?_(0x\w+?)_phys') { continue }
        $gpu = $matches[1]
        if ($c.InstanceName -match '^pid_(\d+)') {
            $name = (Get-Process -Id $matches[1] -ErrorAction SilentlyContinue).ProcessName
            if ($name -notin 'dwm', 'mirror') { continue }
        }
        else { $name = 'gpu-total' }
        $rows["$name $gpu"] += $c.CookedValue / 1MB / $Samples
    }
    Start-Sleep -Milliseconds 700
}
"--- $Label"
$rows.GetEnumerator() | Where-Object Value -gt 1 | Sort-Object Name |
    ForEach-Object { '{0,-24} {1,6:N0} MB' -f $_.Name, $_.Value }
