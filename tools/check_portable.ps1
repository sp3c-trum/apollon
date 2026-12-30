<#
Sprawdza wersję przenośną (dist\apollon-<wersja>-portable.zip, tools/make_installer.py):
rozpakowuje ją do folderu z polskimi znakami, uruchamia okno i demona bez zmiennych, które
przestawiają katalogi danych, i sprawdza, że wszystko jest w folderze data, a w AppData
i rejestrze nic się nie zmieniło. Odtwarzanie idzie na prawdziwą kartę z głośnością 0.

    powershell -ExecutionPolicy Bypass -File tools\check_portable.ps1 [-Zip <plik>]

Zamknij wcześniej własnego apollona: zmienia te same katalogi. Kod wyjścia 1 = coś zawiodło.
#>
param([string]$Zip, [string]$Audio)
$ErrorActionPreference = 'Stop'
$utf8 = New-Object System.Text.UTF8Encoding $false
[Console]::OutputEncoding = $utf8
$root = Split-Path -Parent $PSScriptRoot
if (-not $Zip) {
    $Zip = Get-ChildItem (Join-Path $root 'dist') -Filter 'apollon-*-portable.zip' |
        Sort-Object LastWriteTime | Select-Object -Last 1 -ExpandProperty FullName
}
if (-not $Zip) { throw 'Brak ZIP w dist: najpierw tools\make_installer.py' }
if (-not $Audio) { $Audio = Join-Path $root 'build-dist\tests\sine_long.flac' }
if (-not (Test-Path $Audio)) { throw "Brak pliku: $Audio" }
if (Get-Process apollon, apollond -ErrorAction SilentlyContinue) { throw 'Działa apollon: zamknij go i uruchom skrypt jeszcze raz' }

