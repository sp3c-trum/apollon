# apollon — raport z cyklu M4 i aktualna specyfikacja techniczna

[English](M4%20cycle.md) · **Polski**

Stan na 2026-12-11, commit `0150f40` (M4.6), scalony do `main`.

Ten dokument opisuje, **co faktycznie jest w repozytorium** po zamknięciu M4:
jak przebiegła praca, jak zbudowane jest GUI, co jest przetestowane, a co nie.
Uzupełnia `docs/M0 cycle.md` (M0–M1), `docs/M2 cycle.md` (M2) i `docs/M3 cycle.md`
(M3): tu są tylko zmiany i nowe moduły. Wygląd rozstrzyga `docs/DESIGN.md`
z makietami w `docs/mockups/`, protokół IPC `docs/PROTOCOL.md`, bazę
`docs/DATABASE.md`, plan `docs/ROADMAP.md`, zasady pracy i pułapki `CLAUDE.md`.

---

## 1. Stan w skrócie

| | |
| --- | --- |
| Zrobione | M0 (4/4), M1 (6/6), M2 (7/7), M3 (6/6), M4 (6/6 kroków) |
| Następny krok | M5 — integracja z Windowsem i miniodtwarzacz |
| Build | zero ostrzeżeń przy `-Wall -Wextra -Wpedantic -Werror` |
| Testy | 45/45 OK pod ASan + UBSan, osobno 3/3 w suite `perf` |
| Kod | 237 plików w repozytorium, ok. 50 600 linii C (z testami); M4 to +22 400 linii C w 128 plikach (+28 400 linii w 172 plikach razem z UI, CSS, tłumaczeniami i dokumentami) |
| GUI | ok. 10 700 linii C w `client-gtk/` |
| Schemat bazy | wersja 5 (migracja 5: indeks `plays(counted, track_id)`) |
| Gałęzie | `main` zawiera wszystko i jest wypchnięty na `origin/main` |

Co program dziś umie, poza tym, co było po M3:

- **Okno `apollon`** (GTK 4 + libadwaita): panel boczny (Albumy, Wykonawcy,
  Utwory, Playlisty — ta ostatnia czeka na M6), poświata w kolorze akcentu,
  pasek odtwarzania i widok „Teraz odtwarzane”. Jedna kopia GUI na użytkownika;
  druga tylko aktywuje pierwszą.
- **Demon uruchamiany przez GUI**, gdy nie działa; ponowienia z wycofaniem,
  ekran „apollond nie może wystartować” z katalogiem dziennika po 3 nieudanych
  startach z rzędu.
- **Albumy**: siatka okładek z sortowaniem, pusta biblioteka jak `start.png`
  (dodanie folderu oknem albo przeciągnięciem), karta skanu z postępem
  i „Przerwij”. Widok albumu z sekcjami PŁYTA N, Odtwórz / Losowo / Dodaj do
  kolejki / Pokaż w folderze / Przejdź do wykonawcy.
- **Utwory**: tabela (GtkColumnView) z sortowaniem po kolumnach i filtrem
  składającym polskie znaki; stan „gra teraz” (słupki, pauza) w wierszu.
- **Wykonawcy**: siatka awatarów, sortowania A–Z / Najczęściej słuchani / Liczba
  albumów, strona wykonawcy z jego albumami.
- **Pasek odtwarzania**: okładka, tytuł, poprzedni / odtwórz / następny, suwak
  pozycji, głośność z wyciszaniem; skróty spacja, Ctrl+← / Ctrl+→, Ctrl+F.
- **„Teraz odtwarzane”**: okładka 1024 px, „UTWÓR N Z M · PŁYTA K”, plakietki
  (kodek, format, kanały, ReplayGain), czas pozostały, panel kolejki TERAZ /
  DALEJ z dwuklikiem.
- **Polski interfejs** przez gettext (3 formy liczebników), font Inter 4.1
  dołączony do programu.

Ostatni pełny przebieg:

```
$ meson test -C build --print-errorlogs
 1/45 version               OK               0.09s
 2/45 apollonctl-version    OK               0.05s
 3/45 lifecycle             OK               0.04s
 4/45 apollonctl-konsolowy  OK               0.07s
 5/45 gain                  OK               0.05s
 6/45 apollond-bez-konsoli  OK               0.11s
 7/45 queue                 OK               0.06s
 8/45 apollond-version      OK               0.16s
 9/45 logfile               OK               0.17s
10/45 protocol              OK               1.21s
11/45 db                    OK               4.82s
12/45 ipc-transport         OK               1.31s
13/45 ipc-server            OK               2.14s
14/45 ringbuf               OK               0.15s
15/45 output-null           OK               1.49s
16/45 decoder-mp3           OK               0.10s
17/45 decoder-flac          OK               0.10s
18/45 player                OK               9.86s
19/45 gapless               OK              10.19s
20/45 apollond-sciezki-utf8 OK               2.73s
21/45 controller            OK              25.71s
22/45 history               OK              38.01s
23/45 apollond-ipc          OK              13.73s
24/45 apollonctl-format     OK               0.03s
25/45 apollonctl            OK              12.63s
26/45 ipc-client            OK               5.55s
27/45 single-instance       OK               0.49s
28/45 ui-text               OK               0.10s
29/45 gui-settings          OK               0.13s
30/45 track-logic           OK               0.09s
31/45 bar-logic             OK               0.10s
32/45 queue-fetch           OK               0.48s
33/45 gtk-css               OK               2.27s
34/45 library-model         OK               4.49s
35/45 gui-window            OK               3.47s
36/45 albums-view           OK               4.20s
37/45 library-views         OK               3.19s
38/45 player-bar            OK               4.35s
39/45 now-view              OK               3.69s
40/45 integracja            OK               6.37s
41/45 tags                  OK               0.24s
42/45 scanner               OK              27.87s
43/45 covers                OK               0.35s
44/45 library-query         OK               0.43s
45/45 search                OK              10.38s

Ok:                45
Fail:              0

$ meson test -C build --suite perf
1/3 library-views-perf OK              16.73s
2/3 now-view-perf      OK               6.63s
3/3 library-query-perf OK              19.66s
```

