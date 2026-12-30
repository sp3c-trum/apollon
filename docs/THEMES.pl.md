# Motywy apollona

[English](THEMES.md) · **Polski**

Motyw to jeden plik CSS, który nadpisuje **tokeny** — nazwane kolory i krycia z bloku
„tokeny” na górze `client-gtk/data/style.css`. Reszta wyglądu (układ, rozmiary,
czcionki) zostaje z arkusza aplikacji.

## Najszybciej: szablon

Ustawienia (Ctrl+,) → Wygląd → „Otwórz folder motywów”. W folderze czeka `_template.css`:
wszystkie tokeny z opisem po angielsku i instrukcją krok po kroku. Skopiuj go pod własną
nazwą, zmień kolory i wybierz motyw z listy. Szablonu na liście nie ma. Apollon dokłada go, gdy
zakłada folder i gdy go otwierasz, a pliku tam nie ma; istniejącego nigdy nie nadpisuje.
Źródło: `client-gtk/data/themes/_template.css`.

## Gdzie leżą motywy

- Wbudowane (w zasobach programu, `client-gtk/data/themes/`): **Ciemny** (`ciemny`,
  domyślny), **Jasny** (`jasny`), **Czarny OLED** (`oled`) i **Automatyczny** (`auto`) —
  bez pliku: Ciemny albo Jasny wg trybu aplikacji w Windows (Ustawienia → Personalizacja
  → Kolory). Przełącza na żywo przy zmianie trybu systemu (libadwaita czyta go sama:
  color-scheme DEFAULT i `AdwStyleManager:dark`). Id wbudowanych są zarezerwowane.
  Kontrast wbudowanych sprawdza test theme-contrast (progi w docs/DESIGN.md §2).
- Własne: `%APPDATA%\apollon\themes\*.css` (katalog tworzy apollon przy starcie;
  w wersji przenośnej `data\themes` obok programu).
  Id motywu to nazwa pliku bez `.css` (`Mój motyw.css` → `Mój motyw`); wielkość liter
  się nie liczy. Plik o id wbudowanego motywu (np. `Ciemny.css`) jest pomijany
  z komunikatem w dzienniku.
- Wybór: Ustawienia (Ctrl+,) → Wygląd. Miniatury są rysowane z tokenów w plikach, więc
  oglądanie listy nie zmienia motywu; plik z błędem jest oznaczony numerem linii, a nowe
  pliki pojawiają się od razu. „Otwórz folder motywów” pokazuje katalog. Wybór zapisuje
  się jako `[appearance] theme = <id>` w `%APPDATA%\apollon\gui.ini`; to samo robi
  `apollon --theme <id>` i akcja `app.set-theme`. Brak motywu albo błąd przy starcie → Ciemny. `--theme` działa przy
  starcie pierwszej kopii — przy już uruchomionym apollonie druga kopia tylko pokazuje
  okno (kanał jednej kopii nie niesie opcji).

## Nagłówek

Pierwszy komentarz pliku:

```css
/*
 * name: Mój motyw            nazwa w GUI (brak = id)
 * author: Ja                 (brak = pusty)
 * base: dark                 dark | light — schemat libadwaita (brak/zła wartość = dark)
 * dynamic_accent: yes        yes | no — akcent i poświata z okładki (brak = yes)
 */
```

BOM UTF-8 i końce linii Windows są dozwolone; nieznane klucze i linie bez `:` są
pomijane. `dynamic_accent: no` wyłącza kolory z okładki niezależnie od
`[appearance] dynamic_accent` w gui.ini (działają, gdy pozwalają oba). Rozmyta okładka
w tle „Teraz odtwarzane” zostaje.

## Tokeny

Po nagłówku `:root { … }` z tokenami do zmiany — wystarczą te, które się różnią od
Ciemnego. Pełna lista z wartościami Ciemnego: `client-gtk/data/themes/ciemny.css`;
role każdego tokenu: docs/DESIGN.md §2 (tabela). Najważniejsze grupy:

| Grupa | Tokeny |
| --- | --- |
| tła | `--window-bg`, `--sidebar-bg`, `--surface`, `--surface-bar`, `--field-bg`, `--raised`, `--control`, `--queue-panel-bg` |
| krawędzie i cienie | `--border`, `--border-subtle`, `--shadow`, `--shadow-strong`, `--shade`, `--shade-strong`, `--scrim-cover`, `--scrim-view` |
| tekst | `--text`, `--text-strong`, `--text-2`, `--text-muted` |
| sterowanie | `--play-bg`, `--play-bg-hover`, `--on-play`, `--slider-knob`, `--volume-fill`, `--fill-disabled`, `--on-cover`, `--focus-ring`, `--hover-mix`, `--toast-bg`, `--toast-fg` |
| akcent | `--accent-default`, `--on-accent-default`, `--glow-2-default` |
| krycia (liczby 0–1) | `--glow-opacity`, `--glow-2-opacity`, `--glow-opacity-strong`, `--glow-2-opacity-strong`, `--mini-glow-opacity`, `--halo-opacity`, `--halo-opacity-paused`, `--backdrop-opacity`, `--heat-1-opacity`, `--heat-2-opacity`, `--heat-3-opacity` |

Akcent motywu ustawia się przez `--accent-default` (i `--on-accent-default`,
`--glow-2-default`), nie `--accent`: `--accent` przy grającym utworze nadpisują kolory
z okładki. `--accent-tint` liczy się z akcentu sam.

Wartości: `#RRGGBB`, `rgb(r g b / a%)`, `color-mix(…)` albo `var(--inny-token)`.
Krycia to liczby. Po tokenach można dopisać własne reguły CSS (z rozwagą — nazwy klas
aplikacji mogą się zmieniać między wersjami).

**libadwaita:** widżety libadwaita (menu, dialogi, przełączniki, toasty) biorą kolory
ze swoich zmiennych (`--window-bg-color`, `--popover-bg-color`, `--accent-bg-color`…),
które `style.css` kieruje na tokeny apollona. Motyw nie musi ich znać ani ustawiać.
Akcent systemu Windows nie wchodzi — zawsze obowiązuje akcent motywu albo okładki.

**Kontrast:** apollon liczy kontrast `--text` i `--text-2` na `--window-bg` (gdy wszystkie
trzy są w pliku jako `#hex`) i przy < 4,5:1 zapisuje ostrzeżenie w dzienniku. Akcent
z okładki dopasowuje się do teł motywu sam (≥ 4,5:1 z `--window-bg` i `--surface`).

## Kolejność

`style.css` (wartości Ciemnego) < motyw < kolory z okładki (tylko poddrzewa grającego
utworu: poświata, pasek, „Teraz odtwarzane”, mini, grający wiersz i karta).
Technicznie: dostawcy CSS o priorytetach APPLICATION, APPLICATION + 1 (ekran)
i APPLICATION + 2 (poddrzewa) — `client-gtk/theme.h`.

## Edycja na żywo

apollon obserwuje katalog motywów. Zapis aktywnego pliku przeładowuje motyw po 300 ms
ciszy (także zapis przez plik tymczasowy i zmianę nazwy — jedno przeładowanie).
Błąd w pliku — składni CSS albo zła wartość znanego tokenu (np. brak średnika) — daje
toast „Błąd w motywie X, linia N”, a zostaje poprzednia poprawna wersja. Usunięcie
aktywnego pliku nie zmienia wyglądu do restartu (wtedy Ciemny).

Przełączenie motywu to jedna wymiana dostawcy i przeliczenie stylów całego okna:
w build-rel kilkaset ms przy widocznej siatce albo tabeli (rzadka operacja).

## Przykład

`client-gtk/data/themes/przyklad.css` — skopiuj do katalogu motywów:

```
copy client-gtk\data\themes\przyklad.css "%APPDATA%\apollon\themes\przyklad.css"
apollon --theme przyklad
```
