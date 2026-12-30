"""Paczka wydania: dist/apollon-<wersja>/ — folder, który działa bez MSYS2 (docs/RELEASE.md).

    python tools/make_dist.py [--acoustid-keys <keys.ini>] [--skip-tests]

Uruchamiać Pythonem z MSYS2 CLANG64 (tym samym, którego używa Meson), po zbudowaniu
build-dist. Pełny `meson test` na tym buildzie jest warunkiem paczki: skrypt przyjmuje
wynik świeższy od programów, a gdy go nie ma, uruchamia testy sam.
"""
import argparse
import glob
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROGRAMS = {
    "apollon.exe": "client-gtk",
    "apollond.exe": "daemon",
    "apollonctl.exe": "client-cli",
}
# GLib uruchamia przez nie programy potomne; szuka ich obok swojej DLL.
HELPERS = ["gspawn-win64-helper.exe", "gspawn-win64-helper-console.exe"]
PIXBUF = os.path.join("lib", "gdk-pixbuf-2.0", "2.10.0")
CATALOGS = ["gtk40.mo", "libadwaita.mo", "glib20.mo"]
# Pakiety, z których paczka bierze dane, a nie DLL.
DATA_PACKAGES = ["adwaita-icon-theme", "hicolor-icon-theme"]
# Pełne teksty wspólnych licencji: wiele pakietów MSYS2 podaje tylko identyfikator SPDX.
STANDARD_TEXTS = {
    "LGPL-2.1": "cairo/COPYING-LGPL-2.1",
    "MPL-1.1": "cairo/COPYING-MPL-1.1",
    "MPL-2.0": "srt/LICENSE",
    "GPL-2.0": "xz/COPYING.GPLv2",
    "GPL-3.0": "xz/COPYING.GPLv3",
    "LGPL-3.0": None,  # szukany po treści (find_lgpl3)
    "Apache-2.0": "openssl/LICENSE",
}
# Pakiety, w których MSYS2 podaje samo „GPL”, „LGPL”, „Apache” albo „custom”.
VAGUE_LICENSES = {
    "chromaprint": "LGPL-2.1",
    "lame": "LGPL-2.1",
    "libx264": "GPL-2.0",
    "opencore-amr": "Apache-2.0",
    "x265": "GPL-2.0",
    "xvidcore": "GPL-2.0",
}
# Źródła pakietów MSYS2 (PKGBUILD, łatki i archiwum autorów) w wersji z paczki: wymaga ich GPL i LGPL.
SOURCES = "https://repo.msys2.org/mingw/sources/%s-%s.src.tar.zst"
SOURCES_TEXT = """apollon: https://github.com/sp3c-trum/apollon (MIT)

The programs in this package are combined with FFmpeg built with GPL parts, so the package as a whole
is distributed under the GNU General Public License, version 3 (texts/GPL-3.0.txt). apollon's own code
stays under the MIT license (apollon/LICENSE).

Complete source code of apollon %(v)s, with the build and packaging scripts:
https://github.com/sp3c-trum/apollon/tree/v%(v)s

Source code of every library, in the exact version used here, with the build scripts and patches:
the last column of PACKAGES.txt. miniaudio and yyjson: subprojects/*.wrap in apollon's sources.
If a link stops working, please report it in the Issues of the repository above.
"""
warnings = []


def warn(text):
    warnings.append(text)
    print("OSTRZEŻENIE: " + text)


def fail(text):
    sys.exit("BŁĄD: " + text)


def run(args, **kw):
    return subprocess.run(args, check=True, text=True, encoding="utf-8", **kw)


def copy(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst)


def tree_size(path):
    files = [os.path.join(d, f) for d, _, names in os.walk(path) for f in names]
    return sum(os.path.getsize(f) for f in files), len(files)


def mb(size):
    return "%.1f MB" % (size / 1e6)


# --- build i testy -------------------------------------------------------------------


def meson(prefix, *args):
    return [os.path.join(prefix, "bin", "meson.exe"), *args]


def introspect(prefix, build, what):
    out = run(meson(prefix, "introspect", build, what), stdout=subprocess.PIPE).stdout
    return json.loads(out)