---

## 2. Przebieg cyklu

Tor każdego kroku bez zmian: gałąź → plan (zatwierdzany przez użytkownika,
zwykle z poprawkami) → implementacja → `meson test` → sprawdzenie ręczne przez
użytkownika w oknie → przegląd (`/code-review`) → poprawki od razu → commit →
nowa gałąź od poprzedniej. Przed M4.1 powstał projekt wyglądu (`docs/DESIGN.md`
i makiety). Gałęzie tworzą jedną liniową historię; do `main` trafiły razem,
fast-forward, na końcu cyklu.

| Commit | Gałąź | Krok | Co doszło |
| --- | --- | --- | --- |
| `f110009` | — | — | `docs/DESIGN.md`, makiety `docs/mockups/*.png` (start, albumy, album, utwory, wykonawcy, teraz, mini, system) |
| `ecbc812` | `m4-szkielet-gui` | M4.1 | `common/ipc_client` (z `ctl_client`) i `ipc_client_async`, AdwApplication, jedna kopia okna, ekran błędu startu demona, Inter, gettext |
| `b26d47e` | `m4-uklad-okna` | M4.2 | `style.css` z paletą jako zmienne CSS, `theme.c`, `window.ui` z punktami przełamania, poświata, `gui.ini` |
| `b79df24` | `m4-albumy` | M4.3 | `common/db_read.c`, `common/library_query.c`, `library_model.c`, siatka albumów, `cover_cache.c`, pusta biblioteka i skan; protokół `queue_replace`, `library_scan_cancel` |
| `a95cf8c` | `m4-widok-albumu` | M4.4 | widok albumu, Utwory, Wykonawcy, nawigacja AdwNavigationView, stany „gra teraz”, migracja 5, suite `perf` |
| `6f1f071` | `m4-pasek` | M4.5 | pasek odtwarzania, `bar_logic.c`, skróty, wyciszanie, przenikanie poświaty, krzywa głośności (volume/100)³ w demonie |
| `0150f40` | `m4-teraz` | M4.6 | „Teraz odtwarzane”, `playback_controls.c`, `queue_fetch.c`; protokół `queue_list` i `queue_changed` |

### Decyzje projektowe, które zostają na dłużej

- **GUI czyta bazę samo**, tylko do odczytu, przez `common/db_read.c`
  i `common/library_query.c` (jedno zapytanie na listę, wszystko w jednej
  migawce). Demon jest pytany tylko o to, czego baza nie zna: stan odtwarzania
  i kolejkę.
- **Stan odtwarzania wyłącznie z demona.** Pasek i widok nie ustawiają niczego
  optymistycznie; logika suwaków (trzymanie celu po seek, dławienie głośności
  i przewijania) jest w `bar_logic.c` bez widżetów.
- **Modele scalane po id, nie podmieniane.** Odświeżenie biblioteki zostawia te
  same obiekty i zgłasza notify na zmienionych polach; kolejka zostawia wspólny
  początek. Nigdy splice całej listy ani `gtk_sorter_changed` — siatka traci
  wtedy przewinięcie i fokus.
- **Wygląd tylko w CSS.** Paleta z DESIGN.md §2 to zmienne `var(--…)` w `:root`;
  akcent i glow_2 nadpisuje jeden dostawca o wyższym priorytecie (`theme.c`),
  co przygotowuje M7. W C nie ma kolorów, rozmiarów ani odstępów.
- **Tekst bez GTK w `ui_text.c`** (test `ui-text`), z msgid po polsku.
- **Sterowanie w jednym miejscu**: `ApollonPlaybackControls` obsługuje przyciski
  i suwaki paska i widoku „Teraz odtwarzane”.
- **Dane ciężkie dopiero przy pokazaniu**: okładka 1024 px, szczegóły utworu
  i kolejka w widoku „Teraz odtwarzane” ładują się przy otwarciu, kolejka tylko
  przy otwartym widoku.
- **Jedna kopia GUI bez D-Bus**: `platform/single_instance.h` na named pipe,
  `G_APPLICATION_NON_UNIQUE`.
- **Kontroler zostaje bez bazy**: `queue_list` daje same uri, tytuły i czas
  dokleja `main.c` (`library_fill_queue`), potem strona jest cięta do 768 KiB.

### Poprawki planów przez użytkownika

- **M4.4**: testy z progami czasu w osobnej suite `perf`, wykluczonej
  z domyślnego przebiegu (wcześniej czasy skakały 2× równolegle ze skanerem).
- **M4.6**:
  - `queue_list` przerywa stronę przy ok. 768 KiB; klient liczy następny
    `offset` z liczby faktycznie zwróconych elementów (test: 500 elementów
    z tytułami po 4 KB, żadna linia > 1 MiB);
  - odświeżenie kolejki zachowuje wspólny początek (te same obiekty,
    przewinięcie bez zmian);
  - `queue_fetch` pobiera najwyżej raz naraz (100 zdarzeń → najwyżej 2 pobrania);
  - po każdym połączeniu kolejka jest unieważniana bez względu na
    `queue_version` (zapisane w PROTOCOL.md);
  - etykieta „UTWÓR N Z M”: M to utwory na płycie, „· PŁYTA K” tylko przy
    albumach wielopłytowych; `queue_list` uzupełnia demon z bazy.

