# apollon — raport z cyklu M5 i aktualna specyfikacja techniczna

[English](M5%20cycle.md) · **Polski**

Stan na 2026-12-11, commit `36d2b52` (M5.3), gałąź `m5-powiadomienia`
(jeszcze nie scalona do `main`).

Ten dokument opisuje, **co faktycznie jest w repozytorium** po zamknięciu M5:
jak przebiegła praca, jak zbudowane są nowe części, co jest przetestowane, a co
nie. Uzupełnia `docs/M4 cycle.md` i wcześniejsze raporty; tu są tylko zmiany
i nowe moduły. Wygląd rozstrzyga `docs/DESIGN.md`, protokół `docs/PROTOCOL.md`,
bazę `docs/DATABASE.md`, plan `docs/ROADMAP.md`, zasady i pułapki `CLAUDE.md`.

---

## 1. Stan w skrócie

| | |
| --- | --- |
| Zrobione | M0 (4/4), M1 (6/6), M2 (7/7), M3 (6/6), M4 (6/6), M5 (4/4 kroków w 3 commitach) |
| Następny krok | M6 — playlisty, kolejka i wyszukiwanie |
| Build | zero ostrzeżeń przy `-Wall -Wextra -Wpedantic -Werror` (build i build-rel) |
| Testy | 51/51 OK pod ASan + UBSan; suite `perf` ma 5 testów (z M5 mierzony `gui-startup-perf`) |
| Kod | 288 plików w repozytorium, ok. 59 900 linii C (z testami); M5 to +5 900 linii C w 58 plikach (+6 900 linii w 82 plikach razem z UI, CSS, tłumaczeniami i dokumentami) |
| GUI | ok. 15 600 linii C w `client-gtk/` |
| Schemat bazy | bez zmian (wersja 5) |
| Nowe zależności | brak — WinRT przez nagłówki i biblioteki toolchainu mingw-w64 (`runtimeobject`, `shcore`) |

Co doszło w M5:

- **Nakładka multimediów Windows (SMTC)** — tytuł, wykonawca, album, okładka
  512 i pasek czasu w nakładce głośności (Win+A, klawisz głośności). Prowadzi ją
  **demon**, więc działa przy zamkniętym oknie i przy samym miniodtwarzaczu.
- **Klawisze multimedialne** (odtwórz/pauza, następny, poprzedni) — Windows
  kieruje je do sesji SMTC; bez hooków i `RegisterHotKey`.
- **VERSIONINFO i ikona** we wszystkich trzech exe (część z M10 przeniesiona
  tu, bo nakładka bierze nazwę i ikonę z zasobów exe).
- **Miniodtwarzacz** `apollon --mini` — drugie okno procesu apollon 380×140
  według `mini.png`: okładka, tytuł, wykonawca, poprzedni/odtwórz/następny,
  pasek postępu, przyciski na najechaniu (zawsze na wierzchu, pełne okno,
  zamknij). Ctrl+M i przycisk paska przełączają okna; pozycja i „zawsze na
  wierzchu” w `gui.ini`.
- **Powiadomienie przy zmianie utworu** — toast Windows z tytułem,
  „wykonawca · album” i okładką, tylko gdy apollon nie ma fokusu i utworu nie
  zmieniło kliknięcie w apollonie. Kliknięcie toastu przywraca okno.
- **GUI z katalogu build znajduje demona** bez `--apollond` (`../daemon/`).

Ostatni pełny przebieg:

```
$ meson test -C build --print-errorlogs
...
42/51 apollon / player-bar            OK               3.08s
43/51 apollon / mini-window           OK               4.80s
44/51 apollon / now-view              OK               3.76s
...
Ok:                51
Fail:              0
```

---

## 2. Przebieg cyklu

Tor kroku bez zmian: gałąź → plan (zatwierdzany przez użytkownika z poprawkami)
→ implementacja → `meson test` → sprawdzenie ręczne → `/code-review` → poprawki
od razu → commit na polecenie → nowa gałąź od poprzedniej. Gałęzie tworzą jedną
liniową historię od `main` (M4).

