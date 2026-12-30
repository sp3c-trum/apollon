<#
Próba instalatora od początku do końca (uruchamiana ręcznie, nie w meson test):

    powershell -ExecutionPolicy Bypass -File tools\test_installer.ps1 [-Clean]

Używa wariantu próbnego (tools\make_installer.py --package-only --test-variant): ten sam
installer\apollon.iss i ta sama paczka, ale inne nazwy (apollon-proba) aplikacji, katalogów
danych, skrótu, AppUserModelID i wpisu poświadczeń. Dzięki temu „usuń także dane” nie dotyka
prawdziwych danych; skrypt na końcu porównuje je z początkiem. Naprawdę wspólny jest tylko
font Inter: próba instaluje go i usuwa, a gdy już był, zostawia.

Raport: dist\test_installer.txt. Kod wyjścia 1 = coś zawiodło. -Clean usuwa ślady przerwanej
poprzedniej próby (wyłącznie rzeczy o nazwach próbnych).
#>
param([switch]$Clean)
$ErrorActionPreference = 'Stop'
$utf8 = New-Object System.Text.UTF8Encoding $false
[Console]::OutputEncoding = $utf8
$root = Split-Path -Parent $PSScriptRoot
$distRoot = Join-Path $root 'dist'
$setup = Get-ChildItem (Join-Path $distRoot 'installer-test') -Filter 'apollon-*-proba.exe' -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime | Select-Object -Last 1
if (-not $setup) { throw 'Brak instalatora próbnego: python tools\make_installer.py --package-only --test-variant' }
$version = $setup.Name -replace '^apollon-(.+)-proba\.exe$', '$1'
$dist = Join-Path $distRoot "apollon-$version"
$iss = Join-Path $root 'installer\apollon.iss'
if ((Get-Item $iss).LastWriteTime -gt $setup.LastWriteTime) { throw 'apollon.iss nowszy od instalatora próbnego: zbuduj go jeszcze raz' }
$audio = Join-Path $root 'build-dist\tests\sine_long.flac'
if (-not (Test-Path $audio)) { throw "Brak pliku: $audio" }

