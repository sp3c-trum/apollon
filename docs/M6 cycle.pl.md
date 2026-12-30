# apollon — raport z cyklu M6 i aktualna specyfikacja techniczna

[English](M6%20cycle.md) · **Polski**

Stan na 2026-12-12, commit `8072b8b` (M6.7), gałąź `m6-m3u`.

Ten dokument opisuje, **co faktycznie jest w repozytorium** po zamknięciu M6:
jak przebiegła praca, jak zbudowane są nowe części, co jest przetestowane, a co
nie. Uzupełnia `docs/M5 cycle.md` i wcześniejsze raporty; tu są tylko zmiany
i nowe moduły. Wygląd rozstrzyga `docs/DESIGN.md`, protokół `docs/PROTOCOL.md`,
bazę `docs/DATABASE.md`, plan `docs/ROADMAP.md`, zasady i pułapki `CLAUDE.md`.

---

## 1. Stan w skrócie

| | |
| --- | --- |
| Zrobione | M0 (4/4), M1 (6/6), M2 (7/7), M3 (6/6), M4 (6/6), M5 (4/4), M6 (7/7) |
| Następny krok | M7 — motywy z kolorów okładki i ustawienia |
| Build | zero ostrzeżeń przy `-Wall -Wextra -Wpedantic -Werror` (build i build-rel) |
| Testy | 64/64 OK pod ASan + UBSan; suite `perf` ma 7 testów (nowe: `queue-store-perf`, `search-perf`) |
| Kod | 356 plików w repozytorium, ok. 84 200 linii C (z testami); M6 to +24 300 linii C netto w 114 plikach (+27 200 w 138 plikach razem z UI, CSS, tłumaczeniami i dokumentami) |
| GUI | ok. 25 750 linii C w `client-gtk/` (+10 150 w M6) |
| Schemat bazy | wersja 7 (migracja 6: playlisty, migracja 7: pamięć kolejki) |
| Nowe zależności | brak |

Co doszło w M6:

- **Playlisty w demonie** — tabele `playlists` / `playlist_items` (pozycje po
  URI, bez klucza obcego do `tracks`), polecenia `playlist_*`, zdarzenie
  `playlists_changed`, `apollonctl playlist`. Kanoniczne URI `local:` w
  `common/uri.c` — ta sama reguła co skaner.
- **Kolejka w demonie** — `queue_insert`, `queue_play_next` (znacznik „odtwórz
  następne”), `queue_remove`, `queue_move`, gapless zawsze zgodny z kolejką,
  strażnik `queue_version` (`conflict`). Kolejka, bieżąca pozycja i miejsce
  w utworze przeżywają restart demona (start w pauzie, nigdy nie gra sam).
- **Playlisty w GUI** — sekcja w panelu, widok „Playlisty” (siatka kart),
  strona playlisty z mozaiką 2×2, zmiana nazwy w miejscu, przestawianie
  przeciąganiem i Alt+↑/↓, Delete, usuwanie z potwierdzeniem.
- **Menu kontekstowe** — jedno menu utworu i albumu (prawy klik, Shift+F10,
  klawisz Menu, „…”) w albumie, Utworach, na playliście, w kolejce, w siatce
  i w wynikach wyszukiwania; zaznaczanie wielu; przeciąganie utworów
  i albumów na playlisty i do kolejki; toasty z liczebnikami.
- **Panel kolejki** po prawej (Ctrl+Q), ten sam widżet co w „Teraz
  odtwarzane”: sekcje „Następne w kolejce” / „Dalej”, przestawianie,
  „Wyczyść” i usuwanie z „Cofnij”.
- **Globalne wyszukiwanie** (Ctrl+F) — widok „Wyniki” z najlepszym wynikiem,
  utworami, albumami, wykonawcami i playlistami; ranking dokładne > początek
  słowa > środek słowa, remis → odsłuchania; < 50 ms na 20 000 utworów.