| Commit | Gałąź | Krok ROADMAP | Co doszło |
| --- | --- | --- | --- |
| `a10d46f` | `m5-smtc` | M5.1 + M5.2 | `platform/media_session.h` (SMTC przez surowe WinRT w C), `daemon/media_logic.c`, `daemon/media_link.c`, `library_track_meta`, VERSIONINFO i ikona (`tools/make_icon.py`), `tools/smtc_smoke`, `queue_replace` zawsze z `track_changed` |
| `a796ce5` | `m5-mini` | M5.3 | `ApollonMiniWindow`, `--mini` i prośba „mini” w jednej kopii, `platform_window_place_corner`, `[mini]` w `gui.ini` z zapisem scalającym, opis utworu w `library_query_track_detail`, `find_apollond` szuka `../daemon/` |
| `36d2b52` | `m5-powiadomienia` | M5.4 | `platform/notify.h` (toast WinRT w C), `notify_logic.c`, `track_notify.c`, `track_detail.c`, `[notifications]` w `gui.ini`, `tools/toast_smoke` |

Numeracja commitów (M5.1–M5.3) jest przesunięta względem ROADMAP o jeden, bo
klawisze multimedialne (pkt 1) okazały się częścią SMTC (pkt 2).

### Decyzje projektowe, które zostają na dłużej

- **WinRT w czystym C.** Nagłówki mingw-w64 (`windows.media.h`,
  `windows.ui.notifications.h`, `windows.data.xml.dom.h`, `windows.foundation.h`)
  mają interfejsy C (`lpVtbl`), więc nie potrzeba C++ ani nowych zależności.
  Delegaty zdarzeń (przyciski SMTC, kliknięcie toastu) to małe obiekty COM w C
  z `IAgileObject`; trzymają referencję do „węzła” (hub z SRWLOCK i flagą
  `closed`), nie do właściciela — WinRT może zwolnić delegat po `*_free()`.
- **SMTC w demonie, powiadomienia w GUI.** Nakładka musi działać bez okna
  (demon gra też przy samym `apollonctl`), a powiadomienie jest funkcją
  interfejsu i zależy od fokusu okien.
- **Proces nie ustawia AppUserModelID.** Nakładka SMTC bierze nazwę i ikonę
  z VERSIONINFO exe. Toast potrzebuje AUMID tylko jako argumentu
  `CreateToastNotifierWithId`, zarejestrowanego w HKCU. (Od M12.5 proces GUI
  ustawia go sobie dla paska zadań i listy skoków; demon dalej nie.)
- **Miniodtwarzacz to drugie okno tego samego procesu**, nie osobny klient:
  wspólne połączenie IPC, wspólna `cover_cache`, ta sama logika sterowania
  (`ApollonPlaybackControls`). GUI jest dla demona jednym klientem persistent
  niezależnie od liczby okien.
- **`--mini` nie czyta biblioteki.** `ApollonLibrary` ładuje się przy pierwszym
  głównym oknie (`library_loaded`); mini czyta opis jednego utworu sam.
- **„Czy pokazać powiadomienie” bez progów czasu.** PROTOCOL.md gwarantuje, że
  zdarzenia wywołane poleceniem przychodzą przed odpowiedzią na nie, więc
  `track_changed` w czasie, gdy polecenie z GUI czeka na odpowiedź, jest
  skutkiem kliknięcia.

### Poprawki planów przez użytkownika

- **M5.1:**
  - Callback przycisku SMTC tylko dopisuje do kolejki `media_link` i wraca. Polecenie do kontrolera wysyła wątek linku. Test: przycisk w trakcie `media_link_stop` bez zakleszczenia.
  - `tools/smtc_smoke` do prób ręcznych.
  - Osobny opis VERSIONINFO dla `apollonctl` („apollon (wiersz poleceń)”).
  - Ręcznie sprawdzić, czy pasek czasu w nakładce płynie między aktualizacjami co 5 s.