### Błędy znalezione w trakcie pracy, które warto pamiętać

Wszystkie są też w pułapkach `CLAUDE.md`.

- **M4.1**: Pango na Windowsie (DirectWrite) nie widzi fontów z
  `AddFontResourceExW(FR_PRIVATE)`; Inter dodawał `pango_font_map_add_font_file`
  (~2 s na plik) — od M4.8 aplikacja fontów nie rejestruje (Inter jako font systemowy).
- **M4.1**: libintl przerywa listę `LANGUAGE` na nazwie z kodowaniem
  (`en_US.UTF-8`).
- **M4.1**: `g_main_context_invoke` z innego wątku potrafił wykonać callback
  w wątku połączenia; wątek połączenia ma własny thread-default kontekst,
  a do GTK idzie `g_idle_add`.
- **M4.2**: GTK 4.18 z rendererem GPU malował margines cienia okna na czarno po
  maksymalizacji i przywróceniu — okno nie ma marginesu cienia.
- **M4.2**: położenie okna ustawiane przy realize nadpisywał GDK; teraz przy
  „map” przez HWND (`platform/window.h`).
- **M4.3**: GtkGridView/GtkListView mają własną klasę `view`; reguła `.view > * + *`
  przesuwała karty siatki (strony mają `.view-page`).
- **M4.4**: dzieci szablonu bez id zostają w GtkBoxLayout po
  `gtk_widget_dispose_template` („Finalizing … still has children left”).
- **M4.4**: słupki „gra teraz” na `transform` w @keyframes wymuszały
  rozmieszczenie wszystkich wierszy GtkColumnView: ~14,9 s CPU na 8 s grania;
  na `opacity` ~0,1 s.
- **M4.5**: spóźniona odpowiedź na `status` (liczona przez kontroler, wysyłana
  przez wątek sesji) cofała pasek na „Nic nie gra” — app.c pyta jeszcze raz,
  gdy między pytaniem a odpowiedzią przyszło zdarzenie (najwyżej 5 razy).
- **M4.5**: GTK 4 CSS nie zna `cursor` (ostrzeżenie = fatalne w testach),
  `gtk_widget_activate` na GtkButton działa z opóźnieniem i tylko na pokazanym.
- **M4.6**: `gtk_slice_list_model_set_offset` zgłasza zmianę całej listy,
  a przy przewiniętej liście GTK 4.18 padał w
  `gtk_list_item_tracker_get_position` — DALEJ to własny model `ApollonQueueTail`.
- **M4.6**: własna klasa `.link` kolidowała z klasą Adwaita (stałe podkreślenie);
  jest `.now-link`.

### Wydajność

| Pomiar | Wynik |
| --- | --- |
| Lista wykonawców przy 50 000 odsłuchań (M4.4) | podzapytania ~570 ms, CTE bez indeksu ~350 ms, CTE z migracją 5 ~30–35 ms |
| Filtr Utworów, 20 000 utworów | sam filtr kilkadziesiąt ms; przebudowa wierszy GtkColumnView ok. 120 ms (release), 2–4× pod ASan |
| Słupki „gra teraz”, CPU na 8 s grania | `transform` ~14,9 s, `min-height` ~0,25 s, `opacity` ~0,1 s |
| `queue_list` 3000 utworów, demon (release) | 11–30 ms (6 stron po 500, z tytułami z bazy) |
| Pełne wczytanie kolejki 3000 w widoku (release) | 200–270 ms (mediana); GtkListView buduje od razu ok. 200 wierszy po ~1 ms |
| To samo pod ASan | mediana 415 ms; dopisanie albumu ~14 ms, następny utwór ~52 ms, ta sama kolejka ~2 ms |
| Dopisanie albumu / następny utwór (release) | ~15 ms / 16–35 ms |

Bez ASan start GUI z biblioteką trwa ułamek sekundy; z ASan trzeba
`ASAN_OPTIONS=malloc_context_size=0`, inaczej minuty (rozwijanie stosu przy
każdym malloc w czasie parsowania arkusza libadwaita).

### Płynność GUI (M4.7, gałąź m4-plynnosc)

Cel użytkownika: stałe ≥ 45 fps (klatka ≤ 22,2 ms) na monitorze 120/144 Hz.
Pomiar: `gui-frames-perf` (tests/test_gui_frames.c, suite perf) w `build-rel`
na bibliotece 2000 albumów / 20 000 utworów (tests/library_gen.c), okno
1400×900, skala 150 %, renderer GskGLRenderer (domyślny; vulkan pada na
ostrzeżeniu loadera, cairo 3–4× wolniejsze). Przewijanie 2500 px/s przez 3 s.
Liczby to p95 odstępu klatek w ms; przebiegi różnią się o ±30 %.

| Scenariusz | Przed | Po |
| --- | --- | --- |
| Albumy w dół / w górę | 20–32 / 41–61 | ~22 / ~22–29 |
| Wykonawcy w dół / w górę | 21–35 / 27–38 | ~21 / ~24–26 |
| Utwory w dół / w górę | 21–34 / 34–57 | ~23–27 / ~21–31 |
| Kółko: przesunięcie na krok | cały krok (~70 px) w 1 klatce | 4–5 klatek, mediana ~10 px |
| Strona albumu z grającym wierszem | 26,9 % wątku GTK | 6,2 % |
| Przełączenie widoku (zimne) | kilka klatek 40–50 ms | 1 klatka 70–80 ms, potem nic |