- **Import i eksport M3U/M3U8** — także stare .m3u w CP1250; pliki spoza
  biblioteki grają jako „poza biblioteką”.

Ostatni pełny przebieg:

```
$ meson test -C build --print-errorlogs
...
62/64 apollon / covers                OK               0.37s
63/64 apollon / library-query         OK               1.00s
64/64 apollon / search                OK              12.08s

Ok:                64
Fail:              0
```

---

## 2. Przebieg cyklu

Tor kroku bez zmian: gałąź → plan (zatwierdzany przez użytkownika z poprawkami)
→ implementacja → `meson test` → sprawdzenie ręczne → poprawki → commit na
polecenie → nowa gałąź od poprzedniej. Gałęzie tworzą jedną liniową historię
od M5.

| Commit | Gałąź | Krok ROADMAP | Co doszło |
| --- | --- | --- | --- |
| `e7baaeb` | `m6-playlisty` | M6.1 | migracja 6, `db_playlist_*`, polecenia `playlist_*`, `playlists_changed`, `common/playlist_read.c`, `common/uri.c`, `apollonctl playlist`; ROADMAP/SPEC: M6 w 7 krokach |
| `a493e4d` | `m6-kolejka` | M6.2 | `queue_insert` / `queue_play_next` / `queue_remove` / `queue_move`, `resync_next()`, migracja 7 i wątek `daemon/queue_store.c`, `controller_restore` („parked”), `apollonctl queue` |
| `ba2ffff` | `m6-playlisty-gui` | M6.3 | `playlist_model.c`, `playlists_view.c`, `playlist_view.c`, `playlist_row.c`, `playlist_cover.c` (mozaika w snapshot), `gui_send.h` |
| `a8862bb` | `m6-menu-kontekstowe` | M6.4 | `track_actions.c`, `context_menu.c`, `track_menu_logic.c`, `list_drag.c`, `track_drag.c` (`ApollonTrackDrag`), `gui_send_uris` + `protocol_uri_batch`, mały toast |
| `26bdfef` | `m6-panel-kolejki` | M6.5 | `queue_model.c` (`ApollonQueue`), `queue_panel.c`, `queue_logic.c`, strażnik `queue_version`, `queue_remove` zakresem, `next` w `queue_list` |
| `8910b8c` | `m6-wyszukiwanie` | M6.6 | `search_all()` i tiery w `common/search.c`, `search_model.c`, `search_view.c`, `card_row.c`, karta playlisty wydzielona z `playlists_view.c` |
| `8072b8b` | `m6-m3u` | M6.7 | `common/m3u.c`, `client-gtk/playlist_io.c`, „poza biblioteką” w `playlist_read`, eksport w `playlist_view.c` |

### Decyzje projektowe, które zostają na dłużej

- **Playlisty trzymają URI, nie `track_id`.** Bez klucza obcego do `tracks`:
  skaner ich nie rusza, pozycja bez utworu jest niedostępna i wraca sama po
  skanie (z tym samym `playlist_items.id`). Tożsamość pozycji to
  `playlist_items.id` — ten sam utwór może być na playliście kilka razy.
- **Jedna reguła kanonicznych URI** (`common/uri.c`) dla folderów, skanera,
  `playlist_add`, `queue_add` / `queue_replace` i importu M3U; pisownię
  wielkości liter z biblioteki dokłada demon (`library_canonical_uris`).
- **Kontroler planuje zapis kolejki, nie zapisuje.** `persist()` oddaje kopię
  callbackiem `save`; zapis robi wątek `queue_store` z własnym połączeniem RW
  (zawartość 2 s po ostatniej zmianie, stan od razu, pozycja co 10 s).
- **Odtworzona kolejka jest „parked”** — dla reguł cyklu życia demona to nie
  jest granie, dopóki coś nie zagra (inaczej demon z `apollonctl` żyłby wiecznie).
