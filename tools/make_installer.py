"""Wydanie: build-dist -> make_dist.py -> dist/apollon-<wersja>-portable.zip i, przez ISCC,
dist/apollon-<wersja>-setup.exe.

    python tools/make_installer.py [--acoustid-keys <keys.ini>] [--package-only] [--test-variant]

Uruchamiać Pythonem z MSYS2 CLANG64 (jak make_dist.py). Obok każdego z nich powstaje
plik .sha256. Opis wydania: docs/RELEASE.md.
"""
import argparse
import hashlib
import os
import re
import subprocess
import sys
import winreg
import zipfile

from make_dist import ROOT, fail, introspect, mb

# Podpis cyfrowy (docs/RELEASE.md): wyłączony, bo nie ma certyfikatu. Po jego zdobyciu wpisz
# polecenie signtool; $f to plik, $q cudzysłów. ISCC podpisze nim instalator i deinstalator,
# a sign_programs() programy apollona w paczce. Przykład:
#   'signtool.exe sign /fd sha256 /tr http://timestamp.digicert.com /td sha256 /n $qNAZWA$q $f'
SIGN_COMMAND = None
OUT = os.path.join(ROOT, "dist")


def find_iscc():
    """ISCC z rejestru (najnowsza wersja), potem z Program Files."""
    found = []
    key = r"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall"
    for hive in (winreg.HKEY_LOCAL_MACHINE, winreg.HKEY_CURRENT_USER):
        for view in (winreg.KEY_WOW64_64KEY, winreg.KEY_WOW64_32KEY):
            for major in (7, 6):
                name = r"%s\Inno Setup %d_is1" % (key, major)
                try:
                    with winreg.OpenKey(hive, name, 0, winreg.KEY_READ | view) as k:
                        found.append((major, winreg.QueryValueEx(k, "InstallLocation")[0]))
                except OSError:
                    pass
    for var in ("ProgramFiles", "ProgramFiles(x86)", "LOCALAPPDATA"):
        base = os.environ.get(var)
        if base:
            base = os.path.join(base, "Programs") if var == "LOCALAPPDATA" else base
            found += [(major, os.path.join(base, "Inno Setup %d" % major)) for major in (7, 6)]
    for _, folder in sorted(found, key=lambda x: -x[0]):
        path = os.path.join(folder, "ISCC.exe")
        if os.path.exists(path):
            return path
    fail("nie ma Inno Setup (ISCC.exe): https://jrsoftware.org/isdl.php")


def sign_programs(dist):
    for name in ("apollon.exe", "apollond.exe", "apollonctl.exe"):
        path = os.path.join(dist, "bin", name)
        subprocess.run(SIGN_COMMAND.replace("$q", '"').replace("$f", '"%s"' % path), check=True)


PORTABLE_INI = """; apollon portable
; While this file is here, apollon keeps its library, settings, themes, lyrics and logs
; in the "data" folder next to it. Without it they go to the user's profile.
;
; Dopóki ten plik tu leży, apollon trzyma bibliotekę, ustawienia, motywy, teksty i dzienniki
; w folderze „data” obok niego. Bez niego trafiają do profilu użytkownika.
"""


def write_sha256(path):
    with open(path, "rb") as f:
        digest = hashlib.file_digest(f, "sha256").hexdigest()
    with open(path + ".sha256", "w", encoding="ascii", newline="\n") as f:
        f.write("%s *%s\n" % (digest, os.path.basename(path)))
    return digest


