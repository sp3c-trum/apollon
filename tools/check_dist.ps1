<#
Sprawdza paczkę wydania (tools/make_dist.py) bez MSYS2: programy dostają puste środowisko,
a w PATH tylko katalog bin paczki i Windows. Opis i próba w Piaskownicy: docs/RELEASE.md.

    powershell -ExecutionPolicy Bypass -File tools\check_dist.ps1 [-Dist <folder>] [-InPlace]

Paczka jest najpierw kopiowana do folderu ze spacją i polskimi znakami w nazwie: tak wykrywa
się ścieżki zaszyte przy budowaniu. -InPlace sprawdza ją tam, gdzie leży. Dane użytkownika
(baza, ustawienia, dziennik) są osobne, a odtwarzanie idzie na prawdziwą kartę z głośnością 0.
Raport: dist\check_dist.txt i zrzut okna dist\check_dist.png. Kod wyjścia 1 = coś zawiodło.
#>
param(
    [string]$Dist,
    [string]$Build,
    [string]$Audio,
    [switch]$InPlace
)
$ErrorActionPreference = 'Stop'
$utf8 = New-Object System.Text.UTF8Encoding $false
[Console]::OutputEncoding = $utf8
$root = Split-Path -Parent $PSScriptRoot
if (-not $Build) { $Build = Join-Path $root 'build-dist' }
if (-not $Dist) {
    $Dist = Get-ChildItem (Join-Path $root 'dist') -Directory -Filter 'apollon-*' |
        Where-Object { Test-Path (Join-Path $_.FullName 'dlls.txt') } |
        Sort-Object LastWriteTime | Select-Object -Last 1 -ExpandProperty FullName
}
if (-not $Dist) { throw 'Brak paczki w dist: najpierw tools\make_dist.py' }
$Dist = (Resolve-Path $Dist).Path
if (-not $Audio) { $Audio = Join-Path $Build 'tests\sine_long.flac' }
$probe = Join-Path $Build 'tools\dist_probe.exe'
foreach ($file in $Audio, $probe) { if (-not (Test-Path $file)) { throw "Brak pliku: $file" } }

Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Text;
public static class DistWin {
    delegate bool EnumProc(IntPtr h, IntPtr p);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc cb, IntPtr p);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
    struct RECT { public int L, T, R, B; }
    // Widoczne okno procesu; cls = "": dowolna klasa.
    public static IntPtr Find(int pid, string cls) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, p) => {
            uint owner; GetWindowThreadProcessId(h, out owner);
            if (owner != pid || !IsWindowVisible(h)) return true;
            var name = new StringBuilder(256); GetClassName(h, name, 256);
            if (!String.IsNullOrEmpty(cls) && name.ToString() != cls) return true;
            found = h; return false;
        }, IntPtr.Zero);
        return found;
    }
    // Zapisuje obraz okna; zwraca liczbę różnych kolorów w siatce próbek (puste okno = 1–2).
    public static int Capture(IntPtr h, string path) {
        RECT r; GetWindowRect(h, out r);
        using (var bmp = new Bitmap(Math.Max(1, r.R - r.L), Math.Max(1, r.B - r.T)))
        using (var g = Graphics.FromImage(bmp)) {
            IntPtr dc = g.GetHdc();
            PrintWindow(h, dc, 2);
            g.ReleaseHdc(dc);
            bmp.Save(path);
            var colors = new HashSet<int>();
            for (int y = 0; y < bmp.Height; y += 4)
                for (int x = 0; x < bmp.Width; x += 4) colors.Add(bmp.GetPixel(x, y).ToArgb());
            return colors.Count;
        }
    }
}
'@

$results = New-Object System.Collections.ArrayList
function Add-Result([bool]$Ok, [string]$What, [string]$Detail) {
    [void]$results.Add([pscustomobject]@{ Ok = $Ok; What = $What; Detail = $Detail })
    $mark = if ($Ok) { 'OK  ' } else { 'BŁĄD' }
    Write-Host "$mark  $What  $Detail"
}

$tag = [guid]::NewGuid().ToString('N').Substring(0, 8)
$work = Join-Path ([IO.Path]::GetTempPath()) "apollon próba $tag"
$data = Join-Path $work 'dane'
[void](New-Item -ItemType Directory -Force (Join-Path $data 'config'))
$pkg = $Dist
if (-not $InPlace) {
    $pkg = Join-Path $work 'Zażółć apollon'
    Copy-Item $Dist $pkg -Recurse
}
$bin = Join-Path $pkg 'bin'
$ipc = "apollon-dist-$tag"