- **Edycja kolejki z GUI liczy pozycje bezwzględne i wysyła `queue_version`.**
  Demon przy innej wersji odpowiada `conflict` i nic nie zmienia. Zmiana
  utworu nie zmienia ani wersji, ani pozycji, więc przeciąganie niesie
  (wersja, from, count) z chwili startu, a `queue_logic_drop` decyduje przy
  upuszczeniu.
- **Jedno menu, cel kopiowany przy otwarciu.** Widoki tylko opisują cel
  (`track_target`), akcje są w jednej grupie `track` na oknie
  (`track_actions.c`); recykling wiersza nie rusza otwartego menu.
- **Przeciąganie tylko własnym typem** `ApollonTrackDrag` (bez tekstu) — pola
  tekstowe i inne programy go nie przyjmują.
- **Długie listy URI w częściach** < 768 KiB (`gui_send_uris`,
  `protocol_uri_batch` wspólne z apollonctl); kolejność wyniku jak przy
  jednym poleceniu.
- **Wyszukiwanie w GUI czyta bazę samo** (`search_all`, jedna migawka), tiery
  w C na złożonych polach całego utworu; pamięć nazw i odsłuchań odświeżana
  po `PRAGMA data_version`. Ekran wyników to strona `view_stack`, nie filtr.
- **„Poza biblioteką” bez zmiany schematu** — pozycję spoza `tracks`, której
  plik istnieje, rozpoznaje `playlist_read` (sprawdzenie dysku w wątku
  roboczym). Tytuł z nazwy pliku (decyzja użytkownika: bez `#EXTINF` w bazie).

### Poprawki planów przez użytkownika

- **M6.3:** po pierwszej próbie ręcznej — nie działało przeciąganie ani
  zaznaczanie Shift/Ctrl; przyczyną było zaznaczanie GTK 4.18 przy puszczeniu
  przycisku (CLAUDE.md, „Playlisty w GUI”).
- **M6.4:** toasty o dodaniu do kolejki/playlisty mają być wyraźnie mniejsze
  (mały toast: tytuł 13 px).
- **M6.5:**
  - dwa panele boczne naraz: poniżej ~1180 px (treść ≥ 600 px) kolejka jest
    nakładką, drugi punkt przełamania w `window.ui`, test w `queue-panel`;
  - kolejka przy panelu otwartym z `gui.ini` pobierana dopiero po pierwszej
    klatce; `gui-startup-perf` z kolejką 10 000 bez pogorszenia startu;
  - mały toast, ale „Cofnij” z obszarem kliknięcia ≥ 32 px;
  - „Cofnij” także po usunięciu więcej niż jednego utworu.
- **M6.6:**
  - Enter w polu przy zapytaniu w toku: zapytanie od razu, a gra wynik
    pełnej frazy (numer zlecenia);
  - tier zapytań wielowyrazowych liczony na całym utworze („radiohead creep”,
    „creep radiohead”, „pink floyd” → wykonawca);
  - dopasowanie w środku słowa dopiero od 3 znaków;
  - otwarte wyniki odświeżają się po skanie i zmianie playlist bez utraty
    przewinięcia i fokusu.
- **M6.7:** pozycja spoza biblioteki z tytułem z nazwy pliku (bez migracji
  na `#EXTINF`).

### Błędy znalezione w trakcie pracy, które warto pamiętać

- **GTK 4.18 zmienia zaznaczenie wiersza przy PUSZCZENIU** przycisku, a
  `GtkDragSource` przejmuje sekwencję — stąd wspólny `list_drag.c`
  (zaznaczenie przeżywa start przeciągania).
- **`GtkSliceListModel::set_offset` zgłasza zmianę całości** — przebudowa
  wszystkich wierszy, a GTK 4.18 padał przy przewiniętej liście. Ogon kolejki
  to własny `ApollonQueueTail`.