def check_options(prefix, build):
    opts = {o["name"]: o["value"] for o in introspect(prefix, build, "--buildoptions")}
    if opts["buildtype"] != "release" or opts["b_ndebug"] != "true":
        fail("%s nie jest buildem wydania (buildtype=release, b_ndebug=true)" % build)
    if opts.get("b_sanitize") not in ([], "none", ""):
        fail("%s ma sanitizery" % build)
    if not opts["werror"]:
        fail("%s jest skonfigurowany bez werror" % build)


def tests_problem(prefix, build):
    """None, gdy każdy test poza perf ma na tych programach wynik i ostatni nie jest błędem."""
    newest = max(os.path.getmtime(os.path.join(build, d, exe)) for exe, d in PROGRAMS.items())
    # Przebieg może być w częściach (meson test --logbase testlog-…): liczą się wszystkie świeże.
    logs = [p for p in glob.glob(os.path.join(build, "meson-logs", "testlog*.json"))
            if os.path.getmtime(p) > newest]
    if not logs:
        return "brak wyniku nowszego od programów"
    results, repeated = {}, set()
    for log in sorted(logs, key=os.path.getmtime):
        with open(log, encoding="utf-8") as f:
            for line in f:
                r = json.loads(line)
                name = r["name"].split(" / ")[-1].split(":")[-1]
                if results.get(name, "OK") not in ("OK", "SKIP") and r["result"] == "OK":
                    repeated.add(name)
                results[name] = r["result"]
    if repeated:
        warn("testy, które przeszły dopiero powtórzone: " + ", ".join(sorted(repeated)))
    bad = sorted(n for n, r in results.items() if r not in ("OK", "SKIP", "EXPECTEDFAIL"))
    if bad:
        return "nie przeszły: " + ", ".join(bad)
    wanted = {t["name"] for t in introspect(prefix, build, "--tests")
              if not any(s.split(":")[-1] == "perf" for s in t["suite"])}
    missing = sorted(wanted - set(results))
    if missing:
        return "nie uruchomiono: " + ", ".join(missing[:5]) + (" …" if len(missing) > 5 else "")
    skipped = sorted(n for n, r in results.items() if r == "SKIP")
    if skipped:
        warn("testy pominięte (SKIP): " + ", ".join(skipped))
    print("Testy: %d bez błędu" % (len(results) - len(skipped)))
    return None


# --- DLL -----------------------------------------------------------------------------


def imports(prefix, files):
    """{plik: [nazwy DLL]}, także ładowane z opóźnieniem."""
    out = run([os.path.join(prefix, "bin", "llvm-readobj.exe"), "--coff-imports", *files],
              stdout=subprocess.PIPE).stdout
    found, current = {}, None
    for line in out.splitlines():
        if line.startswith("File: "):
            current = found.setdefault(line[6:].strip(), [])
        else:
            m = re.match(r"\s+Name: (\S+)", line)
            if m:
                current.append(m[1])
    return found


def dll_closure(prefix, roots):
    """{nazwa: kto pierwszy jej potrzebuje}; kończy błędem, gdy DLL nie ma nigdzie."""
    bindir = os.path.join(prefix, "bin")
    have = {f.lower(): f for f in os.listdir(bindir)}
    system = os.path.join(os.environ["SystemRoot"], "System32")
    needed, todo = {}, list(roots)
    while todo:
        nxt = []
        for user, names in imports(prefix, todo).items():
            for name in names:
                real = have.get(name.lower())
                if real is not None:
                    if real not in needed:
                        needed[real] = os.path.basename(user)
                        nxt.append(os.path.join(bindir, real))
                elif not name.lower().startswith(("api-ms-win-", "ext-ms-win-")) and \
                        not os.path.exists(os.path.join(system, name)):
                    fail("%s potrzebuje %s, a nie ma jej ani w MSYS2, ani w Windows"
                         % (user, name))
        todo = nxt
    return needed


def previous_dlls(target):
    """dlls.txt poprzedniej paczki: tej samej wersji, a bez niej najnowszej innej."""
    lists = [os.path.join(target, "dlls.txt")]
    if not os.path.exists(lists[0]):
        others = glob.glob(os.path.join(os.path.dirname(target), "apollon-*", "dlls.txt"))
        lists = sorted(others, key=os.path.getmtime)[-1:]
    if not lists:
        return None
    with open(lists[0], encoding="utf-8") as f:
        return {line.split("\t")[0].strip() for line in f if line.strip()}