function New-StartInfo([string]$Exe, [string[]]$Arguments) {
    $si = New-Object Diagnostics.ProcessStartInfo
    $si.FileName = $Exe
    $si.Arguments = ($Arguments | ForEach-Object { '"' + $_ + '"' }) -join ' '
    $si.WorkingDirectory = $data
    $si.UseShellExecute = $false
    $si.CreateNoWindow = $true
    $si.RedirectStandardOutput = $true
    $si.RedirectStandardError = $true
    $si.StandardOutputEncoding = $utf8
    $si.StandardErrorEncoding = $utf8
    $si.EnvironmentVariables.Clear()
    foreach ($name in 'SystemRoot', 'SystemDrive', 'windir', 'TEMP', 'TMP', 'USERPROFILE', 'USERNAME',
        'APPDATA', 'LOCALAPPDATA', 'ProgramData', 'ProgramFiles', 'ComSpec', 'NUMBER_OF_PROCESSORS') {
        $value = [Environment]::GetEnvironmentVariable($name)
        if ($value) { $si.EnvironmentVariables[$name] = $value }
    }
    $own = @{
        PATH = "$bin;$env:SystemRoot\System32;$env:SystemRoot"
        LANGUAGE = 'pl'
        APOLLON_DB = Join-Path $data 'library.db'
        APOLLON_CONFIG_DIR = Join-Path $data 'config'
        APOLLON_LOG_DIR = Join-Path $data 'logs'
        APOLLON_LYRICS_DIR = Join-Path $data 'lyrics'
        APOLLON_TAGGER_DIR = Join-Path $data 'tagger'
        APOLLON_ACOUSTID_USER_ENTRY = 'apollon-test/acoustid-user'
        APOLLON_NOTIFICATIONS = 'off'
        APOLLON_TASKBAR = 'off'
        # Zamknięty port: próba nie wysyła niczego do sieci.
        APOLLON_LRCLIB_URL = 'http://127.0.0.1:9'
        APOLLON_ACOUSTID_URL = 'http://127.0.0.1:9'
        APOLLON_MUSICBRAINZ_URL = 'http://127.0.0.1:9'
        APOLLON_COVERART_URL = 'http://127.0.0.1:9'
    }
    foreach ($name in $own.Keys) { $si.EnvironmentVariables[$name] = $own[$name] }
    return $si
}

function Invoke-Tool([string]$Exe, [string[]]$Arguments, [int]$TimeoutMs = 20000) {
    $p = [Diagnostics.Process]::Start((New-StartInfo $Exe $Arguments))
    $out = $p.StandardOutput.ReadToEndAsync()
    $err = $p.StandardError.ReadToEndAsync()
    if (-not $p.WaitForExit($TimeoutMs)) { $p.Kill(); return @{ Code = -1; Out = ''; Err = 'przekroczony czas' } }
    return @{ Code = $p.ExitCode; Out = $out.Result.Trim(); Err = $err.Result.Trim() }
}

function Wait-Until([scriptblock]$Condition, [int]$TimeoutMs = 20000) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    while ($clock.ElapsedMilliseconds -lt $TimeoutMs) {
        $value = & $Condition
        if ($value) { return $value }
        Start-Sleep -Milliseconds 100
    }
    return $null
}

# Moduły spoza paczki i Windows = zależność, której u użytkownika nie będzie.
function Test-Modules([Diagnostics.Process]$Process, [string]$What, [string[]]$Allowed = @()) {
    $Process.Refresh()
    $paths = @($Process.Modules | ForEach-Object { $_.FileName })
    $places = @($pkg, $env:SystemRoot) + $Allowed
    $foreign = @($paths | Where-Object {
            $path = $_
            -not ($places | Where-Object { $path.StartsWith($_, [StringComparison]::OrdinalIgnoreCase) })
        })
    # Nakładki i rozszerzenia innych programów to nie nasze zależności: liczy się tylko MSYS2.
    $msys = @($foreign | Where-Object { $_ -match 'msys|mingw|clang64|cygwin' -or $_.StartsWith($root) })
    $own = @($paths | Where-Object { $_.StartsWith($pkg, [StringComparison]::OrdinalIgnoreCase) }).Count
    $detail = "$own z paczki, $($paths.Count) razem"
    if ($foreign) { $detail += '; spoza paczki i Windows: ' + ($foreign -join ', ') }
    Add-Result ($own -gt 0 -and $msys.Count -eq 0) "DLL: $What" $detail
}