- **M5.2:**
  - Pierwsze otwarcie mini w prawym dolnym rogu obszaru roboczego monitora z głównym oknem (`platform_window_place_corner`).
  - Pasek postępu: tor 3 px, ale obszar kliknięcia ≥ 16 px; gałka tylko na najechaniu.
  - Tooltip i etykieta „Zamknij” zależne od tego, czy główne okno jest widoczne.
  - Tooltipy nad oknem „zawsze na wierzchu” — na listę do sprawdzenia ręcznego.
- **M5.3:**
  - Wybór rejestracji AUMID: opcja (a), przy pierwszym powiadomieniu, spośród (a), (b) tylko instalator i (c) dymek `Shell_NotifyIcon`.
  - Kliknięcie toastu przywraca ostatnio używane okno.
  - `ExpirationTime` = długość utworu + 1 min.
  - Komendy `reg delete` w CLAUDE.md.

### Błędy znalezione w trakcie pracy, które warto pamiętać

- **`queue_replace` bez `track_changed`** (przegląd M5.1). „Odtwórz album” przy
  tym samym indeksie (album A od 1. utworu → album B od 1. utworu) dawał tylko
  `queue_changed`. Nakładka i pasek zostawały przy starym tytule. Kontroler
  wysyła teraz `track_changed` po każdym `queue_replace`.
- **`g_application_run` na Windowsie ignoruje argv** i czyta wiersz poleceń
  procesu. Test `mini-window` dostaje ścieżki zmiennymi `APOLLON_TEST_*`
  i opcje przez `apollon_app_set_options`.
- **AdwApplicationWindow ma domyślny size request 360×200** — mini zeruje
  go w `.ui`, inaczej okno miało 200 px wysokości.
- **`:focus-within` włącza się od fokusu startowego okna** (bez klawiatury),
  więc przyciski mini były widoczne od razu. Krycie idzie z `:focus-visible`
  na każdym przycisku.
- **`gtk_widget_get_height` nie liczy paddingu** — obszar kliknięcia paska
  postępu test mierzy `gtk_widget_compute_bounds`.
- **GUI z katalogu build nie znajdowało demona** (`client-gtk/` i `daemon/`
  to różne katalogi) — `find_apollond` szuka też `../daemon/`.
- **GNotification z GLib 2.86 na Windowsie to zaślepka.** `GWin32NotificationBackend`
  nic nie wysyła — DLL nie importuje WinRT ani `Shell_NotifyIcon`.

### Wydajność

Start GUI (`gui-startup-perf`, build-rel, mediana „gotowe”):

| | główne okno | `--mini` |
| --- | --- | --- |
| zimny demon | 2470 ms | 1764 ms |
| ciepły demon | 2515 ms | 1937 ms |

`--mini` jest ok. 0,6–0,7 s szybszy, bo nie czyta biblioteki ani nie buduje
widoków. Pozostałych testów `perf` M5 nie dotyka (bez zmian w listach i
widokach).

---

## 3. Środowisko i budowanie

Bez zmian względem M4 poza:

- `platform/win32/apollon.rc.in` + `apollon.ico` → zasoby każdego exe
  (`llvm-windres --codepage=65001`; `#pragma code_page` jest pomijane).
- Ikona po zmianie `data/icons/apollon.svg`: `python tools/make_icon.py`
  (`rsvg-convert` z clang64).
- `apollon.ico` jest kopiowane obok `apollon.exe` (IconUri powiadomień).
- Narzędzia prób ręcznych w `tools/`: `smtc_smoke.exe`, `toast_smoke.exe`.

---

## 4. Struktura repozytorium (nowe w M5)

