"""Sprawdza installer/apollon.iss: wszystko z paczki jest w [Files] i nic spoza niej.

    python tools/check_installer.py [--dist <paczka>] [--log <wynik ISCC>]

Bez --dist (tak idzie w meson test) sprawdza sam skrypt: źródła plików i nazwy zgodne
z kodem programu. Z --dist rozwija wzorce z [Files], a z --log porównuje paczkę z listą
plików, które ISCC naprawdę spakował.
"""
import argparse
import fnmatch
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PREFIX = "{#Dist}\\"
GUID = "A00A102D-295F-4BF4-BD0B-9D8F76021ECE"  # nie zmieniaj: po AppId Windows poznaje aktualizację
errors = []


def read(*parts):
    with open(os.path.join(ROOT, *parts), encoding="utf-8-sig") as f:
        return f.read()


def section(text, name):
    m = re.search(r"^\[%s\]\s*$(.*?)(?=^\[[A-Za-z]+\]\s*$|\Z)" % name, text, re.S | re.M)
    return [l for l in m.group(1).splitlines() if l.strip() and not l.startswith(";")] if m else []


def entry(line):
    return dict(re.findall(r'(\w+):\s*("(?:[^"]|"")*"|[^;]+)', line))


def sources(text):
    out = []
    for line in section(text, "Files"):
        e = {k: v.strip().strip('"') for k, v in entry(line).items()}
        src = e.get("Source", "")
        if not src.startswith(PREFIX) or ".." in src:
            errors.append("[Files] sięga poza paczkę: " + line)
        if "Excludes" in e:
            errors.append("[Files] pomija część paczki: " + line)
        if "external" in e.get("Flags", ""):
            errors.append("[Files] bierze plik spoza instalatora: " + line)
        out.append((src[len(PREFIX):], "recursesubdirs" in e.get("Flags", "")))
    return out


def check_names(text):
    if '#define AppGuid "%s"' % GUID not in text or "AppId={{{#AppGuid}}" not in text:
        errors.append("AppId zmieniony: aktualizacja nie znajdzie poprzedniej wersji")
    app_id = re.search(r'#define APOLLON_APP_ID "([^"]+)"', read("client-gtk", "app.h")).group(1)
    if '#define AppModelId "%s"' % app_id not in text:
        errors.append("AppModelId inny niż APOLLON_APP_ID (%s)" % app_id)
    # Każdy wpis Menedżera poświadczeń z kodu musi umieć usunąć deinstalator.
    names = set()
    for folder in ("common", "daemon", "platform", "client-gtk", "client-cli"):
        for base, _, files in os.walk(os.path.join(ROOT, folder)):
            for name in files:
                if name.endswith((".c", ".h")):
                    code = read(os.path.relpath(os.path.join(base, name), ROOT))
                    names.update(re.findall(r'^#define \w+ "apollon/([a-z0-9-]+)"', code, re.M))
    if not names:
        errors.append("nie znaleziono w kodzie nazw wpisów Menedżera poświadczeń")
    for name in sorted(names):
        if "CredDelete('{#CredentialPrefix}%s'" % name not in text:
            errors.append("deinstalator nie usuwa wpisu apollon/" + name)
    # Rozszerzenia: to samo w rejestracji i w usuwaniu, a każde apollon umie otworzyć.
    added = re.findall(r'^#emit Association\("(\w+)"', text, re.M)
    removed = re.findall(r"^  RemoveAssociation\('(\w+)'\)", text, re.M)
    if not added or added != removed:
        errors.append("skojarzenia dodane %s, usuwane %s" % (added, removed))
    known = read("client-gtk", "open_files.c") + read("client-gtk", "playlist_io.c")
    for ext in added:
        if '".%s"' % ext not in known:
            errors.append("skojarzenie z .%s, którego program nie otwiera" % ext)
    if "UserChoice" in text:
        errors.append("instalator nie może ruszać domyślnej aplikacji")
    icons = section(text, "Icons")
    if len(icons) != 2 or any('AppUserModelID: "{#AppModelId}"' not in l for l in icons):
        errors.append("[Icons]: skrót bez AppUserModelID")


def tree(dist):
    return {os.path.relpath(os.path.join(d, f), dist).replace("/", "\\")
            for d, _, files in os.walk(dist) for f in files}


def check_dist(dist, wanted):
    files, covered = tree(dist), set()
    for pattern, deep in wanted:
        folder, _, mask = pattern.rpartition("\\")
        hit = {f for f in files
               if fnmatch.fnmatch(os.path.basename(f.replace("\\", "/")).lower(), mask.lower())
               and (f.rpartition("\\")[0].lower() == folder.lower() or
                    (deep and (folder == "" or f.lower().startswith(folder.lower() + "\\"))))}
        if not hit:
            errors.append("[Files]: wzorzec bez plików w paczce: " + pattern)
        covered |= hit
    for f in sorted(files - covered):
        errors.append("brak w [Files]: " + f)
    return files


def check_log(dist, files, log):
    with open(log, encoding="utf-8", errors="replace") as f:
        packed = re.findall(r"^\s*Compressing: (.+?)(?:\s{3}\(.*\))?\s*$", f.read(), re.M)
    root = os.path.abspath(dist).replace("/", "\\").rstrip("\\")
    got = set()
    for path in packed:
        path = path.replace("\\\\?\\", "")
        if path.lower().startswith(root.lower() + "\\"):
            got.add(path[len(root) + 1:])
        elif not re.search(r"\\Inno Setup \d+\\", path):  # części samego Inno Setup
            errors.append("w instalatorze plik spoza paczki: " + path)
    for f in sorted(files - got):
        errors.append("ISCC nie spakował: " + f)
    return len(got)


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(description="Sprawdza installer/apollon.iss")
    parser.add_argument("--dist")
    parser.add_argument("--log")
    args = parser.parse_args()
    text = read("installer", "apollon.iss")
    wanted = sources(text)
    check_names(text)
    if args.dist:
        files = check_dist(args.dist, wanted)
        print("Plików w paczce: %d" % len(files))
        if args.log:
            print("Spakowanych przez ISCC: %d" % check_log(args.dist, files, args.log))
    for e in errors:
        print("BŁĄD: " + e)
    print("installer/apollon.iss: " + ("%d błędów" % len(errors) if errors else "OK"))
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