$script:failed = 0
function Add-Result([bool]$Ok, [string]$What, [string]$Info = '') {
    if (-not $Ok) { $script:failed++ }
    $mark = if ($Ok) { 'OK   ' } else { 'BŁĄD ' }
    Write-Output "$mark $What  $Info"
}
function Wait-Until([scriptblock]$Test, [int]$Ms = 15000) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    do {
        $r = & $Test
        if ($r) { return $r }
        Start-Sleep -Milliseconds 200
    } while ($clock.ElapsedMilliseconds -lt $Ms)
}
# Dane i rejestr zainstalowanego apollona: mają wyglądać tak samo przed i po.
function Get-System {
    $parts = @(foreach ($d in "$env:APPDATA\apollon", "$env:LOCALAPPDATA\apollon") {
        if (Test-Path $d) { Get-ChildItem $d -Recurse -Force | ForEach-Object { "$($_.FullName) $($_.Length) $($_.LastWriteTimeUtc.Ticks)" } }
    })
    foreach ($k in 'Classes\AppUserModelId\io.github.sp3c_trum.Apollon', 'Microsoft\Windows\CurrentVersion\Notifications\Settings\io.github.sp3c_trum.Apollon',
        'Classes\Applications\apollon.exe', 'Classes\apollon.flac', 'Classes\apollon.mp3', 'Classes\apollon.m3u', 'Classes\apollon.m3u8') {
        $parts += "$k $(Test-Path "HKCU:\Software\$k")"
    }
    $jump = Get-ChildItem "$env:APPDATA\Microsoft\Windows\Recent\CustomDestinations" -ErrorAction SilentlyContinue |
        Where-Object { $t = [IO.File]::ReadAllBytes($_.FullName); [Text.Encoding]::Unicode.GetString($t).Contains($work) }
    $parts += "lista skoków tej kopii: $(@($jump).Count)"
    return $parts -join "`n"
}
function New-StartInfo([string]$Exe, [string]$Arguments) {
    $si = New-Object Diagnostics.ProcessStartInfo $Exe, $Arguments
    $si.WorkingDirectory = $work
    $si.UseShellExecute = $false
    $si.CreateNoWindow = $true
    foreach ($n in @($si.EnvironmentVariables.Keys) -like 'APOLLON_*') { $si.EnvironmentVariables.Remove($n) }
    $si.EnvironmentVariables['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    $si.EnvironmentVariables['LANGUAGE'] = 'pl'
    # Bez toastu (założyłby AUMID) i bez sieci: zamknięty port.
    $si.EnvironmentVariables['APOLLON_NOTIFICATIONS'] = 'off'
    foreach ($n in 'LRCLIB', 'ACOUSTID', 'MUSICBRAINZ', 'COVERART') { $si.EnvironmentVariables["APOLLON_${n}_URL"] = 'http://127.0.0.1:9' }
    return $si
}
function Invoke-Ctl([string]$Arguments) {
    $si = New-StartInfo (Join-Path $bin 'apollonctl.exe') $Arguments
    $si.RedirectStandardOutput = $true
    $si.StandardOutputEncoding = $utf8
    $si.RedirectStandardError = $true
    $p = [Diagnostics.Process]::Start($si)
    $out = $p.StandardOutput.ReadToEnd()
    [void]$p.StandardError.ReadToEnd()
    if (-not $p.WaitForExit(15000)) { $p.Kill() }
    return [pscustomobject]@{ Code = $p.ExitCode; Out = $out }
}

$work = Join-Path ([IO.Path]::GetTempPath()) ('apollon przenośny ' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
[void](New-Item -ItemType Directory $work)
$gui = $null
try {
    $sum = ((Get-Content "$Zip.sha256") -split ' ')[0]
    Add-Result ((Get-FileHash $Zip).Hash -eq $sum) 'suma SHA-256'
    # tar.exe z Windows: szybszy od Expand-Archive i bez limitu długości ścieżki.
    & "$env:SystemRoot\System32\tar.exe" -xf $Zip -C $work
    Add-Result ($LASTEXITCODE -eq 0) 'rozpakowanie'
    $top = @(Get-ChildItem $work)
    Add-Result ($top.Count -eq 1) 'w środku jeden folder' ($top.Name -join ', ')
    # Polskie znaki dopiero teraz: tar bierze ścieżki w stronie kodowej systemu.
    Rename-Item $top[0].FullName 'Zażółć apollon'
    $prog = Join-Path $work 'Zażółć apollon'
    $bin = Join-Path $prog 'bin'
    $data = Join-Path $prog 'data'
    Add-Result ((Test-Path "$prog\portable.ini") -and -not (Test-Path $data)) 'portable.ini jest, danych jeszcze nie ma'
    $music = Join-Path $work 'Żółty utwór 2.flac'
    Copy-Item $Audio $music
    $before = Get-System

    $gui = [Diagnostics.Process]::Start((New-StartInfo (Join-Path $bin 'apollon.exe') ''))
    $status = Wait-Until { $s = Invoke-Ctl 'status'; if ($s.Code -eq 0) { $s } }
    Add-Result ([bool]$status) 'okno, demon i apollonctl na wspólnym kanale'
    [void](Invoke-Ctl 'volume 0')
    $second = [Diagnostics.Process]::Start((New-StartInfo (Join-Path $bin 'apollon.exe') "`"$music`""))
    $plays = Wait-Until { $s = Invoke-Ctl 'status'; if ($s.Out -match 'Żółty utwór 2') { $s } }
    Add-Result ($second.WaitForExit(10000) -and $second.ExitCode -eq 0 -and $plays) 'plik podany drugiej kopii gra'
    [void](Invoke-Ctl 'stop')
    $gui.Refresh()
    [void]$gui.CloseMainWindow()
    $closed = $gui.WaitForExit(10000)
    $gone = Wait-Until { -not (Get-Process apollond -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$bin*" }) } 20000
    Add-Result ($closed -and $gone) 'zamknięcie okna kończy też demona'

    $missing = 'library.db', 'gui.ini', 'themes', 'logs' | Where-Object { -not (Test-Path (Join-Path $data $_)) }
    Add-Result (-not $missing) 'dane w folderze data' ((Get-ChildItem $data -ErrorAction SilentlyContinue).Name -join ', ')
    $outside = Get-ChildItem $prog | Where-Object { $_.Name -notin 'bin', 'etc', 'lib', 'share', 'data', 'portable.ini' -and $_.Extension -notin '.txt', '.md' }
    Add-Result (-not $outside) 'nic poza data w folderze programu' ($outside.Name -join ', ')
    $after = Get-System
    Add-Result ($before -ceq $after) 'AppData, rejestr i listy skoków bez zmian'
    if ($before -cne $after) { Compare-Object ($before -split "`n") ($after -split "`n") | Format-Table -AutoSize -Wrap | Out-String | Write-Output }
} finally {
    # Tylko programy z tego folderu.
    Get-Process apollon, apollond -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$work*" } | Stop-Process -Force
    Start-Sleep -Milliseconds 300
    Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Output "`nBłędów: $script:failed"
exit [int]($script:failed -gt 0)
