# One-click compatibility run of Sacred Bild / Sacred Gear against Sacred ReBorn (or any build): starts the game with the mod
# reborn-compat_selftest (sacred-gear-mods) in automation mode, which opens every in-game window and clicks every control in it, spawns every
# creature and item type and uses every combat art and spell. A step that crashes or hangs the game is recorded (with the fault address) and
# skipped, the game is restarted, and the run goes on until every step has an answer. The report (report.md, report.json) lands in the work folder.
#
#   pwsh tools/reborn-compat.ps1                      # ReBorn copy, current DLLs of that copy
#   pwsh tools/reborn-compat.ps1 -DllDir <build dir>  # copies ddraw.dll and SacredGear.dll from there first
#   pwsh tools/reborn-compat.ps1 -Baseline            # also runs the plain GOG game and marks what fails only on ReBorn
#   pwsh tools/reborn-compat.ps1 -Game <GOG test copy> -Exe Sacred.exe -WithMods reborn   # the plain game with the ReBorn mod (mods/reborn installed in the copy)
#   pwsh tools/reborn-compat.ps1 -Only win:,art:10    # only the steps whose id starts with one of these (win: crt: itm: art: spl: game)
#
# Test copies only (the folders below are copies of the installs, never the installed games). Exit code 0: no crash, hang or failed step.
param(
    [string]$Game = 'B:\DevDrive\reborn-main-test',
    [string]$Exe = 'SacredReborn.exe',
    [string]$BaselineGame = 'B:\DevDrive\gog-main-test',
    [string]$BaselineExe = 'Sacred.exe',
    [string]$ModSource = '',
    [string]$DllDir = '',
    [string]$WorkRoot = 'B:\DevDrive\sacred-work\reborn-compat',
    [string]$Window = '1600x900',
    [string[]]$Only = @(),
    [string[]]$WithMods = @(),
    [switch]$Baseline,
    [int]$MaxRestarts = 60,
    [int]$HangSeconds = 300
)
$ErrorActionPreference = 'Stop'
$Only = @($Only | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$lock = Join-Path $here 'game-lock.ps1'
$mod = 'reborn-compat_selftest'
$cdb = 'C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\cdb.exe'
if (-not $ModSource) {
    foreach ($c in @(('E:\git\github\sacred-gear-mods\src\' + $mod), ('B:\DevDrive\sacred-work\sacred-gear-mods-rbsuite\src\' + $mod))) {
        if (Test-Path $c) { $ModSource = $c; break }
    }
}
if (-not (Test-Path $ModSource)) { throw "the mod $mod was not found (-ModSource)" }
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$work = Join-Path $WorkRoot $stamp
New-Item -ItemType Directory -Force $work | Out-Null

function Parse-Log([string]$logPath) {
    # -> answers (id, status, detail), open = the last START without an answer (or $null), ended = the mod reached its END line
    $answers = @(); $open = $null; $ended = $false
    if (Test-Path $logPath) {
        $text = [System.IO.File]::ReadAllText($logPath)
        foreach ($line in ($text -split "`r?`n")) {
            if ($line -notmatch '\bRBC (START|PASS|WARN|FAIL|SKIP|END)\b(?: (\S+))?(?: (.*))?$') { continue }
            $kind = $Matches[1]; $id = $Matches[2]; $detail = $Matches[3]
            if ($kind -eq 'START') { $open = $id }
            elseif ($kind -eq 'END') { $ended = $true }
            elseif ($kind -eq 'SKIP') { }
            else { $answers += [pscustomobject]@{ id = $id; status = $kind; detail = $detail }; if ($open -eq $id) { $open = $null } }
        }
    }
    @{ answers = $answers; open = $open; ended = $ended }
}

function Crash-Info([string]$dir) {
    # the fault line SacredBild logged and a short stack from the dump
    $info = ''
    $bild = Join-Path $dir 'SacredBild.log'
    if (Test-Path $bild) {
        $l = Select-String -Path $bild -Pattern 'CRASH: exception' | Select-Object -Last 1
        if ($l) { $info = ($l.Line -replace '^\S+ \[\s*\d+\] ', '') -replace ';? dump written to .*$', '' }
    }
    $dmp = Get-ChildItem $dir -Filter '*.dmp' -ErrorAction SilentlyContinue | Select-Object -Last 1
    if ($dmp -and (Test-Path $cdb)) {
        $out = & $cdb -z $dmp.FullName -c '.ecxr;k 6;q' 2>&1 | Out-String
        $frames = (($out -split "`n") | Where-Object { $_ -match '^[0-9a-f]{8} [0-9a-f]{8} ' } | ForEach-Object { ($_ -split '\s+')[2] }) -join ' < '
        if ($frames) { $info += " [$frames]" }
    }
    $info
}

function Invoke-Suite([string]$game, [string]$exe, [string]$tag) {
    $modDir = Join-Path $game "mods\$mod"
    if (Test-Path $modDir) { Remove-Item -Recurse -Force $modDir }
    Copy-Item -Recurse $ModSource $modDir
    if ($DllDir) { Copy-Item (Join-Path $DllDir 'ddraw.dll'), (Join-Path $DllDir 'SacredGear.dll') $game -Force }
    if ($Only.Count) { Set-Content (Join-Path $modDir 'only.txt') $Only }
    $skip = New-Object System.Collections.Generic.List[string]
    $split = New-Object System.Collections.Generic.List[string]
    $final = [ordered]@{}   # id -> result, the last answer wins
    $runs = 0; $ended = $false
    & $lock acquire -Id 'reborn-compat' -TimeoutSeconds 7200 | Out-Null
    try {
        while (-not $ended -and $runs -le $MaxRestarts) {
            $runs++
            Set-Content (Join-Path $modDir 'skip.txt') $skip
            Set-Content (Join-Path $modDir 'split.txt') $split
            $inst = "rbc-$tag-$stamp-$runs"
            $out = Join-Path $game "GearAutomation\$inst"
            if (Test-Path $out) { Remove-Item -Recurse -Force $out }
            Write-Host ("[{0}] run {1}: starting {2} ({3} steps answered so far)" -f $tag, $runs, $exe, $skip.Count)
            $gameArgs = @('-gear-auto', '-gear-load=1', ("-gear-mods=" + ((@($mod) + @($WithMods)) -join ',')), "-gear-instance=$inst", '-gear-timeout=10800', "-gear-window=$Window")
            $p = Start-Process (Join-Path $game $exe) -WorkingDirectory $game -PassThru -ArgumentList $gameArgs
            $log = Join-Path $out 'SacredGear.log'
            $hung = $false; $lastSize = -1; $lastChange = Get-Date
            while (-not $p.WaitForExit(5000)) {
                $size = if (Test-Path $log) { (Get-Item $log).Length } else { 0 }
                if ($size -ne $lastSize) { $lastSize = $size; $lastChange = Get-Date }
                elseif (((Get-Date) - $lastChange).TotalSeconds -gt $HangSeconds) { $hung = $true; Stop-Process -Id $p.Id -Force; break }
            }
            $p.WaitForExit()
            $exit = $p.ExitCode
            $r = Parse-Log $log
            foreach ($a in $r.answers) { $final[$a.id] = $a; $skip.Add($a.id) }
            $ended = $r.ended
            if ($r.open) {
                $why = if ($hung) { "HANG: no log output for $HangSeconds s" } else { 'CRASH: ' + (Crash-Info $out) }
                if (-not $hung -and $why -eq 'CRASH: ') { $why = "CRASH: exit code $exit" }
                $final[$r.open] = [pscustomobject]@{ id = $r.open; status = $(if ($hung) { 'HANG' } else { 'CRASH' }); detail = $why }
                if ($r.open -match '^(crt|itm):\d+$') { $split.Add($r.open) } else { $skip.Add($r.open) }   # a window of types: run again one type at a time
                Write-Host ("[{0}] step {1}: {2}" -f $tag, $r.open, $why)
                Get-ChildItem $out -Filter '*.dmp' -ErrorAction SilentlyContinue | Copy-Item -Destination $work -Force
            }
            elseif (-not $ended) {
                Write-Host ("[{0}] the run ended without END (exit {1})" -f $tag, $exit)
                if ($r.answers.Count -eq 0 -and $runs -ge 3) { break }
            }
            Copy-Item (Join-Path $out 'SacredGear.log') (Join-Path $work "$tag-run$runs.log") -ErrorAction SilentlyContinue
            Get-ChildItem $out -Filter '*.bmp' -ErrorAction SilentlyContinue | ForEach-Object { Copy-Item $_.FullName (Join-Path $work "$tag-$($_.Name)") -Force }
            Start-Sleep -Seconds 2
        }
    }
    finally { & $lock release -Id 'reborn-compat' | Out-Null }
    @{ results = $final; ended = $ended; runs = $runs }
}

$main = Invoke-Suite $Game $Exe 'reborn'
$base = $null
if ($Baseline) { $base = Invoke-Suite $BaselineGame $BaselineExe 'gog' }

# ---- report
# a window of types that crashed as a whole: dropped when one of its types crashed alone (that one is named), else a warning
function Fold-Batches($res) {
    foreach ($id in @($res.Keys)) {
        if ($id -notmatch '^(crt|itm):\d+$') { continue }
        $kids = @($res.Keys | Where-Object { $_.StartsWith("$id/") })
        if (-not $kids.Count) { continue }
        $badKid = $kids | Where-Object { $res[$_].status -in 'CRASH', 'HANG' }
        if ($badKid) { $res.Remove($id) }
        else { $res[$id] = [pscustomobject]@{ id = $id; status = 'WARN'; detail = 'crashed as a window of types, every type alone was fine: ' + $res[$id].detail } }
    }
}
Fold-Batches $main.results
if ($base) { Fold-Batches $base.results }
$rank = @{ PASS = 0; WARN = 1; FAIL = 2; HANG = 3; CRASH = 3 }
$rows = foreach ($id in $main.results.Keys) {
    $r = $main.results[$id]
    $b = if ($base -and $base.results.Contains($id)) { $base.results[$id] } else { $null }
    [pscustomobject]@{
        id = $id; category = ($id -split ':')[0]; status = $r.status; detail = $r.detail
        baseline = if ($b) { $b.status } else { $null }
        onlyReBorn = [bool]($b -and $rank[$r.status] -gt $rank[$b.status])
    }
}
$bad = @($rows | Where-Object { $rank[$_.status] -ge 2 })
$md = New-Object System.Collections.Generic.List[string]
$md.Add("# ReBorn compatibility run $stamp"); $md.Add('')
$md.Add("Game: $Game\$Exe; window $Window; game starts: $($main.runs); reached the end: $($main.ended)")
if ($DllDir) { $md.Add("DLLs from: $DllDir") }
$md.Add(''); $md.Add('| category | steps | pass | warn | fail | crash/hang |'); $md.Add('|---|---|---|---|---|---|')
foreach ($g in ($rows | Group-Object category | Sort-Object Name)) {
    $c = @{ PASS = 0; WARN = 0; FAIL = 0; X = 0 }
    foreach ($x in $g.Group) { $k = if ($x.status -in 'CRASH', 'HANG') { 'X' } else { $x.status }; $c[$k]++ }
    $md.Add("| $($g.Name) | $($g.Count) | $($c.PASS) | $($c.WARN) | $($c.FAIL) | $($c.X) |")
}
$md.Add('')
if ($bad.Count) {
    $md.Add("## Crashes, hangs and failures ($($bad.Count))"); $md.Add('')
    foreach ($x in ($bad | Sort-Object @{ Expression = { -$rank[$_.status] } }, id)) {
        $note = if ($base) { if ($x.onlyReBorn) { ' **only on ReBorn**' } else { " (baseline: $($x.baseline))" } } else { '' }
        $md.Add("- ``$($x.id)`` $($x.status)$note - $($x.detail)")
    }
    $md.Add('')
}
$warn = @($rows | Where-Object { $_.status -eq 'WARN' })
if ($warn.Count) {
    $md.Add("## Warnings ($($warn.Count)): the step ran but the effect was not seen"); $md.Add('')
    foreach ($x in ($warn | Sort-Object id)) {
        $note = if ($base) { if ($x.onlyReBorn) { ' **only on ReBorn**' } else { " (baseline: $($x.baseline))" } } else { '' }
        $md.Add("- ``$($x.id)``$note - $($x.detail)")
    }
}
$md | Set-Content (Join-Path $work 'report.md') -Encoding UTF8
@{ stamp = $stamp; game = "$Game\$Exe"; runs = $main.runs; ended = $main.ended; results = $rows } | ConvertTo-Json -Depth 5 | Set-Content (Join-Path $work 'report.json') -Encoding UTF8
Write-Host ''
Write-Host (Get-Content (Join-Path $work 'report.md') -Raw)
Write-Host "Report: $work\report.md"
if ($bad.Count -or -not $main.ended) { exit 1 } else { exit 0 }