$gui = $null
$daemon = $null
$probeProcess = $null
try {
    # 1. Pliki
    $junk = @(Get-ChildItem $pkg -Recurse -File -Include *.a, *.h, *.pc, *.pdb, *.debug, *.la)
    Add-Result ($junk.Count -eq 0) 'bez plików dla programistów' ($junk.Name -join ', ')
    $version = (Split-Path -Leaf $Dist) -replace '^apollon-', ''
    foreach ($exe in 'apollon', 'apollond', 'apollonctl') {
        $info = (Get-Item (Join-Path $bin "$exe.exe")).VersionInfo
        Add-Result ($info.ProductVersion -eq $version) "wersja w $exe.exe" $info.ProductVersion
    }
    foreach ($exe in 'apollond', 'apollonctl') {
        $r = Invoke-Tool (Join-Path $bin "$exe.exe") @('--version')
        Add-Result ($r.Code -eq 0 -and $r.Out -eq "$exe $version") "$exe --version" "$($r.Out) $($r.Err)"
    }

    # 2. Zasoby GTK i okno wyboru folderu
    $icons = @(Get-ChildItem (Join-Path $root 'client-gtk'), (Join-Path $root 'platform') -Recurse -File -Include *.c, *.h, *.ui, *.css |
            Select-String -Pattern '[a-z0-9]+(-[a-z0-9]+)*-symbolic\b' -AllMatches |
            ForEach-Object { $_.Matches } | ForEach-Object { $_.Value } | Sort-Object -Unique)
    $probeProcess = [Diagnostics.Process]::Start((New-StartInfo $probe $icons))
    $err = $probeProcess.StandardError.ReadToEndAsync()
    $lines = 0
    while ($null -ne ($line = $probeProcess.StandardOutput.ReadLine())) {
        $part = $line.Split("`t")
        if ($part[0] -eq 'CZEKA') {
            $dialog = Wait-Until { $h = [DistWin]::Find($probeProcess.Id, '#32770'); if ($h -ne [IntPtr]::Zero) { $h } } 30000
            Add-Result ($null -ne $dialog) 'systemowe okno wyboru folderu na ekranie' ''
            Test-Modules $probeProcess 'próbnik zasobów' @($probe)
            if ($dialog) {
                Start-Sleep -Milliseconds 700
                [void][DistWin]::PostMessage($dialog, 0x10, [IntPtr]::Zero, [IntPtr]::Zero)
            }
        } elseif ($part.Count -ge 3) {
            $lines++
            $ok = $part[0] -eq 'OK'
            if ($ok -and $part[1] -eq 'ikona z pliku SVG') { $ok = $part[2].StartsWith($pkg, [StringComparison]::OrdinalIgnoreCase) }
            Add-Result $ok $part[1] $part[2]
        }
    }
    $probeProcess.WaitForExit()
    Add-Result ($probeProcess.ExitCode -eq 0 -and $lines -ge 9) 'próbnik zasobów do końca' "kod $($probeProcess.ExitCode), wyników $lines"
    if ($err.Result.Trim()) { Add-Result $false 'ostrzeżenia próbnika' $err.Result.Trim() }

    # 3. Prawdziwy apollon.exe: okno i demon uruchomiony przez niego
    $gui = [Diagnostics.Process]::Start((New-StartInfo (Join-Path $bin 'apollon.exe') @('--ipc-name', $ipc, '--instance-name', "$ipc-okno")))
    $guiOut = $gui.StandardOutput.ReadToEndAsync()
    $guiErr = $gui.StandardError.ReadToEndAsync()
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $window = Wait-Until { $h = [DistWin]::Find($gui.Id, ''); if ($h -ne [IntPtr]::Zero) { $h } } 20000
    Add-Result ($null -ne $window) 'okno apollona' "$($clock.ElapsedMilliseconds) ms"
    $daemonId = Wait-Until {
        Get-CimInstance Win32_Process -Filter "Name='apollond.exe'" |
            Where-Object { $_.CommandLine -like "*$ipc*" } | Select-Object -First 1 -ExpandProperty ProcessId
    }
    if ($daemonId) { $daemon = Get-Process -Id $daemonId }
    Add-Result ($daemon -and [IO.Path]::GetFullPath($daemon.Path) -eq (Join-Path $bin 'apollond.exe')) 'demon z paczki' "$($daemon.Path)"

    # 4. Odtwarzanie na prawdziwym wyjściu, bezgłośnie
    $ctl = Join-Path $bin 'apollonctl.exe'
    $song = Join-Path $data 'Żółty utwór.flac'
    Copy-Item $Audio $song
    $volume = Invoke-Tool $ctl @('--ipc-name', $ipc, 'volume', '0')
    if ($volume.Code -eq 0) {
        $play = Invoke-Tool $ctl @('--ipc-name', $ipc, 'play', $song)
        Add-Result ($play.Code -eq 0) 'apollonctl play' "$($play.Out) $($play.Err)"
        $status = Wait-Until {
            $s = (Invoke-Tool $ctl @('--ipc-name', $ipc, 'status')).Out
            if ($s -match 'pozycja:\s+0:0[1-9]') { $s }
        } 10000
        Add-Result ($null -ne $status) 'odtwarzanie pliku FLAC' (($status -split "`n" | Select-String 'pozycja|utwór') -join '; ')
    } else {
        Add-Result $false 'apollonctl volume 0' "$($volume.Out) $($volume.Err)"
    }
    if ($gui -and -not $gui.HasExited) {
        Test-Modules $gui 'apollon.exe'
        if ($daemon) { Test-Modules $daemon 'apollond.exe' }
        $shot = Join-Path (Split-Path $Dist) 'check_dist.png'
        $colors = [DistWin]::Capture($window, $shot)
        Add-Result ($colors -gt 20) 'okno coś rysuje' "$colors kolorów, zrzut: $shot"
        [void][DistWin]::PostMessage($window, 0x10, [IntPtr]::Zero, [IntPtr]::Zero)
        $closed = $gui.WaitForExit(15000)
        Add-Result ($closed -and $gui.ExitCode -eq 0) 'zamknięcie okna' $(if ($closed) { "kod $($gui.ExitCode)" } else { 'nie zamknęło się' })
        if ($closed) {
            $text = ($guiOut.Result + $guiErr.Result).Trim()
            # GIO chce uruchomić magistralę D-Bus przez gdbus.exe. apollon z niej nie korzysta
            # (platform/single_instance.h, platform/notify.h), więc paczka go nie ma.
            $text = (($text -split "`r?`n") -notmatch 'win32 session dbus binary not found' | Where-Object { $_ }) -join "`n"
            Add-Result ($text -notmatch 'WARNING|CRITICAL|ERROR') 'bez ostrzeżeń GTK i GLib' $text
        }
    } else {
        Add-Result $false 'apollon.exe działa' 'zakończył się przed czasem'
    }
    [void](Invoke-Tool $ctl @('--ipc-name', $ipc, 'quit'))
    if ($daemon) { Add-Result ($daemon.WaitForExit(10000)) 'koniec demona' '' }
} catch {
    Add-Result $false 'skrypt' "$_"
} finally {
    # Tylko programy uruchomione przez tę próbę.
    foreach ($p in $probeProcess, $gui, $daemon) { if ($p -and -not $p.HasExited) { $p.Kill(); [void]$p.WaitForExit(5000) } }
}

$bad = @($results | Where-Object { -not $_.Ok })
$place = if ($InPlace) { 'na miejscu' } else { 'z kopii w folderze ze spacją i polskimi znakami' }
$report = @("Paczka: $Dist ($place)", "Data: $(Get-Date -Format 'yyyy-MM-dd HH:mm')", '')
$report += $results | ForEach-Object { '{0}  {1}  {2}' -f $(if ($_.Ok) { 'OK  ' } else { 'BŁĄD' }), $_.What, $_.Detail }
$report += '', "Razem: $($results.Count), błędów: $($bad.Count)"
$reportPath = Join-Path (Split-Path $Dist) 'check_dist.txt'
[IO.File]::WriteAllLines($reportPath, [string[]]$report, $utf8)
Write-Host "`nRazem: $($results.Count), błędów: $($bad.Count). Raport: $reportPath"
if ($bad.Count -eq 0) {
    Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
    exit 0
}
Write-Host "Dane próby i dziennik demona zostają w: $work"
exit 1