Co dawało koszt (rozbicie klatki na fazy update / layout / paint, frame_monitor.c):
- **layout**, nie rysowanie: przy przewijaniu w górę GtkGridView przepinał
  ~17 kart na klatkę (w dół ~1,4) — kotwica listy (`items_before =
  center × align`) przeskakuje o wiersz i zmienia zakres żywych kart o
  60–80. Nowa karta z GtkLabel liczyła tekst Pango przy pomiarze. Teraz
  GtkInscription (rozmiar bez tekstu, zmiana tekstu = przerysowanie)
  w kartach albumów i wykonawców i w komórkach tabeli (kolumny liczbowe
  rezerwują znaki: rok 4, czas 7, dodano 11).
- GtkPicture zgłaszał rozmiar tekstury, a zastępnik przełączał widoczność —
  każda okładka przeliczała układ. ApollonCoverImage (cover_image.c) ma
  rozmiar od rodzica, zastępnik chowa kryciem, rysuje trilinear (mipmapy).
- Słupki na @keyframes min-height przeliczały układ listy co klatkę.
  ApollonEqBars: tick, alokacja tylko przy zmianie wysokości o piksel.
- Kółko: GTK przesuwa o page_size^(2/3) w jednej klatce. smooth_scroll.c
  (krzywa w scroll_logic.c, test scroll-logic): 120 ms ease-out, kolejne
  kroki doliczane, touchpad i Shift bez zmian, wyłączone bez animacji.
- Budżet cover_cache: 2 × tekstury dowiązanych kart, 64–192 MB
  (cover_cache_hold/release), zamiast stałych 96 MB.
- Przenikanie view_stack → none (DESIGN.md §10).

Sprawdzone i odrzucone (pomiar bez zysku): `-Db_lto=true` (Albumy p95 22–29 ms
wobec 21–25 bez LTO — czas klatki siedzi w DLL GTK/GSK z MSYS2), reguły CSS `* + *` (wyłączenie nie
zmieniło layoutu), skrócenie przenikania poświaty (mieści się, p95 12–13 ms).
Niezrobione z planu, bo pomiar nie pokazał potrzeby: pozycja w ukrytym
„Teraz odtwarzane”, przejścia najechania w trakcie przewijania, mniejsze
tekstury miniatur w tabeli.

### Halo grającego albumu (M4.8, gałąź m4-start-poswiata)

Plakietka „● Teraz gra” na okładce zniknęła (informacja została w opisie
dostępności karty). Za okładką grającego albumu krążą dwa miękkie światła
w kolorach --accent i --glow-2 („halo z płyty”, DESIGN.md §5): jeden obieg
w 8 s, na pauzie stoją i przygasają do połowy.

- Pierwsza wersja (box-shadow w @keyframes) kosztowała 36 % wątku GTK:
  GTK przelicza styl i rozmywa cień w każdej klatce, a animacja CSS biegnie
  także na niepokazanych widżetach (29 % przy widocznych Utworach).
- ApollonHalo (client-gtk/halo.c): dwa dzieci ze stałym cieniem z CSS,
  przesuwane transformacją alokacji (tylko rysowanie, cień z pamięci
  podręcznej GSK). Tick tylko przy aktywnym, pokazanym halo i włączonych
  animacjach; alokacja dopiero przy zmianie o ≥ 0,25 px. Promień ruchu
  niesie padding-left `.halo-light` (zasada „rozmiary tylko w CSS”).
- Scenariusz „Albumy, gra” w gui-frames-perf: 141–143 fps, 3,9–4,3 %
  wątku GTK, p95 10,6 ms (z plakietką: do 5,7 %).

### Start GUI (M4.8)

Pomiar: `gui-startup-perf` (tests/test_gui_startup.c, suite perf) w
`build-rel`, ta sama biblioteka 2000 albumów / 20 000 utworów, mediana
5 przebiegów. Zimny start: GUI uruchamia demona. Ciepły: demon już działa.
Oś czasu wypisuje GUI przy APOLLON_STARTUP_TRACE=1 (albo `exit`: wyjście
po „gotowe”), do pliku z APOLLON_STARTUP_TRACE_FILE (GUI odczepia się od
konsoli, więc potok stdout nic nie dostaje). Czasy w ms od wejścia do main.

Po zmianach aplikacja w ogóle nie rejestruje fontów: Inter jest oczekiwany
jako font systemowy (instaluje go instalator, M10), a bez niego zostaje
Segoe UI Variable Text. Kolumna „Po” mierzona dwa razy: bez Inter i z Inter
zainstalowanym ręcznie dla użytkownika (plik + HKCU, potem usunięty).

| Punkt | Przed (zimny / ciepły) | Po, bez Inter | Po, Inter zainstalowany |
| --- | --- | --- | --- |
| GTK, libadwaita, style.css | 1184 / 1352 | 1115 / 1111 | 1054 / 1148 |
| fonty Inter (rejestracja) | 6642 / 7250 | — (brak kroku) | — (brak kroku) |
| present | 7123 / 7851 | 1751 / 1740 | 1674 / 1777 |
| biblioteka scalona (1) | 8533 / 8895 | 1949 / 1956 | 1878 / 2012 |
| pierwsza klatka z biblioteką | 9627 / 9785 | 2502 / 2684 | 2459 / 2537 |
| gotowe (połączony, bez odczytu w toku) | 9957 / 10154 | 2502 / 2685 | 2459 / 2537 |