def make_portable(dist, version):
    """Ta sama paczka i portable.ini (common/paths.h); w środku jeden folder."""
    target = os.path.join(OUT, "apollon-%s-portable.zip" % version)
    top = "apollon-" + version
    count = 0
    with zipfile.ZipFile(target + ".part", "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for folder, dirs, names in os.walk(dist):
            dirs.sort()
            for name in sorted(names):
                path = os.path.join(folder, name)
                z.write(path, "%s/%s" % (top, os.path.relpath(path, dist).replace("\\", "/")))
                count += 1
        z.writestr(top + "/portable.ini",
                   PORTABLE_INI.replace("\n", "\r\n").encode("utf-8-sig"))
    os.replace(target + ".part", target)
    digest = write_sha256(target)
    print("\nWersja przenośna: %s\nRozmiar: %s, plików: %d i portable.ini\nSHA-256: %s"
          % (target, mb(os.path.getsize(target)), count, digest))


LICENSE_NOTE = """Kod apollona jest na licencji MIT (niżej). Instalator zawiera też biblioteki innych autorów,
w tym FFmpeg z częściami GPL, więc jako całość podlega GNU GPL w wersji 3. Teksty licencji
i adresy kodu źródłowego są po instalacji w folderze share\\licenses.

apollon's own code is under the MIT license (below). The installer also contains libraries by other
authors, including FFmpeg with GPL parts, so as a whole it is distributed under the GNU GPL, version 3.
The license texts and the source code addresses are in the share\\licenses folder after installation.

----------------------------------------------------------------------

"""


def write_generated(folder, version, dist, name, test):
    """Wersja, ścieżki i (dla próby) inne nazwy: installer/apollon.iss dołącza ten plik."""
    os.makedirs(folder, exist_ok=True)
    # Inno czyta tekst licencji jako UTF-8 na pewno tylko z BOM.
    license_file = os.path.join(folder, "LICENSE.txt")
    with open(os.path.join(ROOT, "LICENSE"), encoding="utf-8") as f:
        text = LICENSE_NOTE + f.read()
    with open(license_file, "w", encoding="utf-8-sig", newline="\r\n") as f:
        f.write(text)
    values = {
        "AppVersion": version,
        "Dist": dist,
        "LicenseFile": license_file,
        "OutputDir": folder if test else OUT,
        "OutputName": name,
        "Method": "lzma2/fast" if test else "lzma2/max",
    }
    if test:
        values.update({
            "TestVariant": "1",
            "AppGuid": "2BB9B9D9-BB74-4A3A-BD9D-9562F206181F",
            "AppTitle": "apollon-proba",
            "DataName": "apollon-proba",
            "AppModelId": "io.github.sp3c_trum.Apollon.Proba",
            "CredentialPrefix": "apollon-proba/",
            "CtlArgs": "--ipc-name apollon-proba",
            "ProgIdPrefix": "apollon-proba",
            "AppExeKey": "apollon-proba.exe",
        })
    path = os.path.join(folder, "version.iss")
    with open(path, "w", encoding="utf-8-sig", newline="\r\n") as f:
        f.write("; Plik z tools/make_installer.py, nie edytuj.\n")
        for key, value in values.items():
            if key in ("Dist", "LicenseFile", "OutputDir"):
                value = os.path.abspath(value).replace("/", "\\")
            f.write('#define %s "%s"\n' % (key, value))
    return path


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(description="Buduje dist/apollon-<wersja>-setup.exe i -portable.zip")
    parser.add_argument("--build", default=os.path.join(ROOT, "build-dist"))
    parser.add_argument("--acoustid-keys", metavar="PLIK",
                        help="keys.ini z kluczem aplikacji AcoustID (spoza repozytorium)")
    parser.add_argument("--skip-tests", action="store_true",
                        help="przekazywane do make_dist.py (nie do wydania)")
    parser.add_argument("--package-only", action="store_true",
                        help="weź gotową paczkę z dist, nie składaj jej od nowa")
    parser.add_argument("--test-variant", action="store_true",
                        help="instalator dla tools/test_installer.ps1: inne nazwy, szybka kompresja")
    args = parser.parse_args()
    build = os.path.abspath(args.build)
    iscc = find_iscc()

    if not args.package_only:
        if not os.path.exists(os.path.join(build, "build.ninja")):
            fail("brak %s: najpierw meson setup (docs/RELEASE.md)" % build)
        command = [sys.executable, os.path.join(ROOT, "tools", "make_dist.py"), "--build", build]
        if args.acoustid_keys:
            command += ["--acoustid-keys", args.acoustid_keys]
        if args.skip_tests:
            command.append("--skip-tests")
        if subprocess.run(command).returncode != 0:
            fail("make_dist.py nie zrobił paczki")
    version = introspect(sys.prefix, build, "--projectinfo")["version"]
    dist = os.path.join(OUT, "apollon-" + version)
    if not os.path.exists(os.path.join(dist, "dlls.txt")):
        fail("brak paczki: " + dist)
    if not os.path.exists(os.path.join(dist, "share", "apollon", "keys.ini")):
        print("OSTRZEŻENIE: paczka nie ma klucza AcoustID (rozpoznawanie tylko z nazw plików)")

    test = args.test_variant
    folder = os.path.join(OUT, "installer-test" if test else "installer")
    name = "apollon-%s-%s" % (version, "proba" if test else "setup")
    generated = write_generated(folder, version, dist, name, test)
    command = [iscc, "/DGenerated=" + generated]
    if SIGN_COMMAND and not test:
        sign_programs(dist)
        command += ["/DSign", "/Sapollon=" + SIGN_COMMAND]
    if not test:
        make_portable(dist, version)
    command.append(os.path.join(ROOT, "installer", "apollon.iss"))
    log = os.path.join(folder, "iscc.log")
    print("ISCC: " + iscc)
    with open(log, "w", encoding="utf-8") as f:
        code = subprocess.run(command, stdout=f, stderr=subprocess.STDOUT).returncode
    with open(log, encoding="utf-8", errors="replace") as f:
        lines = f.read().splitlines()
    for line in lines:
        if re.match(r"\s*(warning|error)\b", line, re.I):
            print(line)
    if code != 0:
        fail("ISCC: kod %d, dziennik %s\n%s" % (code, log, "\n".join(lines[-8:])))
    if subprocess.run([sys.executable, os.path.join(ROOT, "tools", "check_installer.py"),
                       "--dist", dist, "--log", log]).returncode != 0:
        fail("zawartość instalatora nie zgadza się z paczką")

    setup = os.path.join(folder if test else OUT, name + ".exe")
    digest = write_sha256(setup)
    print("\nInstalator: %s\nRozmiar: %s\nSHA-256: %s" % (setup, mb(os.path.getsize(setup)), digest))
    if not SIGN_COMMAND:
        print("Bez podpisu cyfrowego: SmartScreen pokaże ostrzeżenie (docs/RELEASE.md)")


if __name__ == "__main__":
    main()