# --- pakiety MSYS2 i licencje --------------------------------------------------------


class Packages:
    """Spis pacmana: który pakiet ma plik, jaką podaje licencję i gdzie leży jej tekst."""

    def __init__(self, prefix):
        self.prefix = prefix
        self.db = os.path.join(os.path.dirname(prefix), "var", "lib", "pacman", "local")
        self.top = os.path.basename(prefix) + "/"
        self.files, self.owner, self.by_name = {}, {}, {}
        for d in os.listdir(self.db):
            path = os.path.join(self.db, d, "files")
            if not os.path.exists(path):
                continue
            with open(path, encoding="utf-8") as f:
                files = [ln.strip()[len(self.top):] for ln in f if ln.startswith(self.top)]
            self.files[d] = files
            self.by_name[self.name(d)] = d
            for name in files:
                if name.startswith("bin/"):
                    self.owner[name[4:].lower()] = d

    @staticmethod
    def name(d):
        return re.sub(r"^mingw-w64-clang-x86_64-", "", d).rsplit("-", 2)[0]

    def field(self, d, field):
        with open(os.path.join(self.db, d, "desc"), encoding="utf-8") as f:
            m = re.search(r"%" + field + r"%\n(.*?)(?:\n\n|\Z)", f.read(), re.S)
        return m[1].strip().split("\n") if m else []

    def license_files(self, d):
        pattern = re.compile(r"share/(licenses|doc)/.*(LICEN|COPY|NOTICE|FTL)[^/]*$", re.I)
        return [f for f in self.files[d] if pattern.match(f)
                or (f.startswith("share/licenses/") and not f.endswith("/"))]


def find_lgpl3(licenses):
    for path in sorted(glob.glob(os.path.join(licenses, "**", "*"), recursive=True)):
        if os.path.isfile(path):
            with open(path, encoding="utf-8", errors="replace") as f:
                head = f.read(400)
            if "GNU LESSER GENERAL PUBLIC LICENSE" in head and "Version 3, 29 June 2007" in head:
                return path
    return None