Zainstalowany Inter nie kosztuje nic na starcie: DirectWrite i tak wylicza
wszystkie fonty systemu przy pierwszej mapie Pango. Po instalacji usługa
pamięci fontów Windows potrzebuje chwili, zanim nowy proces zobaczy font
(pierwsza próba zaraz po zapisie: Inter niewidoczny, po kilkunastu
sekundach — 6 krojów).

Co dawało koszt i co zrobiono (każdy krok mierzony osobno):
- **Fonty, ~5,5 s.** Dawny kod rejestrował Inter przy każdym starcie:
  AddFontResourceExW(FR_PRIVATE) dla GDI i pango_font_map_add_font_file dla
  Pango. Pomiar wariantów (osobne procesy, Inter nie zainstalowany; pierwsza
  mapa fontów Pango ~0,95–1,1 s jest w każdym wariancie osobno):

  | Wariant | Koszt rejestracji | Pango widzi Inter? |
  | --- | --- | --- |
  | AddFontResourceExW(FR_PRIVATE), 3 pliki (dawny kod, część GDI) | 1,6 ms | nie — ani w nowej mapie, ani po pango_font_map_changed (~0,95 s) |
  | AddFontResourceExW(FR_PRIVATE), InterVariable.ttf | 1,4 ms | nie |
  | AddFontResourceExW bez FR_PRIVATE (cała sesja), 3 pliki | ~980 ms | tak, ale Bold dopiero po przeładowaniu mapy |
  | pango_font_map_add_font_file, 3 pliki (dawny kod, część Pango) | 4,9–5,4 s (~1,4–1,9 s na plik) | tak |
  | pango_font_map_add_font_file, InterVariable.ttf | ~2,0 s | tak, jako rodzina „Inter Variable Text” (18 krojów) |
  | font zainstalowany dla użytkownika (HKCU) | 0 ms | tak |

  ~2 s na plik to nie AddFontResourceExW (był z FR_PRIVATE, ~0,5 ms), tylko
  pango_font_map_add_font_file: każde wywołanie przebudowuje całą kolekcję
  fontów systemu (pango_font_map_changed ≈ 0,95 s plus własny zestaw fontów
  DirectWrite). Prywatnej rejestracji DirectWrite w Pango nie widzi. Decyzja
  użytkownika: aplikacja nie zmienia systemu i nie ładuje fontów — usunięte
  client-gtk/fonts.c i platform/fonts.h; pliki Inter w third_party/inter dla
  instalatora (M10). Zapas w style.css: „Segoe UI Variable Text” (tak
  nazywa się w DirectWrite rodzina Segoe UI Variable; samo „Segoe UI
  Variable” nie istnieje), potem Segoe UI. Cyfry Segoe UI Variable Text
  i Segoe UI Semibold, jak w Inter, są proporcjonalne („1” węższa), z tnum
  równe — czasy (.caption), kolumny liczbowe, numery utworów mają już tnum.
- **Scalanie biblioteki na wątku GTK, ~1,2 s → ~0,23 s.** Klucze sortowania
  (search_fold + kolacja) i tekst filtra liczy teraz wątek odczytu
  (compute_keys, z pamięcią podręczną powtarzających się napisów); scalanie
  je przejmuje bez kopii.
- **Ukryte widoki, ~0,9 s.** Wykonawcy i Utwory dostają bibliotekę przy
  pierwszym pokazaniu (window.c attach_library_lazily) — podpięcie modelu
  sortuje 20 000 utworów.
- **Drugie scalenie po połączeniu, ~0,3 s.** Przy pierwszym połączeniu
  odczyt ze startu wystarcza, jeśli się udał (app.c refresh_after_connect);
  każde następne połączenie czyta od nowa.
- **Demon razem z GUI.** ipc_async_new idzie w handle_local_options zaraz po
  blokadzie jednej kopii, więc start apollond biegnie równolegle z GTK —
  zimny start jest tak szybki jak ciepły. Klient czeka na nazwane zdarzenie
  `Local\apollon-ready-<nazwa>` (ustawia je platform_ipc_server_new) razem
  z uchwytem procesu demona: jedna próba połączenia zamiast odpytywania co
  50 ms, a padnięcie demona widać od razu. Karencja startu 15 s
  (lifecycle_set_start_grace, `--start-grace`): reguła 4 nie zamknie demona
  przed pierwszym klientem persistent. Skaner i historia otwierają bazę
  przez db_open_current (wymagana bieżąca wersja schematu, bez migracji).

Zostaje (koszt GTK, poza naszym kodem): ~1,1 s inicjalizacji GTK, z czego
~0,95 s to pierwsza mapa fontów Pango (DirectWrite wylicza 241 rodzin
systemu), i ~0,6 s od present do pierwszej klatki (GL, pierwszy układ okna).
„Teraz odtwarzane” leniwie — niezrobione: całe okno buduje się w ~60 ms.

---

## 3. Środowisko i budowanie

Nowe zależności (zatwierdzone przez użytkownika):

| Zależność | Wersja w MSYS2 | Wymagana | Gdzie |
| --- | --- | --- | --- |
| GTK 4 | 4.18.6 | ≥ 4.16 | `client-gtk/` |
| libadwaita | 1.7.8 | ≥ 1.6 | `client-gtk/` (m.in. AdwBreakpoint, AdwNavigationView, AdwWrapBox) |
| gettext-tools | — | — | `msgfmt`/`xgettext` z clang64, `po/` |
| Inter 4.1 (OFL) | — | — | `third_party/inter` (dla instalatora, M10), sumy SHA-256 w README |