| Plik | Rola |
| --- | --- |
| `platform/media_session.h`, `win32/media_session.c`, `posix/media_session.c` | SMTC: ukryte okno najwyższego poziomu + `ISystemMediaTransportControlsInterop::GetForWindow`, własny wątek (MTA), skrzynka zmian |
| `platform/notify.h`, `win32/notify.c`, `posix/notify.c` | toasty: rejestracja AUMID w HKCU, własny wątek (MTA), „ostatnie wygrywa”, tag + grupa, wygasanie, delegat `Activated` |
| `platform/window.h` (+`place_corner`) | położenie okna przez HWND, „zawsze na wierzchu”, ucinanie marginesu CSD |
| `platform/single_instance.h` | prośby „activate” / „mini” od drugiej kopii |
| `platform/win32/apollon.rc.in`, `apollon.ico` | VERSIONINFO i ikona |
| `daemon/media_logic.c` | czysta logika: zdarzenia → stan/utwór/pozycja nakładki, przyciski → polecenia |
| `daemon/media_link.c` | wątek łączący kontroler z sesją SMTC: tagi i okładka przez `library_track_meta` |
| `client-gtk/mini_window.c`, `data/mini_window.ui` | miniodtwarzacz |
| `client-gtk/notify_logic.c` | kiedy pokazać powiadomienie (bez GTK) |
| `client-gtk/track_notify.c` | treść i wysyłka powiadomienia |
| `client-gtk/track_detail.c` | opis utworu z bazy w GTask, jedno zlecenie na gniazdo (mini i powiadomienia) |
| `tools/smtc_smoke.c`, `tools/toast_smoke.c`, `tools/make_icon.py` | próby ręczne, ikona |

---

## 5. Specyfikacja modułów

### 5.1 Nakładka multimediów (demon)

- `media_link` subskrybuje zdarzenia kontrolera. Przy zmianie utworu czyta tagi
  i okładkę 512 (`library_track_meta`) we własnym wątku i ustawia sesję.
  Plik spoza biblioteki: tytuł z nazwy pliku, bez okładki.
- Pozycja idzie do nakładki rzadko: przy zmianie utworu, pauzie, seek
  (skok > 1,5 s) i co 5 s w stanie „gra” (`MEDIA_LOGIC_TIMELINE_INTERVAL_MS`).
- Przycisk z nakładki albo klawisz multimedialny przychodzi z puli wątków
  WinRT, trafia do kolejki linku, a wątek linku woła `controller_command`.
- Przy `--output null` (wszystkie testy) nakładki nie ma.
- Kolejność końca w `main`: `media_link_stop` → `controller_free` →
  `media_link_free` → … `library_free`.

### 5.2 Miniodtwarzacz (GUI)

- `app.c` trzyma słabe wskaźniki `main_win` i `mini`. Akcje:
  - `app.toggle-mini` (Ctrl+M) — kierunek według aktywnego okna;
  - `app.show-main`.
- Główne → mini: główne zapisuje `gui.ini` i się chowa. Zamknięcie mini przy
  schowanym głównym niszczy oba (koniec procesu). Zamknięcie głównego przy
  mini nie rusza połączenia IPC.
- `gui.ini` piszą dwa okna. `gui_settings_save_main` i `gui_settings_save_mini`
  robią load → swoje pola → save.
- Opis utworu w mini: `library_query_track_detail` daje tytuł, wykonawcę,
  album i okładkę (utworu, a bez niej albumu).

### 5.3 Powiadomienia (GUI)

- **`notify_logic`** — stan: ostatni utwór (`queue_index`, `uri`), `pending`,
  licznik poleceń lokalnych w toku, `synced`.
  - Pokazuje, gdy utwór się zmienił, gra i żadne okno nie ma fokusu.
  - Zmiana na pauzie albo przy zatrzymaniu czeka na `state_changed → playing`.
  - Status po połączeniu ustawia stan wyjściowy bez powiadomienia.
  - Ten sam klucz to uzupełnienie danych, nie zmiana.
- **Polecenia lokalne** (odtwórz/pauza/następny/poprzedni/pozycja kolejki,
  `queue_replace`) idą przez `send_local` w `app.c`, które prowadzi licznik.
  `ipc_async` woła odpowiedź dokładnie raz, także przy zerwanym połączeniu.
