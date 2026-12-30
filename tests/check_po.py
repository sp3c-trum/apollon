"""Napisy interfejsu (M12.8): czy każdy ma tłumaczenie w każdym języku.

  check_po.py <katalog źródeł> [--write-pl]

Sprawdza:
 - świeży xgettext z POTFILES.in: te same napisy co po/apollon.pot, pl.po i en.po;
 - msgfmt --statistics: bez nieprzetłumaczonych i niepewnych (fuzzy), zgodne %s i %d;
 - POTFILES.in wymienia każdy plik z _(), ngettext(), N_(), C_() i translatable="yes";
 - polskie litery w napisach poza gettextem (GUI i apollonctl), oprócz dziennika;
 - polskie teksty bez zmian względem tests/strings/pl_catalog.json. Nowe napisy wolno
   dodawać bez wpisu; świadoma zmiana albo usunięcie starego: --write-pl.
"""

import json
import pathlib
import re
import subprocess
import sys
import tempfile

STRING = r'"(?:[^"\\\n]|\\.)*"'
CALL = re.compile(r"(?<![A-Za-z0-9_])(?:_|N_|C_|NC_|ngettext|g_dngettext|g_dpgettext2)\(")
# Napisy dla dziennika, wiersza startowego i czytania plików: po polsku, nie do tłumaczenia.
LOG = re.compile(
    r"(?<![A-Za-z0-9_])(?:g_warning|g_critical|g_message|g_debug|g_printerr|g_print|"
    r"startup_trace_mark|frame_monitor_log|g_warn_if_reached)\("
)
POLISH = re.compile("[ąćęłńóśźżĄĆĘŁŃÓŚŹŻ]")
# Polskie litery, które nie są napisem interfejsu: plik → fragmenty.
ALLOWED = {
    "client-gtk/about.c": ["Mikołaj Koper"],
    "client-gtk/theme_manager.c": ["/* tokeny: początek"],
    "client-gtk/frame_monitor.c": ["klatk"],
    "client-gtk/settings_dialog.c": [],
    "client-cli/main.c": ["bieżący"],
}


def catalog(path):
    """{klucz: [msgstr, …]} bez nagłówka i wpisów #~; klucz = kontekst + \\x04 + msgid."""
    out = {}
    text = pathlib.Path(path).read_text(encoding="utf-8")
    for block in text.split("\n\n"):
        lines = [l for l in block.split("\n") if not l.startswith("#")]
        fields = re.findall(
            r'^(msgctxt|msgid_plural|msgid|msgstr(?:\[\d\])?) ((?:".*"\n?)+)', "\n".join(lines), re.M
        )
        f = {k: json.loads('"' + "".join(re.findall(r'"(.*)"', v)) + '"') for k, v in fields}
        if not f.get("msgid"):
            continue
        key = (f["msgctxt"] + "\x04" if "msgctxt" in f else "") + f["msgid"]
        out[key] = [v for k, v in f.items() if k.startswith("msgstr")]
    return out


def outside_calls(source):
    """Napisy z polskimi literami spoza wywołań gettextu i dziennika: (linia, napis)."""
    code = re.sub(
        r"/\*.*?\*/|//[^\n]*|" + STRING,
        lambda m: m[0] if m[0].startswith('"') else re.sub(r"[^\n]", " ", m[0]),
        source,
        flags=re.S,
    )
    skip = []
    for m in list(CALL.finditer(code)) + list(LOG.finditer(code)):
        depth, i = 1, m.end()
        while depth and i < len(code):
            if code[i] == '"':
                i = re.compile(STRING).match(code, i).end()
                continue
            depth += {"(": 1, ")": -1}.get(code[i], 0)
            i += 1
        skip.append((m.start(), i))
    for m in re.finditer(STRING, code):
        if POLISH.search(m[0]) and not any(a <= m.start() < b for a, b in skip):
            yield code.count("\n", 0, m.start()) + 1, m[0]