W czasie działania GTK potrzebuje pakietów `adwaita-icon-theme`,
`hicolor-icon-theme`, `librsvg` i `gdk-pixbuf2`. Z `C:\msys64\clang64\bin`
w PATH ikony, schematy i loadery znajdują się same.

- Uruchomienie z katalogu build:
  `ASAN_OPTIONS=malloc_context_size=0 ./build/client-gtk/apollon.exe --apollond build/daemon/apollond.exe`.
- Po zmianie napisów: `meson compile -C build apollon-update-po`.
- Pomiary: `meson test -C build --suite perf`; szybkość oceniana w drugim
  katalogu `build-rel` (release, bez sanitizerów).
- Testy GUI kierują konfigurację zmienną `APOLLON_CONFIG_DIR`, bazę `APOLLON_DB`,
  dziennik `APOLLON_LOG_DIR`, a demona i kopię GUI własnymi `--ipc-name`
  i `--instance-name`.

---

## 4. Struktura repozytorium (nowe w M4)

```
common/
  ipc_client.h/.c          klient blokujący (apollonctl), autostart demona
  ipc_client_async.h/.c    klient GUI: wątek połączenia, wątek piszący, inbox
  db_read.h/.c             otwieranie bazy tylko do odczytu (GUI, search.c)
  library_query.h/.c       albumy, utwory, wykonawcy, statystyki, szczegóły utworu
  paths.h/.c               katalog dziennika, konfiguracji
platform/
  dirs.h, locale.h, single_instance.h, window.h (+ win32/, posix/)
client-gtk/
  main.c, app.c            AdwApplication, połączenie z demonem, granie, kolejka
  window.c + data/window.ui     okno, panel boczny, punkty przełamania, skróty
  theme.c, glow.c, halo.c       akcent, poświata, halo grającego albumu
  gui_settings.c           gui.ini
  library_model.c          modele biblioteki scalane po id (bez GTK)
  cover_cache.c            okładki 256/512/1024, LRU 96 MB
  albums_view.c, album_grid.c, album_card.c, album_view.c, album_player.c
  artists_view.c, artist_card.c, artist_page.c
  tracks_view.c, track_logic.c, track_row.c
  now_playing.c            ApollonNowPlaying: co gra (dla siatek i list)
  player_bar.c, bar_logic.c, playback_controls.c
  now_view.c, queue_fetch.c     „Teraz odtwarzane” i pobieranie kolejki
  ui_text.c                teksty i formaty bez GTK
  data/*.ui, style.css, icons/, apollon.gresource.xml
third_party/inter/         Inter 4.1 dla instalatora (M10), sumy w README
po/
  pl.po, POTFILES.in, LINGUAS
tests/
  test_ipc_client.c, test_single_instance.c, test_ui_text.c, test_gtk_css.c,
  test_gui_window.c, test_gui_settings.c, test_library_query.c,
  test_library_model.c, test_albums_view.c, test_library_views.c,
  test_track_logic.c, test_bar_logic.c, test_player_bar.c,
  test_queue_fetch.c, test_now_view.c, gen_library.c
docs/
  DESIGN.md, mockups/*.png
```

`client-cli/ctl_client.*` zniknęło: apollonctl używa `common/ipc_client`.

---

## 5. Specyfikacja modułów

Konwencje bez zmian: funkcje zwracają `int`, `0` = OK, `< 0` = kod błędu;
funkcje zwalniające przyjmują `NULL`. Widżety GTK są GObjectami
(`apollon_<moduł>_new`, zwalniane referencjami).

### 5.1 Klient IPC (`common/ipc_client*.h`)

- `ipc_client` — blokujący, dla apollonctl: połączenie, hello, polecenie
  z odpowiedzią, autostart demona z `daemon_args`, przerwanie przez cancellable,
  uchwyt procesu demona (padnięcie przed nasłuchem widać od razu).
- `ipc_async` — dla GUI. Wątek połączenia czyta, wątek piszący ma kolejkę
  wysyłki, wszystko do wątku GTK przez inbox. Wątek GTK nigdy nie czeka na pipe.
  Stany: łączenie, połączony, rozłączony, FAILED (3 nieudane starty demona
  z rzędu, padnięcie przed hello albo w < 10 s), wyjście przez
  `ipc_async_retry()`. Ponowienia z wycofaniem 0…5 s.

### 5.2 Odczyt biblioteki (`common/library_query.h`)

Jedno połączenie tylko do odczytu na zapytującego; `begin`/`end` obejmują
migawkę. Listy: albumy (z kluczami sortowania), utwory albumu, wszyscy
wykonawcy (z odsłuchaniami: CTE po indeksie z migracji 5), wszystkie utwory,
statystyki. `library_query_track_detail(q, uri, out)` daje `rg_track_gain`
(NAN przy braku) i liczbę utworów na tej samej płycie; nieznane uri to OK
z `found = false`. Klucze sortowania: `search_fold()` + kolacja (sama
`g_utf8_collate_key` zależy od locale).

### 5.3 Modele i widoki GUI

- `ApollonLibrary` (`library_model.c`) trzyma listy albumów, wykonawców
  i utworów; odświeżenie scala po id, zmiana klucza sortowania albumu to
  `items-changed (pos,1,1)` tego obiektu. Odświeża: start, połączenie,
  `library_scan_finished`, co 3 s w trakcie skanu, gdy `changed` urosło.