- **`track_notify`**:
  - opis z bazy przez `track_detail`, nowsze żądanie unieważnia starsze;
  - druga linia z `ui_text_now_subtitle`;
  - okładka `<covers>/<hash>_256.jpg` (`cover_cache_path`), jeśli plik istnieje;
  - `expire_ms` = długość + 60 s (nieznana: 10 min).
  - Notifier systemu powstaje przy pierwszym pokazaniu.
- **Rejestracja (opcja a):**
  - klucz `HKCU\Software\Classes\AppUserModelId\io.github.sp3c_trum.Apollon`,
    `DisplayName` = „apollon”, `IconUri` = `apollon.ico` obok exe;
  - wartości są zapisywane tylko, gdy się różnią;
  - Windows sam dokłada `…\Notifications\Settings\<AUMID>`.
- **Kliknięcie toastu:** delegat `Activated` → `g_idle_add` → okno z
  `last_active` (mini) albo `show_main`.
- **Ustawienie:** `[notifications] enabled` w `gui.ini`; w strukturze
  `notifications_off`, więc zero oznacza „włączone”.
  `APOLLON_NOTIFICATIONS=off` wyłącza wszystko (testy GUI).

### 5.4 Protokół

Bez nowych poleceń i zdarzeń. Jedna zmiana zachowania: `queue_replace` zawsze
daje `track_changed` (PROTOCOL.md, testy zdarzeń).

---

## 6. Testy

Nowe i zmienione w M5:

| Test Mesona | Co sprawdza |
| --- | --- |
| `media-logic` | zdarzenia → stan/utwór/pozycja nakładki (rzadkie aktualizacje, skoki), przyciski → polecenia; bez prawdziwego SMTC |
| `media-link` | wątek linku z wstrzykniętą sesją: tagi i okładka z bazy, plik spoza biblioteki, przycisk w trakcie `media_link_stop` bez zakleszczenia |
| `controller`, `db` | + `track_changed` po `queue_replace` przy tym samym indeksie, `cover_hash` w `db_track_info` |
| `mini-window` | prawdziwy demon + oba okna: róg ekranu, etykiety i tooltipy (także „Zamknij” zależne od stanu), obszar paska ≥ 16 px, jeden odczyt opisu, przypięcie w `gui.ini`, przełączanie, zamknięcie głównego przy mini (IPC zostaje), zamknięcie mini kończy proces i demona |
| `single-instance` | + prośba „mini” |
| `gui-settings` | + `[mini]` z zapisem scalającym, `[notifications] enabled` (domyślnie włączone, przetrwa zapisy obu okien, śmieci = włączone) |
| `library-query` | + tytuł, wykonawca, album i okładka (utworu → albumu) w opisie utworu |
| `notify-logic` | fokus, polecenia z GUI w toku, klawisz multimedialny, wyłączenie, ponowne połączenie, uzupełnienie danych, koniec kolejki, pauza i zatrzymanie, brak pokazywania wstecz |
| `player-bar` | + przycisk „Miniodtwarzacz” |
| suite `perf`: `gui-startup-perf` | + warianty `--mini` (zimny i ciepły demon) |

Prawdziwych nakładki i toastów `meson test` nie dotyka. Do tego są
`smtc_smoke` i `toast_smoke`, a historię toastów czyta PowerShell
(`ToastNotificationManager.History.GetHistory(...)`).

Próba całości powiadomień (ręczny skrypt, build-rel):
- **izolacja:** demon z `--output null`, GUI `--mini` z osobnym kanałem
  i konfiguracją, utwory z `apollonctl`;
- **okno z fokusem:** brak toastów (dziennik `G_MESSAGES_DEBUG=all`:
  „fokus 1, pokaż 0”);
- **okno zminimalizowane:**
  - toast przy starcie grania i przy automatycznym przejściu;
  - w historii jeden wpis z tagiem `track`, wygasanie = długość + 1 min;
  - brak toastu na końcu kolejki.

