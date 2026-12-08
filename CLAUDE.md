# apollon — odtwarzacz muzyczny

Demon apollond (C17) + klienci: apollon (GTK4 + libadwaita) i apollonctl (CLI).
Platforma: Windows (MSYS2 CLANG64), Linux później.
Specyfikacja: docs/SPEC.md. Plan: docs/ROADMAP.md — pracuj tylko nad
bieżącym krokiem i odhacz go po skończeniu.

## Komendy (Git Bash, C:\msys64\clang64\bin w PATH)
- Konfiguracja: meson setup build -Db_sanitize=address,undefined
- Build: meson compile -C build
- Testy: meson test -C build --print-errorlogs
- Jeden test: meson test -C build <nazwa>
- Formatowanie: clang-format -i <pliki>

## Struktura
- daemon/ — apollond (bez okna konsoli), nie linkuje GTK
- client-gtk/ — apollon; style tylko w client-gtk/data/style.css
- client-cli/ — apollonctl
- common/ — protokół IPC, wspólne typy
- platform/win32/, platform/posix/ — jedyne miejsce na kod zależny od systemu
- tests/ — testy; pliki audio generuj skryptem, nie commituj

## Zasady
- C17, zero ostrzeżeń: -Wall -Wextra -Wpedantic -Werror
- Żadnych #ifdef _WIN32 poza platform/.
- Ścieżki zawsze w UTF-8. Pliki otwieraj przez GLib (g_fopen, GFile),
  nigdy przez fopen — polskie znaki w nazwach muszą działać.
- Wątek audio (callback miniaudio): zero malloc, zero locków, zero I/O.
  Dane tylko przez lock-free ring buffer i atomiki.
- GUI: żadnych kolorów, rozmiarów czcionek ani odstępów w kodzie C,
  tylko klasy CSS — inaczej motywy przestaną działać.
- Każde *_new() ma *_free(). ASan bez wycieków.
- Funkcje zwracają int: 0 = OK, < 0 = kod błędu. Bez abort() poza asercjami.
- Nazwy: snake_case z prefiksem modułu (queue_push, scanner_run).
- Testy używają wyjścia audio "null", nie prawdziwej karty dźwiękowej.
- Nowe zależności tylko po zapytaniu.

## Koniec zadania
- Pokaż komendę i wynik meson test.
- Wypisz, co trzeba sprawdzić ręcznie (słuchem albo w oknie GUI).