- `ApollonCoverCache`: `<katalog bazy>/covers/<hash>_<256|512|1024>.jpg`,
  dekodowanie w GTask, LRU 96 MB, odwołanie żądania przy unbind; brak pliku nie
  jest zapamiętywany.
- `album_player.c`: odczyt utworów albumu w GTask z numerem zlecenia, potem
  jedno `queue_replace`; wynik starszego zlecenia wyrzucany.
- Nawigacja: Albumy i Wykonawcy mają własne AdwNavigationView; strony albumu
  i wykonawcy tworzy `window.c` przy push. Widoki zgłaszają granie sygnałami
  okna (`play-album`, `shuffle-album`, `enqueue-album`, `play-track`).
- Stan „gra teraz” wiersza to klasa `.playing`/`.paused` na węźle `row`
  (`apollon_track_row_state`); w Utworach ustawia ją wyłącznie pierwsza kolumna.

### 5.4 Pasek, sterowanie i „Teraz odtwarzane”

- `ApollonPlayerBar` (`player_bar.c` + `data/player_bar.ui`): okładka (sygnał
  `open-now-playing`), tytuł i wykonawca (otwierają album), przyciski, suwaki;
  właściwości `compact` (punkty przełamania) i `volume-before-mute`.
- `ApollonPlaybackControls` (GObject, nie widżet): dostaje gotowe widżety,
  emituje `play-pause`, `next`, `prev`, `seek(int64)`, `set-volume(int)`;
  używa `bar_logic` (trzymanie celu po seek ≤ 1 s, głośność co 50 ms,
  seek z klawiatury co 100 ms, ostatnia wartość zawsze).
- `ApollonNowView` (`now_view.c` + `data/now_view.ui`): strona `now`
  w `main_stack` okna; biblioteka z paskiem (`library`) nie jest niszczona,
  więc powrót trafia w to samo miejsce. API: `set_track`, `set_position`,
  `set_volume`, `set_state`, `set_queue(items, count)`, `set_queue_index`,
  `show_queue`; sygnały jak sterowanie plus `play-index(int64)`, `collapse`,
  `open-album`, `show-artist`. Właściwości `narrow` (< 1220 px: panel kolejki
  zastępuje środek) i `compact` (< 900 px: okładka 280 px nad opisem).
- `ApollonQueueTail`: własny GListModel „od `queue_index + 1`” nad GListStore
  całej kolejki; przesunięcie indeksu zgłasza tylko zmianę na początku.
- `queue_fetch.c` (bez GTK): stronicowanie po `PROTOCOL_QUEUE_LIST_MAX` (500),
  jedno pobieranie naraz, restart przy innej `queue_version` między stronami,
  zdarzenia w trakcie tylko oznaczają dane jako nieaktualne, `reset()` po
  każdym połączeniu, pobiera tylko przy otwartym widoku.
- Skróty okna (GtkShortcutController w fazie capture): spacja, Ctrl+← / Ctrl+→,
  Ctrl+F (najpierw zwija widok), Esc (zwija widok, inaczej nic); przy fokusie
  w polu tekstowym klawisz idzie do pola.

### 5.5 Protokół

Doszły (`docs/PROTOCOL.md`, przykłady wklejone do `tests/test_protocol.c`):

- `queue_replace` (M4.3) — zatrzymanie, nowa kolejka, start od `play_index`
  jednym poleceniem kontrolera; przy błędzie kolejka nietknięta.
- `library_scan_cancel` (M4.3) — przerwanie skanu bez fazy końcowej.
- `queue_list {offset, limit ≤ 500}` (M4.6) — `queue_version`, `queue_length`,
  `queue_index`, `offset`, `items[{uri, title, artist, album, duration_ms}]`;
  strona cięta do `PROTOCOL_QUEUE_PAGE_BYTES` (768 KiB).
- Zdarzenie `queue_changed {queue_version, queue_length}` (M4.6) — przy każdej
  zmianie zawartości kolejki, przed `track_changed`; nie przy samym przesunięciu
  indeksu. Licznik startuje od nowa z demonem.
- Głośność: demon mapuje 0–100 na wzmocnienie (volume/100)³ (M4.5, `daemon/gain.c`).

### 5.6 Programy

**`apollon`**

```
apollon [--apollond <ścieżka>] [--ipc-name <nazwa>] [--instance-name <nazwa>]
```

Stan okna (rozmiar, położenie, maksymalizacja, ostatni widok, sortowania,
`volume_before_mute`) w `%APPDATA%\apollon\gui.ini`. Druga kopia wysyła
„activate” i kończy się kodem 0.

**`apollonctl`**: korzysta z `common/ipc_client` (zamiast `ctl_client`);
`watch` wypisuje nowe zdarzenie („kolejka zmieniona: długość N”). Polecenia
bez zmian.

---

## 6. Testy

Nowe i zmienione w M4:

| Test Mesona | Co sprawdza |
| --- | --- |
| `ipc-client` | połączenie, autostart, ponowienia, stan FAILED, kolejność w inbox, anulowanie |
| `single-instance` | druga kopia przekazuje „activate” i kończy się |
| `ui-text` | formaty czasu, liczebniki (1/2/5/22), pozycja na płycie, plakietki, ReplayGain, DALEJ · N |
| `gui-settings` | odczyt i zapis gui.ini, złe wartości |
| `gtk-css` | arkusz ładuje się bez ostrzeżeń, zmienne `var()` i `color-mix()`, dynamiczny akcent w następnej klatce |
| `gui-window` | układ, punkty przełamania, zapamiętany stan okna |
| `library-query` | listy, migawka, wykonawcy z odsłuchaniami, szczegóły utworu |
| `library-model` | scalanie po id (te same obiekty, notify, splice 1→1) |
| `albums-view` | siatka, sortowanie, wyrównanie kart z arkuszem aplikacji, pusta biblioteka |
| `library-views` | widok albumu, Utwory (sortowanie, filtr), Wykonawcy, nawigacja |
| `track-logic`, `bar-logic` | rodzaj zmiany filtra; suwaki, dławienie, trzymanie celu |
| `player-bar` | pasek: stany, skróty z danym fokusem, wyciszanie, tooltipy |
| `queue-fetch` | strony, krótkie strony, zmiana wersji, 100 zdarzeń → 2 pobrania, ukryty widok, reset, błąd |
| `now-view` | otwieranie i zwijanie (Esc, Zwiń, Ctrl+F, brak utworu), etykiety i plakietki, wspólny początek kolejki przy przewiniętej liście, dwuklik → indeks, wąski układ |
| `protocol`, `controller`, `apollond-ipc`, `integracja` | + `queue_replace`, `library_scan_cancel`, `queue_list` (500 × 4 KB → kilka stron, linia < 1 MiB), `queue_changed` w kolejności zdarzeń |
| `db` | + migracja 5 |
| suite `perf`: `library-query-perf`, `library-views-perf`, `now-view-perf` | czasy list przy 50 000 odsłuchań, filtra 20 000 utworów, kolejki 3000 w widoku |

---

## 7. Czego nie sprawdzono i znane ograniczenia

**Sprawdzane ręcznie przez użytkownika po krokach:** wygląd każdego widoku
na tle makiet, skan prawdziwej biblioteki z GUI, pasek i skróty, przenikanie
poświaty. M4.6 do sprawdzenia ręcznego: płynność otwierania i zwijania,
punkty przełamania 1220/900/640 px, dopisanie albumu przy otwartym widoku,
pierwsze otwarcie przy kolejce rzędu tysięcy utworów.

**Nigdy nie uruchomione:**

- GUI i warstwa `platform/posix/` na Linuksie (nadal nie kompilowana; margines
  cienia okna do ponownej oceny).
- Zużycie CPU GUI przy otwartym „Teraz odtwarzane” w czasie grania (widoku nie da
  się otworzyć bez kliknięcia, a testy nie ruszają myszy użytkownika).
- Ekran z HiDPI > 2× i motyw jasny (M7).

**Znane ograniczenia:**

- Losowo i Powtarzaj są nieaktywne, bo demon nie ma jeszcze trybów.
- Przełącznik „Tekst” nieaktywny do M8; plakietka ReplayGain tylko pokazuje
  wartość — demon jej jeszcze nie stosuje (M8.3).
- Pierwsze pokazanie kolejki tysięcy utworów kosztuje ok. 0,2 s (GtkListView
  buduje ok. 200 wierszy naraz); zwykłe zmiany mieszczą się w klatce.
- Przebudowa wierszy Utworów przy innym zapytaniu filtra ok. 120 ms przy
  20 000 utworach.
- Kolejka bez przestawiania i usuwania pojedynczych pozycji (M6.4).
- Akcent jest stały; kolor z okładki i rozmyte tło — M7 (warstwy poświaty już
  przenikają się 600 ms).
- Windows nie ma LeakSanitizera, więc wycieki sprawdzane są czytaniem kodu.

---

## 8. Stan gita

- `main` zawiera projekt wyglądu, M4.1–M4.6 i ten raport, scalone fast-forward
  z gałęzi `m4-teraz` (gałęzie kroków tworzą jedną liniową historię).
- `origin` to `github.com/sp3c-trum/apollon`; `main` jest wypchnięty. Gałęzie
  kroków zostały tylko lokalnie.
- Commity po polsku, `M4.x: opis`, ze stopką `Co-Authored-By`.

---

## 9. Co dalej: M5 — integracja z Windowsem i miniodtwarzacz

Kroki z `ROADMAP.md`: globalne klawisze multimedialne, SMTC (nakładka multimediów
Windows, z decyzją: surowe COM w C czy mały plik C++ za interfejsem C),
miniodtwarzacz `apollon --mini` (makieta `mini.png`), powiadomienie przy zmianie
utworu. Przed M5 warto też zrobić pierwszą wersję skryptu pakującego z M10.1.

Co z obecnego kodu ma znaczenie dla M5:

- **Kod systemowy tylko w `platform/`**: klawisze, SMTC i powiadomienia jako
  nowe nagłówki `platform/*.h` z implementacją w `win32/` i zaślepką w `posix/`.
  `platform/window.h` pokazuje wzór pliku, który potrzebuje GTK (kompiluje go
  `client-gtk`, nie biblioteka demona).
- **Stan odtwarzania** jest już w jednym miejscu w `app.c` (`sync_players`,
  `each_player`): SMTC i miniodtwarzacz powinny być kolejnymi odbiorcami, bez
  własnego połączenia z demonem.
- **Sterowanie**: `ApollonPlaybackControls` nadaje się do miniodtwarzacza bez
  zmian; komendy idą przez te same sygnały do `app.c`.
- **Okładka do SMTC i powiadomień**: miniatura 256/512 z `cover_cache`
  (ścieżka pliku JPEG jest gotowa do przekazania systemowi).
- **Jedna kopia GUI**: `--mini` przy działającym oknie musi przejść przez
  `platform/single_instance` (dziś przekazuje tylko „activate”).