def main():
    root = pathlib.Path(sys.argv[1])
    write = "--write-pl" in sys.argv
    errors = []
    files = [
        l.strip()
        for l in (root / "po/POTFILES.in").read_text(encoding="utf-8").split("\n")
        if l.strip() and not l.startswith("#")
    ]
    for name in files:
        if files.count(name) > 1 or not (root / name).is_file():
            errors.append(f"POTFILES.in: {name} powtórzony albo nie istnieje")

    for folder in ("client-gtk", "client-cli", "common", "platform"):
        for path in sorted((root / folder).rglob("*")):
            name = path.relative_to(root).as_posix()
            if path.suffix not in (".c", ".h", ".ui"):
                continue
            text = path.read_text(encoding="utf-8")
            if path.suffix == ".ui":
                used = 'translatable="yes"' in text
            else:
                bare = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
                used = any(re.match(r"\s*" + STRING, bare[m.end():]) for m in CALL.finditer(bare))
            if used and name not in files:
                errors.append(f"{name}: ma napisy, a nie ma go w po/POTFILES.in")
            if path.suffix != ".ui" and folder.startswith("client"):
                for line, literal in outside_calls(text):
                    if not any(a in literal for a in ALLOWED.get(name, [])):
                        errors.append(f"{name}:{line}: polski napis poza _(): {literal[:70]}")

    with tempfile.TemporaryDirectory() as tmp:
        fresh = pathlib.Path(tmp) / "fresh.pot"
        subprocess.run(
            ["xgettext", "--from-code=UTF-8", "--keyword=_", "--keyword=N_", "--keyword=C_:1c,2",
             "--keyword=NC_:1c,2", "--keyword=ngettext:1,2", "--files-from=po/POTFILES.in",
             "-o", str(fresh)],
            cwd=root, check=True, stderr=subprocess.DEVNULL,
        )
        wanted = set(catalog(fresh))
    for line in (root / "docs/THIRD_PARTY.pl.md").read_text(encoding="utf-8").split("\n"):
        cells = [x.strip() for x in line.split("|")]
        if len(cells) == 7 and re.search("autorzy|publiczna", cells[2], re.I):
            if cells[2] not in wanted:
                errors.append(f"THIRD_PARTY.pl.md: {cells[2]!r} nie ma w about.c (copyright_texts)")
    languages = (root / "po/LINGUAS").read_text(encoding="utf-8").split()
    for name in ["apollon.pot"] + [l + ".po" for l in languages]:
        have = set(catalog(root / "po" / name))
        for key in sorted(wanted - have):
            errors.append(f"po/{name}: brak napisu {key[:70]!r} (meson compile apollon-update-po)")
        for key in sorted(have - wanted):
            errors.append(f"po/{name}: napisu już nie ma w kodzie: {key[:70]!r}")
    for language in languages:
        run = subprocess.run(
            ["msgfmt", "--check", "--statistics", "-o", "-", f"po/{language}.po"],
            cwd=root, capture_output=True, env={**__import__("os").environ, "LC_ALL": "C"},
        )
        stats = run.stderr.decode("utf-8", "replace").strip()
        print(f"{language}: {stats}")
        if run.returncode != 0 or "untranslated" in stats or "fuzzy" in stats:
            errors.append(f"po/{language}.po: {stats}")

    golden = root / "tests/strings/pl_catalog.json"
    now = catalog(root / "po/pl.po")
    if write:
        text = json.dumps(now, ensure_ascii=False, indent=0, sort_keys=True)
        golden.write_text(text + "\n", encoding="utf-8", newline="\n")
    else:
        by_id = {k.split("\x04")[-1]: v for k, v in now.items()}
        for key, before in json.loads(golden.read_text(encoding="utf-8")).items():
            if key not in now and by_id.get(key) == before:
                continue  # doszedł kontekst dla tłumaczy, polski tekst ten sam
            if key not in now:
                errors.append(f"polski napis zniknął: {key[:70]!r}")
            elif now[key] != before:
                errors.append(f"polski napis zmieniony: {before} → {now[key]}")

    for e in errors:
        print("BŁĄD", e)
    print("check_po:", "FAIL" if errors else "OK")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    sys.exit(main())