def collect_licenses(prefix, packages, used, out, app_version):
    base = os.path.join(prefix, "share", "licenses")
    for name, rel in STANDARD_TEXTS.items():
        src = os.path.join(base, rel) if rel else find_lgpl3(base)
        if src is None or not os.path.exists(src):
            warn("brak pełnego tekstu licencji " + name)
        else:
            copy(src, os.path.join(out, "texts", name + ".txt"))
    for name in ("THIRD_PARTY.md", "THIRD_PARTY.pl.md"):
        copy(os.path.join(ROOT, "docs", name), os.path.join(out, name))
    copy(os.path.join(ROOT, "LICENSE"), os.path.join(out, "apollon", "LICENSE"))
    copy(os.path.join(ROOT, "third_party", "inter", "OFL.txt"),
         os.path.join(out, "inter", "OFL.txt"))
    for wrap in ("miniaudio", "yyjson"):
        for src in glob.glob(os.path.join(ROOT, "subprojects", wrap + "-*", "LICENSE")):
            copy(src, os.path.join(out, wrap, "LICENSE"))
    lines, lacking = [], []
    for d in sorted(used):
        name = packages.name(d)
        spdx = [s.replace("spdx:", "") for s in packages.field(d, "LICENSE")]
        if name in VAGUE_LICENSES:
            spdx.append(VAGUE_LICENSES[name])
        files = packages.license_files(d)
        for f in files:
            src = os.path.join(prefix, f)
            if os.path.isfile(src):
                copy(src, os.path.join(out, name, os.path.basename(f)))
        # Kilka pakietów MSYS2 nie ma tekstu swojej licencji: leży w repozytorium.
        for src in sorted(glob.glob(os.path.join(ROOT, "third_party", "licenses", name, "*"))):
            if not files:
                copy(src, os.path.join(out, name, os.path.basename(src)))
        text = name + "/"
        if not files and not os.path.isdir(os.path.join(out, name)):
            covered = [t for t in STANDARD_TEXTS if any(t in s for s in spdx)]
            text = ", ".join("texts/%s.txt" % t for t in covered)
            if not covered:
                text = "BRAK TEKSTU W PAKIECIE"
                lacking.append(name)
        version = packages.field(d, "VERSION")[0]
        lines.append("\t".join([name, version, " + ".join(spdx), text,
                                (packages.field(d, "URL") or [""])[0],
                                SOURCES % (packages.field(d, "BASE")[0], version)]))
    with open(os.path.join(out, "PACKAGES.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("pakiet MSYS2\twersja\tlicencja\ttekst\tstrona\tźródła\n" + "\n".join(lines) + "\n")
    if lacking:
        fail("pakiety bez tekstu licencji (dodaj go do third_party/licenses/<pakiet>): "
             + ", ".join(lacking))
    with open(os.path.join(out, "SOURCES.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write(SOURCES_TEXT % {"v": app_version})


# --- zasoby --------------------------------------------------------------------------


def clean_env(bindir):
    """Środowisko jak u użytkownika: tylko Windows i katalog bin paczki."""
    root = os.environ["SystemRoot"]
    keep = ("SystemRoot", "SystemDrive", "TEMP", "TMP", "USERPROFILE", "APPDATA", "LOCALAPPDATA")
    env = {k: os.environ[k] for k in keep if k in os.environ}
    env["PATH"] = os.pathsep.join([bindir, os.path.join(root, "System32"), root])
    return env


def make_loaders_cache(prefix, out):
    """Generuje spis programem położonym w paczce: ścieżki wychodzą względem jej katalogu."""
    bindir = os.path.join(out, "bin")
    tool = os.path.join(bindir, "gdk-pixbuf-query-loaders.exe")
    copy(os.path.join(prefix, "bin", "gdk-pixbuf-query-loaders.exe"), tool)
    try:
        text = run([tool], stdout=subprocess.PIPE, env=clean_env(bindir)).stdout
    finally:
        os.remove(tool)
    # Komentarz „LoaderDir” zdradza katalog komputera, na którym powstała paczka.
    # Wpis kończy pusta linia: bez niej GdkPixbuf po cichu gubi ostatni loader (SVG).
    text = "\n".join(ln for ln in text.splitlines() if not ln.startswith("#")).strip() + "\n\n"
    paths = re.findall(r'^"([^"]+\.dll)"$', text, re.M)
    loaders = os.listdir(os.path.join(out, PIXBUF, "loaders"))
    if len(paths) != len(loaders):
        fail("loaders.cache zna %d z %d loaderów" % (len(paths), len(loaders)))
    if any(re.match(r"[A-Za-z]:|[\\/]", p) for p in paths):
        fail("loaders.cache ma ścieżki bezwzględne: " + paths[0])
    if '"svg"' not in text:
        fail("loaders.cache nie zna SVG")
    with open(os.path.join(out, PIXBUF, "loaders.cache"), "w", encoding="utf-8",
              newline="\n") as f:
        f.write(text)


def make_schemas(prefix, out):
    src = os.path.join(prefix, "share", "glib-2.0", "schemas")
    dst = os.path.join(out, "share", "glib-2.0", "schemas")
    os.makedirs(dst)
    with tempfile.TemporaryDirectory() as tmp:
        names = [os.path.basename(p) for p in glob.glob(os.path.join(src, "org.gtk.gtk4.*.xml"))]
        if "org.gtk.gtk4.Settings.FileChooser.gschema.xml" not in names:
            fail("brak schematu FileChooser GTK 4")
        for name in names:
            copy(os.path.join(src, name), os.path.join(tmp, name))
        run([os.path.join(prefix, "bin", "glib-compile-schemas.exe"), "--strict",
             "--targetdir=" + dst, tmp])


def used_icons():
    """Nazwy ikon symbolicznych w kodzie GUI (bez naszych, które są w GResource)."""
    names = set()
    for d in ("client-gtk", "platform"):
        for path in glob.glob(os.path.join(ROOT, d, "**", "*"), recursive=True):
            if path.endswith((".c", ".h", ".ui", ".css")):
                with open(path, encoding="utf-8") as f:
                    names |= set(re.findall(r"[a-z0-9]+(?:-[a-z0-9]+)*-symbolic\b", f.read()))
    return {n for n in names if not n.startswith("apollon-")}


def copy_icons(prefix, out):
    src = os.path.join(prefix, "share", "icons")
    dst = os.path.join(out, "share", "icons")
    adwaita = os.path.join(dst, "Adwaita")
    shutil.copytree(os.path.join(src, "Adwaita", "symbolic"), os.path.join(adwaita, "symbolic"))
    copy(os.path.join(src, "Adwaita", "index.theme"), os.path.join(adwaita, "index.theme"))
    copy(os.path.join(src, "hicolor", "index.theme"), os.path.join(dst, "hicolor", "index.theme"))
    have = {os.path.splitext(f)[0] for _, _, names in os.walk(adwaita) for f in names}
    # Reszta może siedzieć w zasobach samego GTK: sprawdza to tools/check_dist.ps1.
    missing = sorted(used_icons() - have)
    if missing:
        print("Ikony spoza Adwaity (GTK musi je mieć w zasobach): " + ", ".join(missing))
    run([os.path.join(prefix, "bin", "gtk4-update-icon-cache.exe"), "-q", "-f", "-t", adwaita])
    full, trimmed = tree_size(os.path.join(src, "Adwaita")), tree_size(adwaita)
    print("Adwaita: pełna %s (%d plików), w paczce %s (%d plików)"
          % (mb(full[0]), full[1], mb(trimmed[0]), trimmed[1]))


def copy_key(source, out):
    if source is None:
        warn("paczka bez klucza AcoustID (--acoustid-keys): rozpoznawanie tylko z nazw plików")
        return
    if os.path.commonpath([ROOT, os.path.abspath(source)]) == ROOT:
        fail("keys.ini nie może leżeć w repozytorium")
    with open(source, encoding="utf-8") as f:
        key = re.search(r"^\s*app_key\s*=\s*([A-Za-z0-9_-]{1,128})\s*$", f.read(), re.M)
    if key is None:
        fail("w podanym keys.ini nie ma poprawnego app_key")
    # Tylko klucz aplikacji: reszta pliku użytkownika nie ma czego szukać w paczce.
    path = os.path.join(out, "share", "apollon", "keys.ini")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("[acoustid]\napp_key=%s\n" % key[1])


# --- całość --------------------------------------------------------------------------


def assemble(prefix, build, out, key_source, version):
    bindir = os.path.join(out, "bin")
    for exe, d in PROGRAMS.items():
        copy(os.path.join(build, d, exe), os.path.join(bindir, exe))
        run([os.path.join(prefix, "bin", "llvm-strip.exe"), "--strip-all",
             os.path.join(bindir, exe)])
    copy(os.path.join(build, "client-gtk", "apollon.ico"), os.path.join(bindir, "apollon.ico"))
    for exe in HELPERS:
        copy(os.path.join(prefix, "bin", exe), os.path.join(bindir, exe))
    loaders = glob.glob(os.path.join(prefix, PIXBUF, "loaders", "*.dll"))
    for path in loaders:
        copy(path, os.path.join(out, PIXBUF, "loaders", os.path.basename(path)))

    roots = [os.path.join(bindir, f) for f in [*PROGRAMS, *HELPERS]] + loaders
    dlls = dll_closure(prefix, roots)
    for name in dlls:
        copy(os.path.join(prefix, "bin", name), os.path.join(bindir, name))

    make_loaders_cache(prefix, out)
    make_schemas(prefix, out)
    copy_icons(prefix, out)
    for lang in sorted(os.listdir(os.path.join(build, "po"))):
        mo = os.path.join(build, "po", lang, "LC_MESSAGES", "apollon.mo")
        if os.path.exists(mo):
            copy(mo, os.path.join(out, "share", "locale", lang, "LC_MESSAGES", "apollon.mo"))
    for name in CATALOGS:  # angielski jest wbudowany w biblioteki
        rel = os.path.join("share", "locale", "pl", "LC_MESSAGES", name)
        copy(os.path.join(prefix, rel), os.path.join(out, rel))
    if any(n.lower().startswith("libfontconfig") for n in dlls):
        shutil.copytree(os.path.join(prefix, "etc", "fonts"), os.path.join(out, "etc", "fonts"))
    for path in glob.glob(os.path.join(ROOT, "third_party", "inter", "*")):
        copy(path, os.path.join(out, "share", "apollon", "fonts", os.path.basename(path)))
    copy_key(key_source, out)

    packages = Packages(prefix)
    owners = {name: packages.owner.get(name.lower()) for name in dlls}
    orphans = sorted(n for n, d in owners.items() if d is None)
    if orphans:
        fail("DLL spoza pakietów MSYS2: " + ", ".join(orphans))
    used = set(owners.values()) | {packages.by_name[n] for n in DATA_PACKAGES}
    collect_licenses(prefix, packages, used, os.path.join(out, "share", "licenses"), version)
    with open(os.path.join(out, "dlls.txt"), "w", encoding="utf-8", newline="\n") as f:
        for name in sorted(dlls, key=str.lower):
            f.write("%s\t%s\n" % (name, packages.name(owners[name])))
    return dlls


def compare_dlls(before, dlls):
    if before is None:
        print("Lista DLL: pierwsza paczka, nie ma z czym porównać")
        return
    for name in sorted(set(dlls) - before):
        warn("nowa zależność: %s (potrzebuje jej %s)" % (name, dlls[name]))
    gone = sorted(before - set(dlls))
    if gone:
        print("DLL już niepotrzebne: " + ", ".join(gone))
    if set(dlls) == before:
        print("Lista DLL: bez zmian")


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(description="Składa dist/apollon-<wersja>/")
    parser.add_argument("--build", default=os.path.join(ROOT, "build-dist"))
    parser.add_argument("--prefix", default=sys.prefix, help="prefiks MSYS2 CLANG64")
    parser.add_argument("--acoustid-keys", metavar="PLIK",
                        help="keys.ini z kluczem aplikacji AcoustID (spoza repozytorium)")
    parser.add_argument("--skip-tests", action="store_true",
                        help="nie sprawdzaj testów (tylko próby skryptu, nie wydanie)")
    args = parser.parse_args()
    prefix, build = os.path.abspath(args.prefix), os.path.abspath(args.build)
    if not os.path.exists(os.path.join(prefix, "bin", "libgtk-4-1.dll")):
        fail("%s to nie prefiks MSYS2 CLANG64 z GTK 4 (uruchom Pythonem z clang64)" % prefix)

    check_options(prefix, build)
    run(meson(prefix, "compile", "-C", build), stdout=subprocess.DEVNULL)
    if args.skip_tests:
        warn("testów nie sprawdzono (--skip-tests): to nie jest paczka do wydania")
    else:
        problem = tests_problem(prefix, build)
        if problem is not None:
            print("Testy: %s — uruchamiam meson test" % problem)
            subprocess.run(meson(prefix, "test", "-C", build, "--print-errorlogs"))
            problem = tests_problem(prefix, build)
            if problem is not None:
                fail("testy: " + problem)

    version = introspect(prefix, build, "--projectinfo")["version"]
    target = os.path.join(ROOT, "dist", "apollon-" + version)
    if os.path.exists(target) and not os.path.exists(os.path.join(target, "dlls.txt")):
        fail("%s istnieje i nie wygląda na paczkę: nie usuwam" % target)
    before = previous_dlls(target)
    # Składanie obok: nieudana próba nie psuje poprzedniej paczki.
    part = target + ".part"
    shutil.rmtree(part, ignore_errors=True)
    dlls = assemble(prefix, build, part, args.acoustid_keys, version)
    if os.path.exists(target):
        old = target + ".old"
        shutil.rmtree(old, ignore_errors=True)
        try:
            os.rename(target, old)
        except OSError as e:
            fail("nie da się podmienić paczki (działa z niej apollon?): %s" % e)
        shutil.rmtree(old)
    os.rename(part, target)

    compare_dlls(before, dlls)
    size, count = tree_size(target)
    print("\nPaczka: %s\nRozmiar: %s, plików: %d, DLL: %d" % (target, mb(size), count, len(dlls)))
    print("Największe DLL:")
    sizes = {n: os.path.getsize(os.path.join(target, "bin", n)) for n in dlls}
    for name in sorted(sizes, key=sizes.get, reverse=True)[:10]:
        print("  %8s  %s (potrzebuje jej %s)" % (mb(sizes[name]), name, dlls[name]))
    if warnings:
        print("\nOstrzeżenia (%d):" % len(warnings))
        for text in warnings:
            print("  - " + text)


if __name__ == "__main__":
    main()