- **`GtkPopoverMenu` z rodzicem w wierszu** ginął z recyklingiem — menu ma
  rodzica w oknie i jest odpinane w idle po „closed”; `track_actions_detach`
  w dispose okna (inaczej „Finalizing … still has children”).
- **`bm25` dla jednej litery** kosztował ok. 55 ms na 20 000 utworów —
  krótkie frazy idą przez FTS5 bez rankingu, najpierw trafienia w tytule.
- **`ApollonSquare` w karcie najlepszego wyniku** dawał ostrzeżenie GTK (min >
  naturalny rozmiar; fatalne w testach) — okładka ma stały rozmiar z CSS.
- **`g_signal_handlers_block_by_func` z wskaźnikiem funkcji** łamie
  `-Wpedantic`; używamy zapamiętanych id handlerów.
- **`strchr` z punktem kodowym > 127** obcina znak do bajtu („ż” U+017C → `|`)
  — nazwa pliku eksportu zamieniała polskie litery na `_`.
- **Okno miało już cel upuszczania plików** (folder do biblioteki) — import
  M3U korzysta z tego samego celu, zamiast dokładać drugi.

### Wydajność

| Pomiar (build-rel) | Wynik | Próg |
| --- | --- | --- |
| `queue-store-perf`: zapis 10 000 pozycji (najgorszy z 5) | 51,7 ms | 100 ms |
| `queue-store-perf`: start z 10 000 pozycjami (odczyt / do pierwszego statusu) | 3,2 ms / 6,9 ms | — |
| `search-perf`: `search_all`, 20 000 utworów, 50 000 odsłuchań, najgorsza mediana | 27,2 ms („wykonawca morze 12”) | 50 ms |
| `search-perf`: „a” / „łódź” / „rze” | 15,3 / 10,8 / 2,3 ms | 50 ms |
| `search-perf`: `search_warm` (pamięć nazw i odsłuchań) | 87,5 ms (raz, w tle) | — |

`gui-startup-perf` dostał wariant z panelem kolejki otwartym z `gui.ini`
i kolejką 10 000 (`APOLLON_STARTUP_TRACE_QUEUE`) — „gotowe” bez pogorszenia
względem M4.8, bo kolejka przychodzi po pierwszej klatce.

---

## 3. Środowisko i budowanie

Bez zmian względem M5. Nowe zmienne testów: `APOLLON_QUEUE_MEMORY=off`
(meson.build — testy dzielą `APOLLON_DB`, pamięć kolejki włączają tylko testy
`apollond-ipc` na własnej bazie).

---

## 4. Struktura repozytorium (nowe w M6)

| Plik | Rola |
| --- | --- |
| `common/uri.c` | kanoniczne ścieżki i URI `local:` |
| `common/playlist_read.c` | odczyt playlist dla GUI i apollonctl (mozaika, niedostępne, poza biblioteką) |
| `common/m3u.c` | odczyt i zapis M3U/M3U8 (kodowania, `#EXTINF`, ścieżki, nazwa pliku) |
| `common/search.c` (+`search_all`) | wyszukiwanie globalne z tierami i pamięcią nazw/odsłuchań |
| `daemon/queue_store.c` | wątek zapisu i odczytu kolejki (migracja 7) |
| `daemon/queue.c`, `controller.c` (+edycja) | wstawianie, „odtwórz następne”, usuwanie, przestawianie, `resync_next()`, `controller_restore` |
| `client-gtk/playlist_model.c` | `ApollonPlaylists` i pozycje strony, scalanie po id |
| `client-gtk/playlists_view.c`, `playlist_view.c`, `playlist_row.c`, `playlist_cover.c` | widok Playlisty, strona playlisty, wiersz, mozaika |
| `client-gtk/gui_send.c` | wysyłka poleceń z widoków (`gui_sender`), `gui_send_uris` w częściach |
| `client-gtk/track_actions.c`, `context_menu.c`, `track_menu_logic.c` | menu kontekstowe utworu i albumu |
| `client-gtk/list_drag.c`, `track_drag.c` | przeciąganie (`ApollonTrackDrag`), linia wstawienia, autoprzewijanie |
| `client-gtk/queue_model.c`, `queue_panel.c`, `queue_logic.c` | panel kolejki, edycja z `queue_version`, cofanie |
| `client-gtk/search_model.c`, `search_view.c`, `card_row.c` | wyszukiwanie: model (GTask, numer zlecenia), widok „Wyniki”, rząd kart |
| `client-gtk/playlist_io.c` | import/eksport M3U w GTask, import = `playlist_create` + `gui_send_uris` |