$name = 'apollon-proba'
$guid = '{2BB9B9D9-BB74-4A3A-BD9D-9562F206181F}'
$aumid = 'io.github.sp3c_trum.Apollon.Proba'
$credential = 'apollon-proba/acoustid-user'
$roaming = Join-Path $env:APPDATA $name
$local = Join-Path $env:LOCALAPPDATA $name
$startLink = Join-Path ([Environment]::GetFolderPath('Programs')) "$name.lnk"
$desktopLink = Join-Path ([Environment]::GetFolderPath('Desktop')) "$name.lnk"
$uninstallKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\${guid}_is1"
$aumidKey = "HKCU:\Software\Classes\AppUserModelId\$aumid"
$notifyKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Notifications\Settings\$aumid"
$fontsKey = 'HKCU:\Software\Microsoft\Windows NT\CurrentVersion\Fonts'
$fontsDir = Join-Path $env:LOCALAPPDATA 'Microsoft\Windows\Fonts'
$classes = 'HKCU:\Software\Classes'
$types = 'flac', 'mp3', 'm3u', 'm3u8'
$jumpDir = Join-Path $env:APPDATA 'Microsoft\Windows\Recent\CustomDestinations'

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class InstWin {
    delegate bool EnumProc(IntPtr h, IntPtr p);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc cb, IntPtr p);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    public static bool HasWindow(int pid) {
        bool found = false;
        EnumWindows((h, p) => {
            uint owner; GetWindowThreadProcessId(h, out owner);
            if (owner == pid && IsWindowVisible(h)) found = true;
            return !found;
        }, IntPtr.Zero);
        return found;
    }
    [DllImport("shlwapi.dll", CharSet = CharSet.Unicode)]
    static extern int AssocQueryStringW(int flags, int str, string assoc, string extra, StringBuilder o, ref int n);
    // Program, który Windows otworzy dwuklikiem.
    public static string DefaultCommand(string ext) {
        int n = 1024; var b = new StringBuilder(n);
        return AssocQueryStringW(0, 1, ext, null, b, ref n) == 0 ? b.ToString() : "";
    }
    [ComImport, Guid("973810AE-9599-4B88-9E4D-6EE98C9552DA"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IEnumHandlers { [PreserveSig] int Next(uint n, out IHandler h, out uint got); }
    [ComImport, Guid("F04061AC-1659-4A3F-A954-775AA57FC083"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IHandler {
        void GetName([MarshalAs(UnmanagedType.LPWStr)] out string s);
        void GetUIName([MarshalAs(UnmanagedType.LPWStr)] out string s);
    }
    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    static extern int SHAssocEnumHandlers(string ext, int filter, out IEnumHandlers e);
    // „Otwórz za pomocą”: „nazwa=program” tak, jak pokazuje je Eksplorator.
    public static string[] OpenWith(string ext) {
        var l = new System.Collections.Generic.List<string>();
        IEnumHandlers e; IHandler h; uint got;
        if (SHAssocEnumHandlers(ext, 0, out e) != 0) return l.ToArray();
        while (e.Next(1, out h, out got) == 0 && got == 1) {
            string path, ui; h.GetName(out path); h.GetUIName(out ui); l.Add(ui + "=" + path);
        }
        return l.ToArray();
    }
    [DllImport("advapi32.dll", CharSet = CharSet.Unicode)] static extern bool CredReadW(string t, uint type, uint f, out IntPtr c);
    [DllImport("advapi32.dll")] static extern void CredFree(IntPtr c);
    public static bool HasCredential(string target) {
        IntPtr c; if (!CredReadW(target, 1, 0, out c)) return false;
        CredFree(c); return true;
    }
    [ComImport, Guid("6332DEBF-87B5-4670-90C0-5E57B408A49E"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IDestinationList {
        void SetAppID([MarshalAs(UnmanagedType.LPWStr)] string id);
        [return: MarshalAs(UnmanagedType.IUnknown)] object BeginList(out uint slots, ref Guid iid);
        void AppendCategory(IntPtr n, IntPtr a);
        void AppendKnownCategory(int c);
        void AddUserTasks([MarshalAs(UnmanagedType.IUnknown)] object a);
        void CommitList();
    }
    [ComImport, Guid("5632B1A4-E38A-400A-928A-D4CD63230295"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface ICollection {
        void GetCount(out uint n);
        void GetAt(uint i, ref Guid iid, out IntPtr p);
        void AddObject([MarshalAs(UnmanagedType.IUnknown)] object o);
    }
    [ComImport, Guid("000214F9-0000-0000-C000-000000000046"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IShellLink {
        void a1(); void a2(); void a3(); void a4();
        void SetDescription([MarshalAs(UnmanagedType.LPWStr)] string s);
        void b1(); void b2(); void b3(); void b4(); void b5(); void b6(); void b7(); void b8(); void b9(); void b10(); void b11(); void b12();
        void SetPath([MarshalAs(UnmanagedType.LPWStr)] string s);
    }
    [StructLayout(LayoutKind.Sequential, Pack = 4)] struct Key { public Guid G; public uint Pid; }
    [StructLayout(LayoutKind.Sequential)] struct Var { public ushort Vt; ushort r1, r2, r3; public IntPtr P; IntPtr q; }
    [ComImport, Guid("886D8EEB-8CF2-4446-8D02-CDBA1DBDCF99"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    interface IStore {
        void GetCount(out uint n); void GetAt(uint i, out Key k); void GetValue(ref Key k, out Var v);
        void SetValue(ref Key k, ref Var v); void Commit();
    }
    // Lista skoków z jednym zadaniem, jak robi to apollon (platform/win32/jump_list.c).
    public static void MakeJumpList(string id, string exe) {
        var link = Activator.CreateInstance(Type.GetTypeFromCLSID(new Guid("00021401-0000-0000-C000-000000000046")));
        ((IShellLink)link).SetPath(exe);
        var key = new Key { G = new Guid("F29F85E0-4FF9-1068-AB91-08002B27B3D9"), Pid = 2 };
        var title = new Var { Vt = 31, P = Marshal.StringToCoTaskMemUni("proba") };
        ((IStore)link).SetValue(ref key, ref title); ((IStore)link).Commit();
        var all = Activator.CreateInstance(Type.GetTypeFromCLSID(new Guid("2D3468C1-36A7-43B6-AC24-D3F02FD9607A")));
        ((ICollection)all).AddObject(link);
        var list = (IDestinationList)Activator.CreateInstance(Type.GetTypeFromCLSID(new Guid("77F10CF0-3DB5-4966-B520-B7C54FD35ED6")));
        list.SetAppID(id);
        uint slots; var iid = new Guid("92CA9DCD-5622-4BBA-A805-5E9F541BD8C9");
        list.BeginList(out slots, ref iid);
        list.AddUserTasks(all);
        list.CommitList();
    }
}
'@

$results = New-Object System.Collections.ArrayList
function Add-Result([bool]$Ok, [string]$What, [string]$Detail) {
    [void]$results.Add([pscustomobject]@{ Ok = $Ok; What = $What; Detail = $Detail })
    $mark = if ($Ok) { 'OK  ' } else { 'BŁĄD' }
    Write-Host "$mark  $What  $Detail"
}
function Add-Note([string]$Text) {
    [void]$results.Add([pscustomobject]@{ Ok = $true; What = "--- $Text"; Detail = '' })
    Write-Host "--- $Text"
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

function Get-Inter {
    if (-not (Test-Path $fontsKey)) { return @() }
    @((Get-Item $fontsKey).GetValueNames() | Where-Object { $_ -match '^Inter\b' } | Sort-Object)
}
function Get-Files([string]$Dir) {
    if (-not (Test-Path $Dir)) { return @() }
    @(Get-ChildItem $Dir -Recurse -Force -File | ForEach-Object {
            '{0}|{1}|{2}' -f $_.FullName, $_.Length, $_.LastWriteTimeUtc.Ticks } | Sort-Object)
}
# Rejestracja „Otwórz za pomocą” wariantu próbnego.
function Get-Associations {
    foreach ($k in @($types | ForEach-Object { "$classes\$name.$_" }) + "$classes\Applications\$name.exe") { if (Test-Path $k) { $k } }
    foreach ($x in $types) {
        $key = Get-Item "$classes\.$x\OpenWithProgids" -ErrorAction SilentlyContinue
        if ($key -and $key.GetValueNames() -contains "$name.$x") { "$classes\.$x\OpenWithProgids: $name.$x" }
    }
}
# Klucze rozszerzeń z cudzymi wpisami: mają wyglądać tak samo przed i po.
function Get-ExtKeys {
    foreach ($x in $types) {
        $top = Get-Item "$classes\.$x" -ErrorAction SilentlyContinue
        if (-not $top) { "$x brak"; continue }
        foreach ($k in @($top) + @(Get-ChildItem $top.PSPath -Recurse)) {
            $k.Name
            foreach ($v in $k.GetValueNames()) { "$($k.Name)|$v|$($k.GetValue($v))" }
        }
    }
}
function Get-DefaultApps {
    foreach ($x in $types) {
        $u = Get-ItemProperty "HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\FileExts\.$x\UserChoice" -ErrorAction SilentlyContinue
        "$x $($u.ProgId) $([InstWin]::DefaultCommand(".$x"))"
    }
}
# Wszystkie miejsca, w których apollon-proba może zostawić ślad.
function Get-Traces {
    $t = @()
    foreach ($p in $roaming, $local, $startLink, $desktopLink, $uninstallKey, $aumidKey, $notifyKey) { if (Test-Path $p) { $t += $p } }
    if ([InstWin]::HasCredential($credential)) { $t += "poświadczenie $credential" }
    $t += Get-Associations
    $t += Get-Inter | ForEach-Object { "font w rejestrze: $_" }
    if (Test-Path $fontsDir) { $t += Get-ChildItem $fontsDir -Filter 'Inter*' | ForEach-Object { $_.FullName } }
    if (Test-Path $jumpDir) {
        $t += Get-ChildItem $jumpDir -Force -File | Where-Object { [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($_.FullName)).Replace("`0", '').Contains($name) } |
            ForEach-Object { $_.FullName }
    }
    return @($t)
}
# Prawdziwy apollon na tym komputerze: po próbie ma być dokładnie taki sam.
function Get-Real {
    $r = @(Get-Files (Join-Path $env:APPDATA 'apollon')) + @(Get-Files (Join-Path $env:LOCALAPPDATA 'apollon'))
    foreach ($k in 'Software\Classes\AppUserModelId\io.github.sp3c_trum.Apollon',
        'Software\Microsoft\Windows\CurrentVersion\Notifications\Settings\io.github.sp3c_trum.Apollon') {
        $key = Get-Item "HKCU:\$k" -ErrorAction SilentlyContinue
        if ($key) { $r += $k; foreach ($v in $key.GetValueNames()) { $r += "$k|$v|$($key.GetValue($v))" } }
    }
    $r += "poświadczenie: $([InstWin]::HasCredential('apollon/acoustid-user'))"
    return @($r)
}
function Test-Same($A, $B) { return (@($A) -join "`n") -ceq (@($B) -join "`n") }

$left = @(Get-Traces | Where-Object { $_ -like '*proba*' })
if ($left) {
    if (-not $Clean) { throw "Ślady poprzedniej próby (użyj -Clean): $($left -join '; ')" }
    foreach ($p in @($roaming, $local, $startLink, $desktopLink, $uninstallKey, $aumidKey, $notifyKey, "$classes\Applications\$name.exe") + @($types | ForEach-Object { "$classes\$name.$_" })) {
        if (Test-Path $p) { Remove-Item $p -Recurse -Force }
    }
    foreach ($x in $types) { Remove-ItemProperty "$classes\.$x\OpenWithProgids" "$name.$x" -ErrorAction SilentlyContinue }
    if ([InstWin]::HasCredential($credential)) { [void](cmdkey "/delete:$credential") }
}

$tag = [guid]::NewGuid().ToString('N').Substring(0, 8)
$work = Join-Path ([IO.Path]::GetTempPath()) "apollon instalator próba $tag"
$app = Join-Path $work 'Zażółć apollon'
$bin = Join-Path $app 'bin'
$music = Join-Path $work 'muzyka'
[void](New-Item -ItemType Directory -Force $music)
Copy-Item $audio (Join-Path $music 'Żółty utwór.flac')
[IO.File]::WriteAllText((Join-Path $music 'Żółty utwór.lrc'), "[00:01.00]proba`n", $utf8)
$musicBefore = Get-Files $music
$realBefore = Get-Real
$tracesBefore = Get-Traces
$interBefore = Get-Inter
$extBefore = Get-ExtKeys
$defaultsBefore = Get-DefaultApps
$gui = $null
$fakeFont = 'Inter Próba (TrueType)'

function New-StartInfo([string]$Exe, [string]$Arguments) {
    $si = New-Object Diagnostics.ProcessStartInfo $Exe, $Arguments
    $si.WorkingDirectory = $work
    $si.UseShellExecute = $false
    $si.CreateNoWindow = $true
    $own = @{
        LANGUAGE = 'pl'
        APOLLON_DB = Join-Path $local 'library.db'
        APOLLON_CONFIG_DIR = $roaming
        APOLLON_LOG_DIR = Join-Path $local 'logs'
        APOLLON_LYRICS_DIR = Join-Path $local 'lyrics'
        APOLLON_TAGGER_DIR = Join-Path $local 'tagger'
        APOLLON_ACOUSTID_USER_ENTRY = $credential
        APOLLON_NOTIFICATIONS = 'off'
        APOLLON_TASKBAR = 'off'
        # Zamknięty port: próba nie wysyła niczego do sieci.
        APOLLON_LRCLIB_URL = 'http://127.0.0.1:9'
        APOLLON_ACOUSTID_URL = 'http://127.0.0.1:9'
        APOLLON_MUSICBRAINZ_URL = 'http://127.0.0.1:9'
        APOLLON_COVERART_URL = 'http://127.0.0.1:9'
    }
    foreach ($n in $own.Keys) { $si.EnvironmentVariables[$n] = $own[$n] }
    return $si
}
function Invoke-Ctl([string]$Arguments) {
    $si = New-StartInfo (Join-Path $bin 'apollonctl.exe') "--ipc-name $name $Arguments"
    $si.RedirectStandardOutput = $true
    $si.RedirectStandardError = $true
    $si.StandardOutputEncoding = $utf8
    $si.StandardErrorEncoding = $utf8
    $p = [Diagnostics.Process]::Start($si)
    $out = $p.StandardOutput.ReadToEndAsync()
    $err = $p.StandardError.ReadToEndAsync()
    if (-not $p.WaitForExit(20000)) { $p.Kill(); return @{ Code = -1; Out = ''; Err = 'przekroczony czas' } }
    return @{ Code = $p.ExitCode; Out = $out.Result.Trim(); Err = $err.Result.Trim() }
}
function Get-Daemon {
    Get-CimInstance Win32_Process -Filter "Name='apollond.exe'" |
        Where-Object { $_.ExecutablePath -and $_.ExecutablePath.StartsWith($bin, [StringComparison]::OrdinalIgnoreCase) }
}
$step = 0
function Install([string]$What, [string]$More = '') {
    $script:step++
    $log = Join-Path $work "$script:step-instalacja.log"
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $p = Start-Process $setup.FullName -PassThru -ArgumentList "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER /LANG=pl /DIR=`"$app`" /LOG=`"$log`" $More"
    if (-not $p.WaitForExit(120000)) { $p.Kill(); throw "instalacja nie skończyła się: $log" }
    Add-Result ($p.ExitCode -eq 0) $What ('kod {0}, {1:N1} s' -f $p.ExitCode, $clock.Elapsed.TotalSeconds)
    return
}
function Uninstall([string]$What, [string]$More = '') {
    $script:step++
    $log = Join-Path $work "$script:step-deinstalacja.log"
    $p = Start-Process (Join-Path $app 'unins000.exe') -PassThru -ArgumentList "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /LOG=`"$log`" $More"
    if (-not $p.WaitForExit(120000)) { throw "deinstalacja nie skończyła się: $log" }
    $done = Wait-Until { (Test-Path $log) -and -not (Test-Path $uninstallKey) -and (Select-String -LiteralPath $log -Pattern 'Log closed' -Quiet) } 30000
    Start-Sleep -Milliseconds 300
    Add-Result ($p.ExitCode -eq 0 -and $done) $What "kod $($p.ExitCode)"
    $rest = @(Get-ChildItem $app -Recurse -Force -ErrorAction SilentlyContinue)
    Add-Result (-not (Test-Path $app)) 'folder programu zniknął' (($rest | Select-Object -First 5 -ExpandProperty FullName) -join ', ')
    Add-Result (-not (Test-Path $startLink) -and -not (Test-Path $aumidKey)) 'skrót i AUMID zniknęły' ''
    $script:lastLog = $log
}
function Start-Gui {
    $script:gui = [Diagnostics.Process]::Start((New-StartInfo (Join-Path $bin 'apollon.exe') "--ipc-name $name --instance-name $name-okno"))
    $ok = Wait-Until { [InstWin]::HasWindow($script:gui.Id) }
    $status = Wait-Until { $s = Invoke-Ctl 'status'; if ($s.Code -eq 0) { $s } }
    Add-Result ($ok -and $status) 'okno i apollonctl status' (($status.Out -split "`n")[0])
}
function Test-GuiClosed([string]$When) {
    $closed = $script:gui.WaitForExit(1000)
    $code = if ($closed) { $script:gui.ExitCode } else { 'działa' }
    Add-Result ($closed -and $code -eq 0 -and -not (Get-Daemon)) "$When zamyka apollona i demona po dobroci" "kod $code"
}

try {
    Add-Note 'instalacja'
    Install 'cicha instalacja'
    $missing = @(Get-ChildItem $dist -Recurse -File | Where-Object {
            $other = Get-Item -LiteralPath ($app + $_.FullName.Substring($dist.Length)) -ErrorAction SilentlyContinue
            -not $other -or $other.Length -ne $_.Length })
    $extra = @(Get-ChildItem $app -Recurse -File).Count - @(Get-ChildItem $dist -Recurse -File).Count
    Add-Result ($missing.Count -eq 0 -and $extra -le 3) 'pliki jak w paczce' "brakuje $($missing.Count), dodatkowych $extra (deinstalator)"
    $entry = Get-ItemProperty $uninstallKey
    Add-Result ($entry.DisplayVersion -eq $version -and $entry.Publisher) 'wpis w Zainstalowanych aplikacjach' "$($entry.DisplayName) $($entry.DisplayVersion), $($entry.Publisher)"
    $item = (New-Object -ComObject Shell.Application).Namespace((Split-Path $startLink)).ParseName((Split-Path -Leaf $startLink))
    Add-Result ($item -and $item.ExtendedProperty('System.AppUserModel.ID') -eq $aumid) 'skrót w menu Start z AppUserModelID' ''
    Add-Result (-not (Test-Path $desktopLink)) 'bez skrótu na pulpicie' ''
    if ($interBefore) {
        Add-Result (Test-Same $interBefore (Get-Inter)) 'Inter już był: nietknięty' ''
    } else {
        $fonts = Get-Inter
        $there = @($fonts | Where-Object { Test-Path ((Get-ItemProperty $fontsKey).$_) })
        Add-Result ($fonts.Count -eq 3 -and $there.Count -eq 3) 'Inter dla użytkownika' ($fonts -join ', ')
    }

    # „Otwórz za pomocą”: Windows widzi apollona, a domyślna aplikacja jest ta sama.
    $exe = Join-Path $bin 'apollon.exe'
    foreach ($x in $types) {
        $ours = @([InstWin]::OpenWith(".$x") | Where-Object { $_ -like "*$exe" })
        Add-Result ($ours.Count -eq 1) "Otwórz za pomocą: .$x" ($ours -join ', ')
    }
    $command = (Get-ItemProperty "$classes\$name.flac\shell\open\command" -ErrorAction SilentlyContinue).'(default)'
    Add-Result ($command -ceq "`"$exe`" `"%1`"") 'polecenie z cudzysłowami' $command
    Add-Result (Test-Same $defaultsBefore (Get-DefaultApps)) 'domyślne aplikacje bez zmian' ((Get-DefaultApps) -join '; ')

    # Czy sam skrót wystarcza powiadomieniom, bez klucza AppUserModelId w HKCU?
    [void][Windows.UI.Notifications.ToastNotificationManager, Windows.UI.Notifications, ContentType = WindowsRuntime]
    [void][Windows.Data.Xml.Dom.XmlDocument, Windows.Data.Xml.Dom, ContentType = WindowsRuntime]
    function Test-Toast([string]$Id, [int]$TimeoutMs) {
        try {
            $xml = New-Object Windows.Data.Xml.Dom.XmlDocument
            $xml.LoadXml('<toast><visual><binding template="ToastGeneric"><text>apollon-proba</text></binding></visual></toast>')
            $toast = New-Object Windows.UI.Notifications.ToastNotification $xml
            $toast.SuppressPopup = $true
            $notifier = [Windows.UI.Notifications.ToastNotificationManager]::CreateToastNotifier($Id)
            $notifier.Show($toast)
            # Do historii trafia też toast nieznanej aplikacji; klucz ustawień powstaje tylko znanej.
            $n = Wait-Until { Test-Path (Join-Path (Split-Path $notifyKey) $Id) } $TimeoutMs
            [Windows.UI.Notifications.ToastNotificationManager]::History.Clear($Id)
            return [bool]$n
        } catch { return $false }
    }
    Remove-Item $notifyKey -ErrorAction SilentlyContinue
    # Menu Start zauważa nowy skrót po chwili.
    [void](Wait-Until { Get-StartApps | Where-Object { $_.AppID -eq $aumid } })
    $known = Test-Toast $aumid 5000
    $unknown = Test-Toast "$aumid.Nieznany" 1500
    Add-Result ($known -and -not $unknown -and -not (Test-Path $aumidKey)) 'powiadomienie działa z samym skrótem (bez klucza w HKCU)' ''

    Add-Note 'używanie i aktualizacja w miejscu przy działającym apollonie'
    Start-Gui
    [void](Invoke-Ctl 'volume 0')
    $added = Invoke-Ctl "library add `"$music`""
    $created = Invoke-Ctl 'playlist create "Zażółć próba"'
    $tracks = Wait-Until { $s = Invoke-Ctl 'search utwór'; if ($s.Out -match 'utwór') { $s } }
    Add-Result ($added.Code -eq 0 -and $created.Code -eq 0 -and $tracks) 'biblioteka i playlista' ''
    # Plik podany drugiej kopii, jak robi to Eksplorator; działająca ma go zagrać.
    $second = [Diagnostics.Process]::Start((New-StartInfo $exe "--ipc-name $name --instance-name $name-okno `"$(Join-Path $music 'Żółty utwór.flac')`""))
    $plays = Wait-Until { $s = Invoke-Ctl 'status'; if ($s.Out -match 'Żółty utwór' -and $s.Out -match 'pozycja:') { $s } } 10000
    Add-Result ($second.WaitForExit(10000) -and $second.ExitCode -eq 0 -and $plays) 'otwarcie pliku w działającym apollonie' ''
    [void](Invoke-Ctl 'stop')
    # DLL, której nowa paczka nie zna: aktualizacja ma ją usunąć, a obcego pliku nie ruszać.
    [IO.File]::WriteAllText((Join-Path $bin 'stara-proba.dll'), 'x')
    [IO.File]::WriteAllText((Join-Path $bin 'obca.dll'), 'x')
    [IO.File]::AppendAllText((Join-Path $app 'dlls.txt'), "stara-proba.dll`tproba`n..\obca.dll`tproba`n")
    Install 'aktualizacja' '/MERGETASKS="!openwith"'
    Test-GuiClosed 'aktualizacja'
    Add-Result (-not (Get-Associations)) 'odznaczone „Otwórz za pomocą” znika przy aktualizacji' ''
    Add-Result (-not (Test-Path (Join-Path $bin 'stara-proba.dll')) -and (Test-Path (Join-Path $bin 'obca.dll'))) 'stara DLL usunięta, obca została' ''
    Remove-Item (Join-Path $bin 'obca.dll')
    $list = Invoke-Ctl "--db `"$local\library.db`" playlist list"
    Add-Result ($list.Out -match 'Zażółć próba') 'dane po aktualizacji' ''

    Add-Note 'deinstalacja z zachowaniem danych'
    $dataBefore = @(Get-Files $roaming) + @(Get-Files $local)
    Uninstall 'cicha deinstalacja'
    Add-Result ($dataBefore.Count -gt 1 -and (Test-Same $dataBefore (@(Get-Files $roaming) + @(Get-Files $local)))) 'dane nietknięte' "$($dataBefore.Count) plików"
    Add-Result (Test-Same $interBefore (Get-Inter)) 'Inter jak przed instalacją' ((Get-Inter) -join ', ')

    Add-Note 'ponowna instalacja i deinstalacja z usunięciem danych'
    Install 'ponowna instalacja' '/MERGETASKS="openwith"'
    Add-Result (@(Get-Associations).Count -eq 9) 'skojarzenia znów założone' ''
    Start-Gui
    $list = Invoke-Ctl "--db `"$local\library.db`" playlist list"
    Add-Result ($list.Out -match 'Zażółć próba') 'dane są po ponownej instalacji' ''
    [void](cmdkey "/generic:$credential" /user:proba /pass:proba)
    foreach ($k in $aumidKey, $notifyKey) { if (-not (Test-Path $k)) { [void](New-Item $k -Force) } }
    [InstWin]::MakeJumpList($aumid, (Join-Path $bin 'apollon.exe'))
    $jump = @(Wait-Until { Get-Traces | Where-Object { $_ -like "$jumpDir*" } } 5000)
    $traces = Get-Traces
    Add-Result ([InstWin]::HasCredential($credential) -and $jump.Count -eq 1) 'ślady do usunięcia założone' "$($traces.Count)"
    Add-Note ("ślady przed: " + ($traces -join '; '))
    Uninstall 'deinstalacja z /DELETEDATA przy działającym apollonie' '/DELETEDATA'
    Test-GuiClosed 'deinstalacja'
    $after = Get-Traces
    Add-Result (Test-Same $tracesBefore $after) 'nic nie zostało (rejestr, dysk, poświadczenia, lista skoków)' (@($after | Where-Object { $tracesBefore -notcontains $_ }) -join '; ')
    Add-Note ("ślady po: " + $(if ($after) { $after -join '; ' } else { 'brak' }))

    if (-not $interBefore) {
        Add-Note 'Inter zainstalowany wcześniej przez kogoś innego'
        if (-not (Test-Path $fontsKey)) { [void](New-Item $fontsKey -Force) }
        Set-ItemProperty $fontsKey $fakeFont 'C:\nie-ma\Inter.ttf'
        Install 'instalacja'
        Add-Result (Test-Same @($fakeFont) (Get-Inter)) 'cudzy Inter: nic nie dodano' ((Get-Inter) -join ', ')
        Uninstall 'deinstalacja'
        Add-Result (Test-Same @($fakeFont) (Get-Inter)) 'cudzy Inter został' ''
    }
} catch {
    Add-Result $false 'skrypt' "$_ $($_.ScriptStackTrace)"
} finally {
    # Tylko to, co uruchomiła i założyła ta próba.
    if ($gui -and -not $gui.HasExited) { $gui.Kill(); [void]$gui.WaitForExit(5000) }
    Get-Daemon | ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    if ((Test-Path $fontsKey) -and (Get-Item $fontsKey).GetValueNames() -contains $fakeFont) { Remove-ItemProperty $fontsKey $fakeFont }
    if ([InstWin]::HasCredential($credential)) { [void](cmdkey "/delete:$credential") }
}

Add-Note 'reszta komputera'
Add-Result (Test-Same $musicBefore (Get-Files $music)) 'muzyka i .lrc nietknięte' ''
Add-Result (Test-Same $extBefore (Get-ExtKeys)) 'klucze .flac, .mp3, .m3u, .m3u8 jak przed próbą' ''
Add-Result (Test-Same $defaultsBefore (Get-DefaultApps)) 'domyślne aplikacje jak przed próbą' ''
Add-Result (Test-Same $realBefore (Get-Real)) 'prawdziwe dane apollona nietknięte' "$($realBefore.Count) pozycji"

$bad = @($results | Where-Object { -not $_.Ok })
$tests = @($results | Where-Object { $_.What -notlike '--- *' }).Count
$report = @("Instalator próbny: $($setup.FullName)", "Data: $(Get-Date -Format 'yyyy-MM-dd HH:mm')", '')
$report += $results | ForEach-Object { if ($_.What -like '--- *') { $_.What } else { '{0}  {1}  {2}' -f $(if ($_.Ok) { 'OK  ' } else { 'BŁĄD' }), $_.What, $_.Detail } }
$report += '', "Razem: $tests, błędów: $($bad.Count)"
$reportPath = Join-Path $distRoot 'test_installer.txt'
[IO.File]::WriteAllLines($reportPath, [string[]]$report, $utf8)
Write-Host "`nRazem: $tests, błędów: $($bad.Count). Raport: $reportPath"
if ($bad.Count -eq 0) {
    Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
    exit 0
}
Write-Host "Dzienniki instalatora zostają w: $work"
exit 1