---

## 7. Czego nie sprawdzono i znane ograniczenia

**Do sprawdzenia ręcznie przez użytkownika** (listy z kroków):

- **Nakładka SMTC:**
  - okładka, tytuł i album;
  - czy pasek czasu płynie między aktualizacjami co 5 s;
  - klawisze multimedialne przy fokusie w oknie apollon (GDK 4.18 nie
    przepuszcza `WM_KEYDOWN` do `DefWindowProc`).
- **Mini:**
  - wygląd na tle makiety;
  - przeciąganie;
  - tooltipy nad oknem „zawsze na wierzchu”;
  - pierwsze otwarcie na drugim monitorze;
  - pozycja po odłączeniu monitora.
- **Toasty:**
  - widok okładki ze ścieżki z „ł”, nagłówek z ikoną;
  - kliknięcie przywracające okno;
  - zachowanie przy powiadomieniach apollona wyłączonych w Ustawieniach Windows.

**Nigdy nie uruchomione:** warstwa `platform/posix/` (nadal nie kompilowana;
MPRIS i GNotification później), ekran HiDPI > 2×.

**Znane ograniczenia:**

- Kliknięcie toastu przy zamkniętym apollonie nic nie robi (bez COM
  activatora i protokołu — zaakceptowane).
- Klucze rejestru powiadomień zostają po usunięciu programu, dopóki nie
  usunie ich deinstalator M10 albo `reg delete` (CLAUDE.md).
- Przełącznik powiadomień w ustawieniach — M7 (dziś tylko `gui.ini`).
- Mini nie ma głośności ani długości utworu (zgodnie z makietą).
- Losowo i Powtarzaj nadal nieaktywne (tryby demona — później), kolejka bez
  przestawiania (M6.4).

---

## 8. Stan gita

- Gałęzie `m5-smtc` → `m5-mini` → `m5-powiadomienia` tworzą liniową historię
  od `main` (M4 + README). `main` nie zawiera jeszcze M5 — scalenie
  (fast-forward) i wypchnięcie na `origin` czekają na decyzję użytkownika.
- Commity po polsku, `M5.x: opis`, ze stopką `Co-Authored-By`.

---

## 9. Co dalej: M6 — playlisty, kolejka i wyszukiwanie

Kroki z `ROADMAP.md`:
1. Playlisty w bazie i IPC.
2. Widok playlisty z mozaiką okładek i przestawianiem.
3. Menu kontekstowe (dodaj do playlisty, odtwórz następne, dodaj do kolejki).
4. Przestawialna kolejka.
5. Globalne wyszukiwanie ze skrótem.
6. Import i eksport M3U.

Co z obecnego kodu ma znaczenie dla M6:

- **Zmiana schematu = nowa migracja** w `daemon/db.c` (wersja 6) + DATABASE.md
  + `test_db.c`. Pisze wyłącznie demon; GUI czyta przez `common/library_query.c`.
  `SEARCH_SCHEMA_VERSION` musi nadążać za `DB_SCHEMA_VERSION`.
- **Nowe polecenia kolejki** (przestaw, usuń, wstaw po bieżącym) zmieniają
  `queue_version` i kolejność zdarzeń. Trzeba poprawić PROTOCOL.md,
  `test_protocol.c` (przykłady dosłownie) i testy zdarzeń (controller,
  apollond-ipc, integracja).
- **Polecenia z GUI zmieniające utwór** muszą iść przez `send_local` w `app.c`,
  inaczej dadzą powiadomienie systemowe.
- **Kolejka w GUI** to `ApollonQueueTail` + `queue_fetch` (jedno `queue_list`
  naraz, tylko przy otwartym widoku). Przestawianie przeciąganiem powinno
  zachować wspólny początek listy (bez przebudowy wszystkich wierszy).
- **Wyszukiwanie**: `common/search.c` (FTS5, `search_fold`) jest gotowe po
  stronie odczytu; `apollonctl search` i `play --search` już go używają.