---

## 5. Specyfikacja modułów

### 5.1 Playlisty

- Pisze tylko demon: `db_playlist_*` w `daemon/db.c` przez polecenia
  `playlist_*` (`daemon/library.c`), każde w `BEGIN IMMEDIATE`; pod `db_lock`
  `playlists_changed` idzie **przed** odpowiedzią (version = licznik procesu).
- `position` 0…n−1 pilnuje `db.c` (indeks celowo bez `UNIQUE`).
- GUI: `ApollonPlaylists` (lista w GTask, jedno kolejne zlecenie) i pozycje
  strony scalane po id (te same obiekty, `notify::revision`). Przestawienie
  jest optymistyczne; dopóki są `playlist_move` bez odpowiedzi, wynik odczytu
  jest odkładany, błąd = odczyt od nowa.
- Pozycja niedostępna (brak w `tracks` i brak pliku) — wyszarzona, nie gra.
  Pozycja poza biblioteką (brak w `tracks`, plik jest) — tytuł z nazwy pliku,
  „Poza biblioteką”, gra.

### 5.2 Kolejka

- Edycja w `daemon/queue.c` i `controller.c`; po każdej zmianie
  `resync_next()` porównuje przygotowany następny utwór (gapless) z tym, co
  stoi za bieżącym. Usunięcie bieżącego: `close_track` przed `queue_remove`,
  potem start następnego.
- `queue_version` rośnie tylko przy zmianie zawartości; `queue_insert`,
  `queue_remove` (zakres `from`/`count`) i `queue_move` przyjmują wersję jako
  strażnika (`conflict`).
- Pamięć: start demona czyta kolejkę (`queue_store_new`) i woła
  `controller_restore` po otwarciu nakładki; kolejność końca:
  `controller_free` przed `queue_store_free`.
- GUI: jeden `ApollonQueue` (app.c) dla panelu i „Teraz odtwarzane”; cofnięcie
  usunięcia = `queue_insert` kawałków rosnąco z `next` (`queue_logic_undo_plan`).

### 5.3 Wyszukiwanie

- `search_all(s, phrase, limits, out)` — jedna transakcja odczytu; kandydaci
  utworów z FTS5 (fraza < 3 znaków bez `bm25`) i `instr()` (od 3 znaków);
  albumy i wykonawcy z pamięci złożonych nazw; playlisty po nazwie.
- Tier: EXACT (fraza = tytuł, „wykonawca tytuł”, „tytuł wykonawca”),
  WORD_PREFIX (każde słowo frazy początkiem słowa któregoś pola), INFIX.
  Kolejność: tier, odsłuchania, nazwa, id. Najlepszy wynik: tier, odsłuchania,
  remis wykonawca > album > utwór > playlista.
- GUI: `ApollonSearch` (GTask, numer zlecenia, wymienny runner dla testów),
  opóźnienie 100 ms w `GtkSearchEntry`. Okno: strona „search”, lista widoków
  bez zaznaczenia, Esc wraca do zapamiętanego widoku, `gui.ini` nigdy nie
  zapisuje „search”.

### 5.4 M3U

- Odczyt: BOM UTF-8 / UTF-16, poprawny UTF-8, inaczej CP1250; `#EXTINF`,
  `#PLAYLIST`; `\` to separator na każdym systemie; „\Muzyka\a.flac” bierze
  dysk pliku .m3u; http(s) i „C:plik” pomijane i liczone.
- Import: `m3u_import_file` → `playlist_create` (nazwa z `#PLAYLIST` albo
  pliku) → `playlist_add` w częściach; toast z podsumowaniem. Wejścia:
  przycisk w panelu i plik upuszczony na okno (wspólny cel z folderami).
- Eksport: okno „Ścieżki względne” (wybór pamiętany do końca sesji) → okno
  zapisu z nazwą z `m3u_file_name` → zapis w GTask; `#EXTINF` tylko dla
  utworów z biblioteki; ścieżka względna tylko przy wspólnym korzeniu.

### 5.5 Protokół

Nowe polecenia: `playlist_create`, `playlist_rename`,
`playlist_set_description`, `playlist_delete`, `playlist_add`,
`playlist_remove`, `playlist_move`, `queue_insert`, `queue_play_next`,
`queue_remove`, `queue_move`; zdarzenie `playlists_changed`; pole `next`
w `queue_list`; błąd `conflict`. Przykłady w PROTOCOL.md są wklejone do
`tests/test_protocol.c`.

---

## 6. Testy

Nowe i zmienione w M6:

| Test Mesona | Co sprawdza |
| --- | --- |
| `playlists` | `db_playlist_*`, odczyt, mozaika, kanoniczne URI, pozycje „poza biblioteką” |
| `db`, `scanner` | migracje 6 i 7; pozycje niedostępne i powrót po skanie |
| `protocol`, `apollond-ipc`, `integracja`, `controller` | nowe polecenia, kolejność zdarzeń, `conflict`, pamięć kolejki po restarcie demona |
| `queue-store` (+`queue-store-perf`) | zapis i odczyt kolejki, opóźnienia zapisu, 10 000 pozycji |
| `gapless` | gapless po `queue_move` / `queue_remove` |
| `apollonctl` | `playlist`, `queue insert/next/rm/mv`, „poza biblioteką” |
| `playlist-model`, `playlist-view` | scalanie po id, mozaika 0/1/4 albumy, niedostępne nie grają, przeciąganie → `playlist_move`, Alt+↑/↓, recykling wierszy |
| `gui-send`, `track-menu-logic`, `track-menu` | części < 768 KiB, pozycje menu w każdym miejscu, wiele zaznaczonych, duplikaty, przeciąganie na playlistę |
| `queue-logic`, `queue-panel` | przełączanie, szerokość/nakładka, indeksy po zmianie utworu w trakcie przeciągania, Wyczyść + Cofnij |
| `search` (+`search-perf`) | ranking, polskie znaki w obie strony, frazy wielowyrazowe, limity |
| `search-view` | Esc wraca z nietkniętym stosem, szybkie pisanie, Enter od razu, ↓/↑, menu, brak wyników, odświeżenie bez utraty fokusu |
| `m3u` | kodowania (UTF-8, BOM, CP1250 z „ąęł”, UTF-16), ścieżki, http, brakujące, zapis, pętla eksport → import, nazwy plików |
| `playlist-m3u` | import w oknie, toast, wiersz poza biblioteką gra, upuszczanie plików, okno eksportu, pętla eksport → import |
| `ui-text` | nowe teksty z liczebnikami |

Prawdziwego przeciągania myszą ani okien `GtkFileDialog` testy nie zrobią
(OLE `DoDragDrop` czyta fizyczny przycisk); testy emitują „prepare” / „drop”
i wołają funkcje uruchamiane po wyborze pliku.

---

## 7. Czego nie sprawdzono i znane ograniczenia

**Do sprawdzenia ręcznie przez użytkownika** (listy z kroków):

- przeciąganie myszą w playliście, panelu kolejki i z wyników wyszukiwania
  (także na playlistę w panelu i do kolejki);
- plik .m3u przeciągnięty z Eksploratora (OLE), prawdziwe stare .m3u
  z Winampa/foobar2000 w CP1250, otwarcie eksportu w innym odtwarzaczu;
- wygląd: karta „Najlepszy wynik”, rzędy kart przy zwężaniu, mały toast
  z „Cofnij”, wiersz „Poza biblioteką”;
- kolejka po restarcie demona z prawdziwą kartą dźwiękową (pauza na
  zapamiętanym miejscu).

**Nigdy nie uruchomione:** warstwa `platform/posix/` (nadal nie kompilowana),
ekran HiDPI > 2×.

**Znane ograniczenia:**

- Adresy http(s) z M3U nie są importowane (strumienie — razem z M9).
- Ścieżki UNC (`\\serwer\udział`) nie działają: `uri_path_normalize` skleja
  podwójny ukośnik (ta sama reguła co foldery biblioteki).
- `apollonctl` nie ma importu ani eksportu M3U.
- Wybór „Ścieżki względne” nie jest zapisywany w `gui.ini`.
- Losowo i Powtarzaj nadal nieaktywne (tryby demona — później).

---

## 8. Stan gita

- Gałęzie `m6-playlisty` → `m6-kolejka` → `m6-playlisty-gui` →
  `m6-menu-kontekstowe` → `m6-panel-kolejki` → `m6-wyszukiwanie` → `m6-m3u`
  tworzą liniową historię od M5. Po zamknięciu cyklu `main` przesunięty
  (fast-forward) na koniec M6 i wypchnięty na `origin`.
- Commity po polsku, `M6.x: opis`, ze stopką `Co-Authored-By`.

---

## 9. Co dalej: M7 — motywy i dopracowany wygląd

Kroki z `ROADMAP.md`:
1. System motywów: pliki CSS w `%APPDATA%\apollon\themes\`, wybór
   w ustawieniach, przeładowanie bez restartu.
2. Kolor akcentu z okładki albumu (kolor dominujący, kontrola kontrastu).
3. Rozmyta okładka jako tło „Teraz odtwarzane”.
4. Animacje przejść między widokami i efekty najechania.
5. Wbudowane motywy: ciemny, jasny, czarny OLED.
6. Okno ustawień libadwaita.

Co z obecnego kodu ma znaczenie dla M7:

- **Akcent zmienia wyłącznie `client-gtk/theme.c`** (`gui_theme_set_dynamic`,
  dostawca APPLICATION+1 z `:root { --accent; --glow-2 }`). Nowe widżety M6
  (karty wyników, mały toast, linia wstawienia, `.drop-target`, wiersze
  „poza biblioteką”) biorą kolory ze zmiennych palety, więc pójdą za motywem
  i akcentem — pod warunkiem że motywy nadpisują te same zmienne `:root`.
- **Poświata** (`glow.c`) ma już dwie warstwy i przenikanie 600 ms — M7
  zamrozi kolory starej warstwy. Rozmytą okładkę liczyć raz na utwór, nie
  filtrem w każdej klatce (CLAUDE.md, „Płynność GUI”).
- **Animacje mierzyć, nie zakładać:** `transform` w `@keyframes` wymusza
  rozmieszczenie (w `GtkColumnView` — wszystkich wierszy); przełączanie widoków
  w panelu jest dziś celowo bez przenikania. `gui-frames-perf` przed i po.
- **Ustawienia** są dziś w `gui.ini` (`[window]`, `[player]`, `[mini]`,
  `[notifications]`, panel kolejki). Okno ustawień pisze przez
  `gui_settings_*` z zapisem scalającym (load → swoje pola → save), jak
  dwa okna dziś. Dobry kandydat do ustawień: wybór „Ścieżki względne”
  eksportu M3U.
