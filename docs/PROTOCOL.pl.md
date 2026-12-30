# apollon — protokół IPC

[English](PROTOCOL.md) · **Polski**

Wersja protokołu: **1**. Implementacja kodeka: `common/protocol.h`, `common/protocol.c`.
Testy: `tests/test_protocol.c` (przykłady z tego dokumentu są tam wklejone dosłownie —
zmieniając dokument, zmień też test).

Protokół łączy demona `apollond` z klientami (`apollon`, miniodtwarzacz, `apollonctl`).
Jest taki sam na każdym systemie; różni się tylko transport, który należy do
warstwy `platform/` (`platform/ipc.h`):

- Windows: named pipe `\\.\pipe\apollon-<nazwa użytkownika>`, dostępny wyłącznie
  dla użytkownika, który uruchomił demona; połączenia z sieci są odrzucane.
- Linux: gniazdo Unix (jeszcze nie zaimplementowane).

Pod jedną nazwą działa jeden demon. Drugi `apollond` wypisuje
`apollond: już działa (…)` i kończy się kodem 3.

## 1. Ramkowanie

- Jedna wiadomość to jeden obiekt JSON w jednej linii, w UTF-8, zakończony `\n`.
  `\r` tuż przed `\n` jest tolerowane. Puste linie są pomijane.
- W środku wiadomości nie ma znaku nowej linii (w napisach JSON jest on zapisywany jako `\n`
  w postaci ucieczki).
- **Limit linii: 1 MiB (1 048 576 bajtów) razem z `\n`.** Dłuższa linia jest w całości
  odrzucana aż do najbliższego `\n`; nadawca dostaje odpowiedź z błędem `too_long`
  i `"id":null`, a połączenie działa dalej.
- **Klient dzieli duże `queue_add` na kilka wiadomości**, tak żeby żadna nie przekroczyła
  limitu. Kolejność wiadomości na jednym połączeniu jest zachowana, więc kolejność
  utworów też.
- JSON jest ścisły: bez komentarzy, przecinków końcowych, `NaN` ani `Infinity`.
  Niepoprawny UTF-8 to błąd `parse_error`.
- Uszkodzona wiadomość nigdy nie zrywa połączenia i nigdy nie zatrzymuje demona — zawsze
  kończy się odpowiedzią z błędem.

## 2. Trzy rodzaje wiadomości

| Rodzaj | Kierunek | Kształt | Rozpoznawany po polu |
| --- | --- | --- | --- |
| polecenie | klient → demon | `{"id":N,"cmd":"...","args":{...}}` | `cmd` |
| odpowiedź | demon → klient | `{"id":N,"ok":true,"result":{...}}` albo `{"id":N,"ok":false,"error":{...}}` | `ok` |
| zdarzenie | demon → klient | `{"event":"...",...}` — bez `id` | `event` |

- `id` to liczba całkowita od 0 do 2^53−1, wybierana przez klienta. Odpowiedź niesie to
  samo `id`. Demon nie sprawdza, czy `id` się powtarzają.
- `args` wolno pominąć, gdy polecenie nie ma argumentów. Jeśli jest, musi być obiektem.
- `result` jest pomijane, gdy polecenie nic nie zwraca.
- Gdy `id` polecenia nie dało się odczytać (uszkodzony JSON, za długa linia), odpowiedź ma
  `"id":null`.
- **Nieznane pola są ignorowane** — tak protokół rośnie bez zmiany wersji. Gdy klucz się
  powtarza, liczy się jego pierwsze wystąpienie.
- Na każde polecenie przypada dokładnie jedna odpowiedź. Odpowiedzi na jednym połączeniu
  wracają w kolejności poleceń; zdarzenia mogą pojawić się między nimi.

Wszystkie liczby w protokole są całkowite. Czas jest w milisekundach, głośność w skali 0–100.

## 3. Utwory: URI

Utwór jest wskazywany przez URI z prefiksem źródła (model z `docs/SPEC.md`,
„Model danych i źródła muzyki”):

```
local:C:/Muzyka/Łąka/żółw.flac
subsonic:serwer/id            (w przyszłości)
```

- Postać: `schemat:reszta`. Schemat pasuje do `[a-z][a-z0-9+.-]*`, reszta jest niepusta.
- Nie ma kodowania procentowego: reszta to surowy UTF-8.
- W źródle `local` reszta to bezwzględna ścieżka pliku z separatorem `/`. Ścieżki
  względne rozwija klient, zanim zbuduje URI — demon ma inny katalog roboczy.
- Kodek sprawdza tylko kształt. Czy schemat jest obsługiwany i czy plik istnieje,
  rozstrzyga demon (błędy `bad_args`, `not_found`). Uwaga: `c:/plik.flac` wygląda dla
  kodeka jak URI o schemacie `c`; odrzuci je dopiero demon.

`protocol_uri_from_path()` zamienia ścieżkę na URI `local:`, `protocol_uri_to_path()`
wyciąga ścieżkę z powrotem.

**Postać kanoniczna.** Demon sprowadza każdy URI `local:` z `queue_add`, `queue_replace`,
`queue_insert`, `queue_play_next` i `playlist_add` do tej samej postaci, w jakiej skaner zapisuje utwory biblioteki
(`uri_normalize()` z `common/uri.h`, tak samo jak ścieżki folderów w `DATABASE.md`):

- ścieżka bezwzględna (względna → `bad_args`), separator `/`, bez `.`, `..`
  i podwójnych `/`, bez końcowego `/` poza korzeniem, wielka litera dysku;
- na systemie bez rozróżniania wielkości liter (Windows): jeśli w bibliotece jest utwór,
  którego URI różni się tylko wielkością liter, demon bierze jego pisownię. Bez takiego
  utworu zostaje pisownia podana przez klienta.

`local:c:\Muzyka\.\a.flac` i `local:C:/muzyka/a.flac` trafiają więc do kolejki, historii
i playlisty jako `local:C:/Muzyka/a.flac`, gdy tak zapisał go skaner. Inne schematy idą
bez zmian. Odpowiedzi i zdarzenia (`queue_list`, `track_changed`) niosą postać
kanoniczną, nie tę z polecenia.

Obiekt `track` opisuje utwór w odpowiedziach i zdarzeniach:

| Pole | Typ | Znaczenie |
| --- | --- | --- |
| `uri` | napis | URI utworu |
| `duration_ms` | liczba | czas trwania; −1 = nieznany |
| `sample_rate` | liczba | Hz |
| `channels` | liczba | liczba kanałów |
| `bits_per_sample` | liczba | 0 dla kodeków stratnych |
| `codec` | napis | `"flac"`, `"mp3"` |
| `replaygain_db` | liczba albo `null` | zastosowane wzmocnienie w dB, już po ograniczeniu poziomem szczytowym; `null` = wyrównywanie wyłączone albo utwór jeszcze nieotwarty |
| `replaygain_mode` | napis albo `null` | z którego tagu: `"track"` albo `"album"`; `null` przy liczbie w `replaygain_db` = plik bez tagów |

Klient przyjmuje brak dwóch ostatnich pól (starszy demon) jak `null`.

Tytuł, wykonawcę i album klient bierze z biblioteki po `uri` (`DATABASE.md`), a dla
utworów kolejki — z `queue_list`.

## 4. Powitanie, role i zdarzenia

Pierwszą wiadomością klienta jest `hello`. Każde inne polecenie przed nim kończy się
błędem `hello_required`, a drugie `hello` na tym samym połączeniu — błędem `bad_state`.

```
{"id":1,"cmd":"hello","args":{"protocol":1,"role":"persistent","client":"apollon"}}
{"id":1,"ok":true,"result":{"protocol":1,"server":"0.1.0","events":true}}
```

| Argument | Typ | Znaczenie |
| --- | --- | --- |
| `protocol` | liczba | wersja protokołu, którą mówi klient |
| `role` | napis | `"persistent"` albo `"transient"` |
| `events` | bool, opcjonalny | czy klient chce dostawać zdarzenia |
| `client` | napis, opcjonalny | nazwa klienta, tylko do logów |

**Rola decyduje wyłącznie o cyklu życia demona.** Klient `persistent` (GUI,
miniodtwarzacz) podtrzymuje demona, klient `transient` (`apollonctl`) nie. Demon kończy
pracę, gdy:

1. dostał polecenie `quit` — zawsze, niezależnie od podłączonych klientów;
2. rozłączył się ostatni klient `persistent`;
3. nigdy nie było klienta `persistent`, a odtwarzanie się zatrzymało (koniec kolejki
   albo `stop`; pauza nie jest zatrzymaniem, chyba że zrobił ją wyłącznik czasowy);
4. przez 10 minut nie było żadnego połączenia ani odtwarzania
   (`apollond --idle-timeout <sekundy>` zmienia ten czas).

**Karencja startu.** Do pierwszego klienta `persistent`, najdłużej 15 s od startu
(`apollond --start-grace <sekundy>`, 0 = bez karencji), reguła 4 nie kończy demona.
GUI uruchamia demona na samym początku, a łączy się dopiero po starcie GTK, więc
nawet z krótkim `--idle-timeout` demon na nie czeka. Reguła 3 karencji nie potrzebuje:
działa dopiero po zatrzymaniu odtwarzania, które zawsze zaczyna jakiś klient.

**Gotowość po starcie (Windows).** Po utworzeniu potoku demon ustawia nazwane zdarzenie
`Local\apollon-ready-<nazwa>`. Klient, który uruchamia demona, otwiera je przed startem
procesu i czeka na nie razem z uchwytem procesu: łączy się od razu po sygnale, a demon
zakończony przed nasłuchem (kod wyjścia ≠ 3) to natychmiastowy błąd.

**Skan biblioteki** (`library_scan`) traktowany jest jak odtwarzanie: póki trwa, zegar
reguły 4 stoi. Odtwarzanie zatrzymane w trakcie skanu (reguła 3) nie kończy demona od
razu: demon kończy pracę, gdy skan się skończy, chyba że odtwarzanie ruszy znowu
wcześniej. Dzięki temu `apollonctl scan` przerwany przez Ctrl+C zostawia skan, który
dobiega do końca. Tak samo liczy się skan w tle (rozdział o ustawieniach, „Skany w tle”),
ale samo obserwowanie folderów i czekanie na termin nie trzyma demona przy życiu.

Klient liczy się do reguł 2 i 3 dopiero od udanego `hello`. Rozłączenie bez pożegnania
(zabity proces, zerwane połączenie) działa tak samo jak zwykłe. Przed zakończeniem demon
dosyła odpowiedzi, które już powstały, i zamyka połączenia.

**Subskrypcja zdarzeń to osobne pole `events`.** Gdy jest pominięte, przyjmuje wartość
`true` dla roli `persistent` i `false` dla `transient`. `apollonctl watch` łączy się więc
tak:

```
{"id":1,"cmd":"hello","args":{"protocol":1,"role":"transient","events":true}}
```

Odpowiedź podaje wersję protokołu demona, wersję programu (`server`) i faktycznie
przyjęte ustawienie `events`. Gdy demon nie obsługuje wersji klienta, odpowiada błędem
`unsupported_version`.

## 5. Polecenia

| `cmd` | `args` | `result` |
| --- | --- | --- |
| `hello` | patrz wyżej | `protocol`, `server`, `events` |
| `play` | opcjonalnie `index` (pozycja w kolejce, od 0) | — |
| `pause` | — | — |
| `resume` | — | — |
| `stop` | — | — |
| `next` | — | — |
| `prev` | — | — |
| `seek` | `position_ms` (≥ 0) | — |
| `set_volume` | `volume` (0–100) | — |
| `set_shuffle` | `enabled` (bool) | — |
| `set_repeat` | `mode` (`"off"`, `"all"`, `"one"`) | — |
| `sleep_set` | `mode` (`"minutes"`, `"end_of_track"`, `"end_of_album"`, `"end_of_queue"`), przy `minutes` także `minutes` (5–180) | — |
| `sleep_cancel` | — | — |
| `queue_add` | `uris` (niepusta tablica URI) | `added` |
| `queue_clear` | — | — |
| `queue_replace` | `uris` (niepusta tablica URI), `play_index` (od 0), opcjonalnie `shuffle` (bool) i `random_start` (bool) | `added` |
| `queue_list` | opcjonalnie `offset` (≥ 0, domyślnie 0) i `limit` (1–500, domyślnie 100) | strona kolejki, patrz niżej |
| `queue_insert` | `uris` (niepusta tablica URI), `position` (≥ 0), opcjonalnie `next` albo `mix` (bool) i `queue_version` | `added` |
| `queue_play_next` | `uris` (niepusta tablica URI) | `added` |
| `queue_remove` | `indices` (niepusta tablica pozycji kolejki, od 0) albo zakres `from` (≥ 0) i `count` (≥ 1); opcjonalnie `queue_version` | — |
| `queue_move` | `from` (≥ 0), `count` (≥ 1), `to` (≥ 0), opcjonalnie `queue_version` | — |
| `status` | — | stan, patrz niżej |
| `settings_get` | — | `settings` (obiekt) |
| `settings_set` | `key` (napis), `value` (typ zależy od klucza) | — |
| `audio_devices` | — | `devices` (tablica) |
| `quit` | — | — |
| `client_handover` | — | — |
| `lyrics_get` | `uri` (utwór), opcjonalnie `online` (bool) | tekst utworu, patrz „Teksty utworów” |
| `lyrics_save` | `uri` (utwór) | zapisuje tekst z LRCLIB jako `.lrc` obok utworu, patrz „Teksty utworów” |
| `library_add_folder` | `path` (katalog, ścieżka bezwzględna) | `folder` |
| `library_remove_folder` | `path` | — |
| `library_folders` | — | `folders` |
| `library_scan` | — | `scan_id` |
| `library_scan_cancel` | — | — |
| `playlist_create` | `name`, opcjonalnie `description` (napis albo `null`) | `playlist_id` |
| `playlist_rename` | `id` (playlista), `name` | — |
| `playlist_set_description` | `id`, `description` (napis albo `null`; pole wymagane) | — |
| `playlist_set_cover` | `id`, `path` (niepusty napis albo `null`; pole wymagane) | — |
| `playlist_delete` | `id` | — |
| `playlist_add` | `id`, `uris` (niepusta tablica URI), opcjonalnie `position` (≥ 0) | `added` |
| `playlist_remove` | `id`, `item_ids` (niepusta tablica id pozycji) | — |
| `playlist_move` | `id`, `item_ids` (niepusta tablica id pozycji), `position` (≥ 0) | — |
| `like_add` | `uris` (niepusta tablica URI) | `added` |
| `like_remove` | `uris` (niepusta tablica URI) | — |

Polecenia odtwarzania wykonują się po kolei, w kolejności, w jakiej dotarły do demona — także gdy
przychodzą od kilku klientów naraz. Polecenie, które niczego nie zmienia (np. `pause`
na pauzie), kończy się zwykłym `ok` i nie wysyła zdarzeń.

| `cmd` | Zachowanie | Błędy |
| --- | --- | --- |
| `play` | Bez `index`: z pauzy wznawia; zatrzymany gra bieżący utwór kolejki od początku, a gdy żadnego nie ma — pierwszy; gdy już gra, nic. Z `index`: gra wskazaną pozycję od początku, w każdym stanie. | pusta kolejka → `bad_state`; `index` poza kolejką → `not_found` |
| `pause` | Wstrzymuje. | nic nie jest odtwarzane → `bad_state` |
| `resume` | Wznawia z pauzy. | nic nie jest odtwarzane → `bad_state` |
| `stop` | Zatrzymuje. Bieżąca pozycja kolejki zostaje, więc następne `play` gra ten sam utwór od początku. | — |
| `next` | Następny utwór. Stan zostaje: grający gra dalej, wstrzymany czeka na początku nowego utworu, zatrzymany tylko zmienia bieżącą pozycję. Na ostatnim utworze: koniec kolejki, a przy powtarzaniu wszystkiego — pierwszy (patrz „Powtarzaj”). | pusta kolejka → `bad_state` |
| `prev` | Próg to ustawienie `prev_restart_ms` (domyślnie 3000). Gdy pozycja w bieżącym utworze przekracza próg: ten sam utwór od początku (bez `track_changed`, od razu `position`). Przed progiem, przy progu 0 albo gdy nic nie jest odtwarzane: poprzedni utwór; na pierwszym — ten sam od początku, a przy powtarzaniu wszystkiego — ostatni. Stan zostaje jak przy `next`. | pusta kolejka → `bad_state` |
| `seek` | Ustawia pozycję w bieżącym utworze; pozycja ponad jego długość oznacza koniec utworu. Od razu wysyła `position`. | nic nie jest odtwarzane albo utworu nie da się przewijać → `bad_state` |
| `set_volume` | Ustawia głośność; obowiązuje także dla następnych utworów. Po starcie demona: 100. `volume` jest percepcyjne: wzmocnienie próbek = (volume/100)³ (50 ≈ −18 dB, 0 = cisza), więc klient wysyła wartość suwaka bez przeliczania. | wartość spoza 0–100 albo ułamkowa → `bad_args` (nic nie jest przycinane) |
| `set_shuffle` | Włącza albo wyłącza tryb losowy; zasady w „Losowo”. Bieżący utwór gra dalej bez przerwy. Ta sama wartość: zwykłe `ok` bez zdarzeń. | brak `enabled` albo nie bool → `bad_args` |
| `set_repeat` | Ustawia powtarzanie; zasady w „Powtarzaj”. Ta sama wartość: zwykłe `ok` bez zdarzeń. | nieznany `mode` → `bad_args` |
| `sleep_set` | Ustawia wyłącznik czasowy; zasady w „Wyłącznik czasowy”. Zastępuje poprzedni (minuty liczą się od nowa). | nieznany `mode`, `minutes` spoza 5–180 albo podane przy innym trybie → `bad_args`; nic nie gra (także pauza) → `bad_state` |
| `sleep_cancel` | Anuluje wyłącznik; trwające wyciszanie od razu się cofa. Bez wyłącznika: zwykłe `ok` bez zdarzenia. | — |
| `queue_add` | Dopisuje utwory na koniec kolejki, nie zaczyna odtwarzania; `added` mówi, ile ich doszło. | schemat inny niż `local:` albo ścieżka względna → `bad_args`; plik nie istnieje → `not_found`. Przy błędzie nie jest dodawany żaden utwór. |
| `queue_clear` | Zatrzymuje odtwarzanie i opróżnia kolejkę. | — |
| `queue_replace` | Zastępuje całą kolejkę podanymi utworami i od razu gra pozycję `play_index` — jedno polecenie zamiast `queue_clear`, `queue_add` i `play`. Bieżące odtworzenie kończy się jak przy `queue_clear`. Dwa `queue_replace` jedno po drugim nie przeplatają utworów: drugie zastępuje wynik pierwszego w całości. `added` to długość nowej kolejki. Zdarzenia jak przy `play` z `index`; `track_changed` przychodzi zawsze, także gdy `play_index` równa się poprzedniej pozycji. W trybie losowym wybrany utwór staje na początku, a reszta losowo za nim. `"shuffle":true` włącza tryb losowy razem z nową kolejką (przycisk „Losowo” albumu); bez tego pola i z `false` tryb się nie zmienia. `"random_start":true` to „Odtwórz” na albumie albo playliście, bez wskazanego utworu: w trybie losowym demon sam losuje pierwszy utwór (`play_index` jest wtedy pomijany, ale musi być poprawny), a bez trybu losowego gra `play_index` jak zwykle. | `play_index` poza listą → `bad_args`; schemat inny niż `local:` → `bad_args`; plik nie istnieje → `not_found`. Przy błędzie kolejka i odtwarzanie zostają nietknięte. |
| `queue_insert` | Wstawia utwory przed pozycję `position` (0 = na początek, długość kolejki = na koniec), nie zaczyna odtwarzania. Bieżący utwór zostaje bieżącym — gdy wstawiono przed nim, rośnie tylko jego `queue_index` (`track_changed` z tym samym utworem). `added` jak w `queue_add`. | `position` za końcem → `bad_args`; adresy i pliki jak w `queue_add`. Przy błędzie nic się nie zmienia. |
| `queue_play_next` | „Odtwórz następne”: wstawia utwory tuż za bieżącym i za utworami dodanymi wcześniej tym poleceniem, które jeszcze nie grały — kilka kliknięć zagra w kolejności kliknięć. Takie utwory są oznaczone, dopóki bieżący utwór ich nie minie (przejście na nie albo za nie, także `play` z `index` i `next`); `queue_replace` i `queue_clear` kasują oznaczenia razem z kolejką. Bez bieżącego utworu — na początek kolejki. | adresy i pliki jak w `queue_add` |
| `queue_remove` | Usuwa wskazane pozycje (dowolna kolejność). Pozostałe zachowują kolejność. Usunięcie bieżącego to przejście do pierwszego zachowanego utworu za nim: grający gra dalej (od początku tamtego), wstrzymany czeka w pauzie, zatrzymany tylko zmienia bieżącą pozycję; za nim nic — koniec kolejki. `track_changed` przychodzi także wtedy, gdy nowy bieżący ma ten sam `queue_index`. | pozycja poza kolejką, powtórzona pozycja → `bad_args`; kolejka nietknięta |
| `queue_move` | Przenosi `count` kolejnych pozycji od `from` tak, że pierwsza z nich stoi potem na `to` (0 … długość − `count`). Bieżący utwór gra dalej bez przerwy — zmienia się tylko jego `queue_index` (`track_changed`). `to` równe `from`: zwykłe `ok` bez zdarzeń. | blok albo cel poza kolejką → `bad_args`; kolejka nietknięta |
| `queue_list` | Zwraca najwyżej `limit` elementów kolejki od pozycji `offset`. Strona może być krótsza niż `limit` także w środku kolejki: demon kończy ją, zanim odpowiedź zbliży się do limitu linii (np. przy bardzo długich tytułach), ale zawsze daje co najmniej jeden element, gdy `offset` jest w kolejce. Następną stronę klient zaczyna od `offset` + liczba otrzymanych `items`. `offset` poza kolejką daje pustą tablicę. | `limit` spoza 1–500, `offset` < 0 → `bad_args` |
| `status` | Zwraca bieżący stan. | — |
| `quit` | Kończy pracę demona, niezależnie od podłączonych klientów. Odpowiedź przychodzi przed zamknięciem połączenia. | — |
| `client_handover` | Zapowiedź, że ten klient `persistent` zaraz się rozłączy, a w jego miejsce przyjdzie następny (apollon uruchamia się ponownie po zmianie języka). Przez 15 s od polecenia rozłączenie ostatniego klienta `persistent` nie kończy demona i muzyka gra dalej. Następny klient `persistent` odwołuje czekanie; gdy nikt nie przyjdzie, demon kończy się jak zwykle. | klient `transient` → `bad_state` |
| `library_add_folder` | Dodaje folder z muzyką do biblioteki (bez skanowania). Ścieżka jest normalizowana: ukośniki `/`, bez `.` i `..`, bez końcowego `/`, wielka litera dysku; wynik podaje ją w tej postaci. | ścieżka względna → `bad_args`; katalogu nie ma → `not_found`; folder równy już dodanemu, leżący w nim albo go zawierający (na Windowsie bez rozróżniania wielkości liter) → `conflict` z dodanym folderem w `message` |
| `library_remove_folder` | Usuwa folder z biblioteki razem z jego utworami. Trwający skan jest przerywany (dostaje `library_scan_finished` z `cancelled`). | folderu nie ma w bibliotece → `not_found` |
| `library_folders` | Lista folderów biblioteki, po ścieżce. | — |
| `library_scan` | Zleca skan wszystkich folderów i odpowiada od razu numerem skanu; postęp i koniec przychodzą jako zdarzenia. Skan jest przyrostowy: plik o tej samej ścieżce, czasie modyfikacji i rozmiarze nie jest otwierany; nowe i zmienione są czytane, zniknięte usuwane z biblioteki — ale tylko z folderu przejrzanego w całości (odłączony dysk, katalog bez dostępu ani przerwany skan niczego nie usuwają). Trwający skan jest przerywany i nowy zaczyna od początku; skan zlecony, a jeszcze niezaczęty, nie jest dublowany (ten sam `scan_id`). | — |
| `library_scan_cancel` | Przerywa trwający (i zlecony) skan; odpowiedź przychodzi, gdy `library_scan_finished` z `cancelled: true` jest już wysłane. Przerwany skan nie robi niczego z fazy końcowej: nie usuwa znikniętych plików, nie sprząta miniatur i nie zmienia `scanned_at`; to, co zdążył zapisać, zostaje. Foldery zostają w bibliotece, a następny `library_scan` jest przyrostowy. Bez trwającego skanu: zwykłe `ok`, bez zdarzeń. | — |

Polecenia `library_*` i `playlist_*` nie czekają w kolejce odtwarzania, a skan biegnie
we własnym wątku: nie wstrzymuje odtwarzania ani innych poleceń. Gdy demon nie mógł
otworzyć bazy biblioteki, dostają `bad_state`.

**Koniec utworu i kolejki.** Gdy utwór dogra do końca, demon gra następny
(`track_changed`). Bez powtarzania za ostatnim utworem — także po `next` na ostatnim — odtwarzanie się
zatrzymuje i żaden utwór nie jest bieżący: przychodzi `track_changed` z `null` i −1,
potem `state_changed` ze `stopped`. Następne `play` zaczyna od pierwszego utworu.

**Bez przerw (gapless).** Następny utwór w tej samej częstotliwości i liczbie kanałów
jest buforowany przed końcem bieżącego i gra bez ciszy na styku — także po `next`.
Przejście daje tylko `track_changed` (i `position` od zera), bez `state_changed`;
`track_changed` przychodzi, gdy z wyjścia rusza pierwsza próbka nowego utworu.
Przy innym formacie przejście jest takie samo dla klienta, ale słychać krótką przerwę.

Następny utwór przygotowany do grania bez przerwy jest zawsze tym, który po zmianie
kolejki (`queue_insert`, `queue_play_next`, `queue_remove`, `queue_move`) albo trybu
(`set_shuffle`, `set_repeat`) stoi za bieżącym — demon odwołuje i przygotowuje go od
nowa. Powtórzenia (ten sam utwór, początek kolejki po ostatnim) też grają bez przerwy.

**Losowo.** Tasowanie zmienia samą kolejkę (`queue_list`, `queue_changed` z nową
wersją), a demon pamięta przy każdej pozycji jej miejsce w **pierwotnej kolejności**.

- Włączenie: bieżący i to, co przed nim, zostaje na miejscu; za bieżącym najpierw
  oznaczone `next` w swojej kolejności, potem reszta losowo.
- Wyłączenie: cała kolejka wraca do pierwotnej kolejności, bieżący gra dalej na swoim
  miejscu, a niezagrane oznaczone `next` stoją tuż za nim.
- Zmiany kolejki w trybie losowym nie tasują jej od nowa:

| Polecenie | Kolejka teraz | Pierwotna kolejność |
| --- | --- | --- |
| `queue_add` | na koniec | na koniec |
| `queue_insert`, `queue_play_next` | w podanym miejscu | tuż za utworem, za którym je wstawiono |
| `queue_remove` | znika | znika |
| `queue_move` | przeniesione | bez zmian (po wyłączeniu przeniesienie przepada) |
| `queue_replace` | utwór `play_index` (z `random_start`: losowy) pierwszy, reszta losowo za nim | nowa lista w podanej kolejności |
| `queue_clear` | pusta, tryb zostaje | — |

**`mix` w `queue_insert`.** `"mix":true` to dalsza część listy, która nie zmieściła się
w jednym `queue_replace`: `position` liczy się w pierwotnej kolejności, a w trybie losowym
nowe utwory trafiają w losowe miejsca za bieżącym i oznaczonymi `next`. `random_start` losuje więc tylko z pierwszej części. Przy wyłączonym
trybie losowym to zwykłe wstawienie. Razem z `next` → `bad_args`.

**Powtarzaj.**

- `one`: utwór dogrywa do końca i gra od początku. `next` i `prev` przechodzą dalej jak
  zwykle (tryb zostaje), `next` na ostatnim kończy kolejkę. Utwór, którego nie dało się
  dograć, nie jest powtarzany: gra następny.
- `all`: po ostatnim gra pierwszy, także po `next`; `prev` na pierwszym przechodzi na
  ostatni (gdy zwykły próg nie każe zacząć utworu od początku). Kolejka, w której żaden
  utwór się nie otwiera, kończy się po jednym pełnym obiegu.
- Losowo razem z `all`: po ostatnim utworze demon tasuje kolejkę od nowa, a na jej
  początek daje utwór inny niż właśnie zagrany (gdy taki jest). `queue_changed` przychodzi
  dopiero w chwili przejścia, przed `track_changed`.
- Każde powtórzenie to osobne `track_changed` (przy `one` z tym samym `queue_index`)
  i osobne odsłuchanie w historii.

**Wyłącznik czasowy** (`sleep_set`) wstrzymuje odtwarzanie sam:

- `minutes`: po podanym czasie. Przez ostatnie 10 s dźwięk łagodnie cichnie, potem
  jest pauza. `volume` się przy tym nie zmienia, a wznowienie gra już z pełną głośnością.
- `end_of_track`: na granicy utworu, w pauzie na początku następnego; żadna jego próbka
  nie wychodzi na głośnik. Przy `repeat` `one` „następny” to ten sam utwór.
- `end_of_album`: jak wyżej, gdy następny utwór kolejki ma inny album, a najpóźniej na
  końcu kolejki. Utwór spoza biblioteki nie ma znanego albumu: zatrzymuje po nim.
- `end_of_queue`: na końcu kolejki (`stopped`, bez bieżącego utworu).
- `end_of_album` i `end_of_queue` pomijają `repeat` `one`, a `end_of_queue` także `all`;
  sam tryb powtarzania się nie zmienia. Ręczne `next` powtarza kolejkę jak zwykle.
- Gdy za bieżącym nic już nie ma, każdy tryb kończy się zwykłym końcem kolejki.
- Anuluje go wszystko, po czym muzyka nie gra: `pause`, `stop`, `queue_clear`, koniec
  kolejki. `next`, `prev`, `seek`, `play`, zmiany kolejki i `queue_replace` go zostawiają.
- Nie przeżywa restartu demona. Pauza po zadziałaniu nie trzyma demona przy życiu
  (sekcja 4): bez klienta `persistent` demon się kończy, a kolejka jest zapamiętana.

**Tryby** żyją niezależnie od kolejki: `queue_clear`, `stop` i koniec kolejki ich nie
zmieniają, a po ponownym uruchomieniu demona wracają — także przy wyłączonym
`restore_queue`.

**Utwory, których nie da się odtworzyć** (plik uszkodzony, w nieobsługiwanym formacie
albo usunięty po dodaniu), są pomijane: demon próbuje następnego. Gdy do końca kolejki
nie otworzy się żaden, kolejka się kończy jak wyżej, a polecenie, które to wywołało
(`play`, `next`, `prev`), dostaje `not_found`. Niedziałające wyjście audio to błąd
`internal`, nie pomijanie.

Przykłady:

```
{"id":2,"cmd":"queue_add","args":{"uris":["local:C:/Muzyka/Łąka/żółw.flac","local:C:/Muzyka/b.mp3"]}}
{"id":2,"ok":true,"result":{"added":2}}
{"id":3,"cmd":"play"}
{"id":3,"ok":true}
{"id":4,"cmd":"play","args":{"index":1}}
{"id":5,"cmd":"seek","args":{"position_ms":61500}}
{"id":6,"cmd":"set_volume","args":{"volume":80}}
{"id":70,"cmd":"sleep_set","args":{"mode":"minutes","minutes":30}}
{"id":71,"cmd":"sleep_set","args":{"mode":"end_of_track"}}
{"id":72,"cmd":"sleep_cancel"}
{"id":7,"cmd":"pause"}
{"id":8,"cmd":"resume"}
{"id":9,"cmd":"next"}
{"id":10,"cmd":"prev"}
{"id":11,"cmd":"stop"}
{"id":12,"cmd":"queue_clear"}
{"id":15,"cmd":"queue_replace","args":{"uris":["local:C:/Muzyka/Łąka/żółw.flac","local:C:/Muzyka/b.mp3"],"play_index":0}}
{"id":15,"ok":true,"result":{"added":2}}
{"id":13,"cmd":"status"}
{"id":14,"cmd":"quit"}
{"id":16,"cmd":"queue_list","args":{"offset":0,"limit":100}}
{"id":40,"cmd":"queue_insert","args":{"uris":["local:C:/Muzyka/b.mp3"],"position":1}}
{"id":40,"ok":true,"result":{"added":1}}
{"id":41,"cmd":"queue_play_next","args":{"uris":["local:C:/Muzyka/Łąka/żółw.flac"]}}
{"id":42,"cmd":"queue_remove","args":{"indices":[3,0]}}
{"id":43,"cmd":"queue_move","args":{"from":4,"count":2,"to":0}}
{"id":43,"ok":false,"error":{"code":"bad_args","message":"blok albo cel poza kolejką"}}
{"id":44,"cmd":"queue_remove","args":{"from":1,"count":5,"queue_version":7}}
{"id":46,"cmd":"queue_insert","args":{"uris":["local:C:/Muzyka/b.mp3"],"position":1,"next":true}}
{"id":45,"cmd":"queue_move","args":{"from":4,"count":1,"to":2,"queue_version":7}}
{"id":45,"ok":false,"error":{"code":"conflict","message":"kolejka się zmieniła"}}
{"id":47,"cmd":"set_shuffle","args":{"enabled":true}}
{"id":48,"cmd":"set_repeat","args":{"mode":"all"}}
{"id":69,"cmd":"queue_replace","args":{"uris":["local:C:/Muzyka/Łąka/żółw.flac","local:C:/Muzyka/b.mp3"],"play_index":0,"random_start":true}}
{"id":49,"cmd":"queue_replace","args":{"uris":["local:C:/Muzyka/Łąka/żółw.flac","local:C:/Muzyka/b.mp3"],"play_index":1,"shuffle":true}}
{"id":50,"cmd":"queue_insert","args":{"uris":["local:C:/Muzyka/b.mp3"],"position":2,"mix":true}}
```

**Strażnik wersji.** `queue_insert`, `queue_remove` i `queue_move` przyjmują opcjonalne
`queue_version` — wersję kolejki (`queue_list`, `queue_changed`), na której klient
policzył pozycje. Gdy kolejka ma już inną wersję (zmieniła się, a zdarzenie mogło
jeszcze nie dotrzeć), polecenie kończy się błędem `conflict` i nic nie zmienia. Sam
ruch bieżącej pozycji (`track_changed`) wersji nie zmienia, więc indeksy bezwzględne
zostają ważne. Bez `queue_version` polecenia działają jak zawsze.

**`next` w `queue_insert`.** `"next":true` oznacza wstawione jak `queue_play_next`
(znacznik z `queue_list`), ale na podanej pozycji — klient przywraca tak usunięte
pozycje razem z ich znacznikami (GUI: „Cofnij”).

**Zakres w `queue_remove`.** `{"from":F,"count":N}` usuwa pozycje F … F+N−1 — to samo
co `indices` z tymi liczbami (także zasady usuwania bieżącego), bez długiej listy.
Podanie `indices` razem z `from`/`count` → `bad_args`; zakres poza kolejką → `bad_args`.

**Pamięć kolejki.** Demon zapamiętuje kolejkę w bazie biblioteki (`DATABASE.md`,
`queue_items` i `queue_state`): zawartość ok. 2 s po ostatniej zmianie (seria zmian to
jeden zapis), bieżącą pozycję i miejsce w utworze przy zmianie utworu, pauzie,
zatrzymaniu, co 10 s w trakcie grania i przy zakończeniu pracy. Po starcie odtwarza
ją w stanie **pauzy** na zapamiętanym miejscu — nigdy nie zaczyna grać sam; klient
widzi ją w `status` i `queue_list` jak każdą inną. Taka pauza nie trzyma demona przy
życiu (reguły 3 i 4 jak przy zatrzymanym), dopóki ktoś nie wznowi odtwarzania. Gdy
zapamiętanego utworu nie da się otworzyć (plik zniknął), demon startuje zatrzymany
z tą pozycją jako bieżącą, a kolejka zostaje cała: `play` pominie brakujący plik jak
zawsze. Bez bazy biblioteki kolejka nie jest zapamiętywana.

### Wynik `queue_list`

| Pole | Typ | Znaczenie |
| --- | --- | --- |
| `queue_version` | liczba | wersja zawartości kolejki, ta sama co w `queue_changed` |
| `queue_length` | liczba | liczba utworów w całej kolejce |
| `queue_index` | liczba | pozycja bieżącego utworu; −1 = brak |
| `offset` | liczba | pozycja pierwszego elementu `items` |
| `items` | tablica | elementy od `offset`, po kolei |

Element: `uri`, `title`, `artist`, `album` (napisy albo `null`), `duration_ms` (−1 =
nieznany) i `next` — `true`, gdy pozycję dodało `queue_play_next` i bieżący utwór jeszcze
jej nie minął (znacznik przechodzi z pozycją przy `queue_move`; klient bez tego pola
przyjmuje `false`). Tagi i czas pochodzą z biblioteki; plik spoza niej (albo demon bez
bazy) ma `null` i −1.

```
{"id":16,"ok":true,"result":{"queue_version":3,"queue_length":2,"queue_index":0,"offset":0,"items":[{"uri":"local:C:/Muzyka/Łąka/żółw.flac","title":"Żółw","artist":"Pasmo","album":"Łąka","duration_ms":215000,"next":false},{"uri":"local:C:/Muzyka/b.mp3","title":null,"artist":null,"album":null,"duration_ms":-1,"next":true}]}}
```

**Wersja kolejki.** `queue_version` rośnie przy każdej zmianie zawartości kolejki
(`queue_add`, `queue_replace`, `queue_insert`, `queue_play_next`, `queue_remove`,
`queue_move`, `queue_clear` niepustej kolejki, odtworzenie zapamiętanej po starcie),
nie przy samym ruchu bieżącej pozycji. Klient składający listę z kilku stron zaczyna od nowa, gdy któraś
strona albo zdarzenie `queue_changed` ma inną wersję. Licznik żyje w procesie demona
i po jego ponownym uruchomieniu startuje od zera — dlatego po każdym (ponownym)
połączeniu klient traktuje zapamiętaną kolejkę jako nieaktualną, bez względu na
`queue_version`.

### Wynik `status`

| Pole | Typ | Znaczenie |
| --- | --- | --- |
| `state` | napis | `"stopped"`, `"playing"`, `"paused"` |
| `position_ms` | liczba | pozycja w bieżącym utworze |
| `volume` | liczba | 0–100 |
| `shuffle` | bool | tryb losowy |
| `repeat` | napis | `"off"`, `"all"`, `"one"` |
| `sleep` | obiekt albo `null` | wyłącznik czasowy: `mode` jak w `sleep_set`; przy `minutes` także `minutes` (na ile ustawiono) i `remaining_ms` (ile zostało) |
| `queue_index` | liczba | pozycja bieżącego utworu w kolejce; −1 = brak |
| `queue_length` | liczba | liczba utworów w kolejce |
| `track` | obiekt albo `null` | bieżący utwór |

```
{"id":13,"ok":true,"result":{"state":"playing","position_ms":61500,"volume":80,"shuffle":true,"repeat":"all","sleep":null,"queue_index":0,"queue_length":2,"track":{"uri":"local:C:/Muzyka/Łąka/żółw.flac","duration_ms":215000,"sample_rate":44100,"channels":2,"bits_per_sample":16,"codec":"flac","replaygain_db":-6.5,"replaygain_mode":"album"}}}
{"id":13,"ok":true,"result":{"state":"stopped","position_ms":0,"volume":100,"shuffle":false,"repeat":"off","sleep":null,"queue_index":-1,"queue_length":0,"track":null}}
```

Klient przyjmuje brak `shuffle`, `repeat` i `sleep` (starszy demon) jak wyłączone.

Zatrzymany demon podaje `position_ms` równe 0. Utwór, który jest bieżący, ale nie był
jeszcze otwarty (np. po `next` bez odtwarzania), ma w `track` tylko `uri`: `duration_ms`
to −1, pola liczbowe 0, a `codec` jest pusty. Po `play` przychodzi `track_changed`
z pełnymi danymi.

### Biblioteka

Folder (w wyniku `library_add_folder` i w tablicy `folders`):

| Pole | Typ | Znaczenie |
| --- | --- | --- |
| `id` | liczba | id folderu w bazie |
| `path` | napis | ścieżka w postaci znormalizowanej |
| `scanned_at` | liczba albo `null` | koniec ostatniego pełnego skanu (sekundy od 1970-01-01 UTC); `null` = jeszcze nie skanowany |
| `tracks` | liczba | utwory w folderze |

```
{"id":20,"cmd":"library_add_folder","args":{"path":"C:/Muzyka/Łąka"}}
{"id":20,"ok":true,"result":{"folder":{"id":1,"path":"C:/Muzyka/Łąka","scanned_at":null,"tracks":0}}}
{"id":21,"ok":false,"error":{"code":"conflict","message":"folder pokrywa się z już dodanym: C:/Muzyka/Łąka"}}
{"id":22,"cmd":"library_folders"}
{"id":22,"ok":true,"result":{"folders":[{"id":1,"path":"C:/Muzyka/Łąka","scanned_at":1765300000,"tracks":10023}]}}
{"id":23,"cmd":"library_scan"}
{"id":23,"ok":true,"result":{"scan_id":7}}
{"id":24,"cmd":"library_remove_folder","args":{"path":"C:/Muzyka/Łąka"}}
{"id":25,"cmd":"library_scan_cancel"}
{"id":87,"cmd":"client_handover"}
```

### Ustawienia i urządzenia wyjściowe

Ustawienia odtwarzania należą do demona: trzyma je i sam zapisuje w bazie. Klient zmienia
je wyłącznie poleceniem `settings_set`, po jednym kluczu.

| `key` | `value` | Domyślnie | Znaczenie |
| --- | --- | --- | --- |
| `prev_restart_ms` | 0, 3000 albo 5000 | 3000 | po ilu ms utworu `prev` zaczyna go od początku; 0 = nigdy, `prev` zawsze przechodzi do poprzedniego |
| `restore_queue` | bool | `true` | czy start demona odtwarza zapamiętaną kolejkę. `false`: po starcie kolejka jest pusta, ale zapisywanie trwa, więc włączenie działa od następnego startu |
| `output_device` | `id` z `audio_devices` albo `null` | `null` | urządzenie wyjściowe; `null` = domyślne systemu, także gdy użytkownik zmieni je w trakcie grania |
| `replaygain` | `"off"`, `"track"`, `"album"`, `"auto"` | `"auto"` | wyrównywanie głośności z tagów ReplayGain. `auto`: zysk albumu, gdy poprzedni albo następny utwór kolejki jest z tego samego albumu, inaczej zysk utworu |
| `replaygain_preamp_db` | −6…+6 | 0 | dodawane do zysku z tagów |
| `replaygain_untagged_db` | −15…+6 | 0 | wzmocnienie plików bez tagów (bez `replaygain_preamp_db`) |
| `lyrics_online` | bool | `true` | pobieraj z LRCLIB tekst grającego utworu, gdy w plikach go nie ma; demon robi to sam po 2 s grania |
| `lyrics_save_lrc` | bool | `false` | każdy tekst pobrany z LRCLIB zapisuj od razu jako `.lrc` obok utworu; działa tylko przy `lyrics_online` |
| `library_watch` | `"watch"`, `"interval"`, `"manual"` | `"watch"` | jak demon dowiaduje się o zmianach w folderach biblioteki („Skany w tle” niżej) |
| `library_scan_interval_min` | 15…1440 | 60 | odstęp skanów okresowych w minutach |
| `tagger_write_files` | bool | `true` | tagi przyjęte przez `tagger_decide` zapisuj do plików; `false` = tylko do biblioteki, pliki zostają nietknięte |

Gdy plik nie ma tagu wybranego rodzaju, demon bierze drugi. Wzmocnienie nigdy nie
podnosi poziomu szczytowego ponad pełną skalę, a gdy szczyt jest nieznany, nie
przekracza 0 dB — dodatnie `replaygain_untagged_db` niczego więc nie podgłasza. Zmiana
działa od razu na grający utwór. Edycja kolejki nie zmienia trybu grającego utworu,
tylko następnych.

| `cmd` | Zachowanie | Błędy |
| --- | --- | --- |
| `settings_get` | Bieżące wartości wszystkich kluczy. | — |
| `settings_set` | Zmienia jedno ustawienie i wysyła `settings_changed` **przed** odpowiedzią. Ta sama wartość: zwykłe `ok` bez zdarzenia. `output_device` przełącza dźwięk od razu: pozycja, stan i kolejka zostają, słychać najwyżej krótką ciszę. | nieznany klucz, zły typ, niedozwolona wartość, urządzenie, którego nie ma → `bad_args`; urządzenia nie da się otworzyć → `internal` (gra dalej poprzednie) |
| `audio_devices` | Urządzenia, które są teraz w systemie: `id` (stałe dla karty), `name`, `default` (domyślne systemu w tej chwili). „Domyślne systemu” nie jest elementem listy — klient dokłada je jako pierwszą pozycję (`null`). | nie da się odczytać listy → `internal` |

**Skany w tle.** Demon sprawdza foldery także bez `library_scan`:

- `watch`: system zgłasza zmiany, a demon po 5 s ciszy (najpóźniej 60 s od pierwszej)
  sprawdza same zmienione katalogi. Co 6 h (albo co `library_scan_interval_min`, gdy to
  dłużej) idzie na zapas skan wszystkich folderów, bo dyski sieciowe i USB gubią
  powiadomienia. Taki skan idzie też ok. 10 s po starcie demona i po włączeniu trybu:
  wcześniejszych zmian nikt nie widział.
- `interval`: tylko skan wszystkich folderów co `library_scan_interval_min` od poprzedniego.
- `manual`: tylko `library_scan`.

Skan w tle nie przerywa trwającego, a `library_scan` przerywa jego. Plik, który ktoś
właśnie zapisuje, czeka na następną próbę (po 5, 10, 20… s, najrzadziej co 5 min).

Gdy wybrane urządzenie zniknie, demon gra dalej na domyślnym systemu, ustawia
`output_device` na `null` i wysyła `settings_changed` z `device_lost` równym `true`.
Powrót urządzenia niczego nie przełącza. Zniknięcie w trakcie pauzy albo zatrzymania demon
zauważa przy wznowieniu, otwarciu następnego utworu albo `audio_devices`.

```
{"id":50,"cmd":"settings_get"}
{"id":50,"ok":true,"result":{"settings":{"prev_restart_ms":3000,"restore_queue":true,"output_device":null,"replaygain":"auto","replaygain_preamp_db":0.0,"replaygain_untagged_db":0.0,"lyrics_online":true,"lyrics_save_lrc":false,"library_watch":"watch","library_scan_interval_min":60,"tagger_write_files":true}}}
{"id":51,"cmd":"settings_set","args":{"key":"prev_restart_ms","value":5000}}
{"id":52,"cmd":"settings_set","args":{"key":"restore_queue","value":false}}
{"id":53,"cmd":"settings_set","args":{"key":"output_device","value":"{0.0.0.00000000}.{a1}"}}
{"id":54,"cmd":"settings_set","args":{"key":"output_device","value":null}}
{"id":56,"cmd":"settings_set","args":{"key":"replaygain","value":"album"}}
{"id":57,"cmd":"settings_set","args":{"key":"replaygain_preamp_db","value":1.5}}
{"id":58,"cmd":"settings_set","args":{"key":"replaygain_untagged_db","value":-8.0}}
{"id":59,"cmd":"settings_set","args":{"key":"lyrics_online","value":false}}
{"id":68,"cmd":"settings_set","args":{"key":"lyrics_save_lrc","value":true}}
{"id":69,"cmd":"settings_set","args":{"key":"library_watch","value":"interval"}}
{"id":70,"cmd":"settings_set","args":{"key":"library_scan_interval_min","value":120}}
{"id":71,"cmd":"settings_set","args":{"key":"tagger_write_files","value":false}}
{"id":55,"cmd":"audio_devices"}
{"id":55,"ok":true,"result":{"devices":[{"id":"{0.0.0.00000000}.{a1}","name":"Słuchawki (USB)","default":false}]}}
```

### Teksty utworów

`lyrics_get` oddaje tekst utworu o podanym `uri` (dowolnego pliku, także spoza biblioteki
i kolejki). Demon czyta go z dysku na żądanie, w kolejności: plik `.lrc` obok utworu (ta
sama nazwa, rozszerzenie dowolną wielkością liter), potem tagi `LYRICS`, `UNSYNCEDLYRICS`
i ramki USLT z ID3v2 — z kilku pierwszy ze znacznikami czasu LRC, a bez takiego pierwszy
niepusty. Plik `.lrc` pusty, bez żadnego tekstu albo nieczytelny liczy się jak brak.

| Pole | Typ | Znaczenie |
| --- | --- | --- |
| `source` | napis | `"lrc"` (plik), `"tag"`, `"lrclib"` (pobrany z LRCLIB), `"none"` (tekstu nie ma — to nie błąd) |
| `synced` | bool | czy linie mają czasy |
| `offset_ms` | liczba | `[offset:]` z tekstu, **już doliczony** do `time_ms`; dodatni = tekst wcześniej |
| `pending` | bool | trwa szukanie w LRCLIB; jego koniec zapowie `lyrics_changed` (§6) |
| `searchable` | bool | tekstu nie ma w plikach, ale tagi wystarczą, żeby szukać go w LRCLIB |
| `lines` | tablica | linie: `time_ms` (rosnąco; −1, gdy `synced` jest `false`) i `text` |

Pusty `text` to przerwa instrumentalna (z czasem) albo odstęp między zwrotkami (bez czasu).
Tekst, który nie mieści się w limicie linii (ok. 768 KiB JSON-a), jest obcinany od końca,
z ostrzeżeniem w dzienniku demona. Demon pamięta ostatnie teksty, ale sprawdza przy każdym
pytaniu, czy plik `.lrc` i plik audio się nie zmieniły; o zmianie pliku zdarzenia nie ma.

Błędy: schemat inny niż `local:` albo ścieżka względna → `bad_args`; nie ma pliku audio →
`not_found`.

**LRCLIB.** Gdy w plikach nie ma tekstu, demon sięga do pamięci pobranych tekstów na dysku,
a potem może zapytać `https://lrclib.net` o dokładne dopasowanie. Do serwera idą wykonawca
(z kilku pierwszy), tytuł, album i czas trwania. `lyrics_get` nigdy nie czeka na sieć:
odpowiada `source` równym `"none"` i `pending` równym `true`, a po zdarzeniu `lyrics_changed`
ze `status` równym `"found"` klient pyta jeszcze raz.

- Przy włączonym `lyrics_online` demon sam szuka tekstu, gdy utwór przegra 2 s (pauza się
  nie liczy), bez pytania od klienta. `lyrics_get` bez `online` zleca to samo szukanie. Pyta
  tylko o bieżący utwór, najwyżej raz na odtworzenie i nie wcześniej niż 2 s po zmianie
  utworu. Brak tekstu w LRCLIB pamięta 14 dni.
- Przy `lyrics_save_lrc` znaleziony tekst trafia do pliku `<utwór>.lrc` przed zdarzeniem
  `lyrics_changed`. Istniejący plik zostaje, a błąd zapisu widać tylko w dzienniku demona.
- `online` równe `true` to wyraźne życzenie użytkownika: działa przy wyłączonym ustawieniu,
  dla dowolnego pliku, od razu i mimo zapamiętanego braku. Tekst, który już jest (w plikach
  albo pobrany), wraca bez zapytania. Za dużo takich szukań naraz → `bad_state`.
- Odejście od utworu i wyłączenie ustawienia anulują szukanie bez zdarzenia. Po odpowiedzi
  429 albo 503 demon nie pyta, dopóki nie minie czas z `Retry-After`.

`lyrics_save` zapisuje pobrany tekst jako `<utwór>.lrc` w folderze z muzyką i nigdy niczego
nie nadpisuje: jest już taki plik → `bad_state`, nie ma tekstu z LRCLIB albo pliku audio →
`not_found`, błąd zapisu → `internal`. To jedyne polecenie, które tam pisze (poza nim:
ustawienie `lyrics_save_lrc`).

**Osobne połączenie na wolne polecenia.** `lyrics_get` czeka na dysk (uśpiony HDD, dysk
sieciowy: nawet kilka sekund). Nie wstrzymuje odtwarzania ani innych klientów, ale odpowiedzi
na jednym połączeniu wracają w kolejności poleceń, więc następne polecenia **tego samego**
połączenia czekają razem z nim. Klient interaktywny powinien wysyłać `lyrics_get` — i ogólnie
polecenia, które mogą czekać na dysk albo sieć — osobnym połączeniem z `hello`
`"role":"transient","events":false`, żeby pauza i `next` nie stały za nimi w kolejce.

```
{"id":60,"cmd":"lyrics_get","args":{"uri":"local:C:/Muzyka/Łąka/żółw.flac"}}
{"id":60,"ok":true,"result":{"source":"lrc","synced":true,"offset_ms":500,"pending":false,"searchable":false,"lines":[{"time_ms":11500,"text":"Idzie żółw"},{"time_ms":15250,"text":""}]}}
{"id":61,"ok":true,"result":{"source":"tag","synced":false,"offset_ms":0,"pending":false,"searchable":false,"lines":[{"time_ms":-1,"text":"Idzie żółw"}]}}
{"id":62,"ok":true,"result":{"source":"none","synced":false,"offset_ms":0,"pending":false,"searchable":true,"lines":[]}}
{"id":63,"cmd":"lyrics_get","args":{"uri":"local:C:/Muzyka/Łąka/żółw.flac","online":true}}
{"id":63,"ok":true,"result":{"source":"none","synced":false,"offset_ms":0,"pending":true,"searchable":true,"lines":[]}}
{"id":64,"ok":true,"result":{"source":"lrclib","synced":false,"offset_ms":0,"pending":false,"searchable":false,"lines":[{"time_ms":-1,"text":"Idzie żółw"}]}}
{"id":65,"cmd":"lyrics_save","args":{"uri":"local:C:/Muzyka/Łąka/żółw.flac"}}
```

### Playlisty

Playlisty żyją w bazie biblioteki (`DATABASE.md`, `playlists` i `playlist_items`). Pisze
je wyłącznie demon tymi poleceniami; klienci **czytają bazę sami** (`common/playlist_read.h`)
— po zdarzeniu `playlists_changed`, po `library_scan_finished` (zmienia się dostępność
pozycji) i po każdym (ponownym) połączeniu. Pozycję wskazuje jej `id`
(`playlist_items.id`), nie numer: ten sam utwór może być na playliście wiele razy,
a `id` nie zmienia się przy przenoszeniu.

| `cmd` | Zachowanie | Błędy |
| --- | --- | --- |
| `playlist_create` | Tworzy pustą playlistę. Białe znaki z brzegów nazwy są obcinane; nazwy mogą się powtarzać. Opis `""` albo `null` = brak. | nazwa pusta albo z samych białych znaków → `bad_args` |
| `playlist_rename` | Zmienia nazwę (reguły jak przy `playlist_create`). | jak wyżej; nie ma playlisty → `not_found` |
| `playlist_set_description` | Ustawia opis; `null` albo `""` usuwa go. | nie ma playlisty → `not_found` |
| `playlist_set_cover` | Ustawia własną okładkę z pliku obrazu (JPEG albo PNG, najwyżej 32 MB i 64 Mpx; ścieżka bezwzględna w UTF-8) — zastępuje mozaikę z albumów; `null` usuwa ją i wraca mozaika. Demon robi miniatury przed odpowiedzią (jak dla okładek utworów, `DATABASE.md`), więc późniejsza zmiana albo usunięcie pliku niczego nie psuje. | ścieżka względna, plik nie jest JPEG ani PNG, uszkodzony albo za duży → `bad_args`; nie da się odczytać pliku, nie ma playlisty → `not_found` |
| `playlist_delete` | Usuwa playlistę razem z jej pozycjami. | nie ma playlisty → `not_found` |
| `playlist_add` | Wstawia utwory przed pozycją `position` (0 = na początek, liczba pozycji = na koniec), bez `position` na koniec. URI w postaci kanonicznej (§3); plik nie musi istnieć ani być w bibliotece — taka pozycja jest od razu niedostępna. `added` to liczba nowych pozycji. Duże listy klient dzieli jak `queue_add`. | `position` za końcem, URI `local:` ze ścieżką względną → `bad_args`; nie ma playlisty → `not_found` |
| `playlist_remove` | Usuwa wskazane pozycje; pozostałe zachowują kolejność i dostają numery bez dziur. | powtórzone id → `bad_args`; nie ma playlisty albo któraś pozycja do niej nie należy → `not_found` |
| `playlist_move` | Przenosi blok pozycji tak, że pierwsza z nich stoi potem na `position` (0 … liczba pozycji − liczba przenoszonych). Przenoszone zachowują **kolejność z playlisty**, nie z tablicy `item_ids`; pozostałe też. Bez zmiany kolejności: zwykłe `ok` bez zdarzenia. | `position` poza zakresem, powtórzone id → `bad_args`; jak przy `playlist_remove` → `not_found` |

Każde polecenie to jedna transakcja: przy błędzie nic się nie zmienia i nie ma zdarzenia.
Udana zmiana wysyła `playlists_changed` (§6) **przed** odpowiedzią na polecenie.

```
{"id":30,"cmd":"playlist_create","args":{"name":"Na lato"}}
{"id":30,"ok":true,"result":{"playlist_id":7}}
{"id":31,"cmd":"playlist_create","args":{"name":"Łąka","description":"Spokojne"}}
{"id":32,"cmd":"playlist_rename","args":{"id":7,"name":"Lato 2026"}}
{"id":33,"cmd":"playlist_set_description","args":{"id":7,"description":"Na drogę"}}
{"id":34,"cmd":"playlist_set_description","args":{"id":7,"description":null}}
{"id":35,"cmd":"playlist_add","args":{"id":7,"uris":["local:C:/Muzyka/Łąka/żółw.flac","local:C:/Muzyka/b.mp3"]}}
{"id":35,"ok":true,"result":{"added":2}}
{"id":36,"cmd":"playlist_add","args":{"id":7,"uris":["local:C:/Muzyka/b.mp3"],"position":0}}
{"id":37,"cmd":"playlist_move","args":{"id":7,"item_ids":[12,15],"position":0}}
{"id":38,"cmd":"playlist_remove","args":{"id":7,"item_ids":[13]}}
{"id":39,"cmd":"playlist_delete","args":{"id":7}}
{"id":39,"ok":false,"error":{"code":"not_found","message":"nie ma takiej playlisty albo pozycji"}}
{"id":40,"cmd":"playlist_set_cover","args":{"id":7,"path":"C:/Zdjęcia/łąka.jpg"}}
{"id":41,"cmd":"playlist_set_cover","args":{"id":7,"path":null}}
```

### Polubione

Polubione utwory żyją w tabeli `likes` (`DATABASE.md`), po jednym wierszu na URI. Pisze ją
wyłącznie demon; klienci czytają ją sami — po `likes_changed` i po każdym (ponownym)
połączeniu. Polubienie dotyczy URI, nie wiersza biblioteki, więc usunięcie pliku
z biblioteki go nie rusza.

| `cmd` | Zachowanie | Błędy |
| --- | --- | --- |
| `like_add` | Dodaje utwory do polubionych, w postaci kanonicznej (§3). Już polubiony zostaje ze swoją datą. `added` to liczba nowych. Plik nie musi istnieć ani być w bibliotece. Duże listy klient dzieli jak `queue_add`. | URI `local:` ze ścieżką względną → `bad_args` |
| `like_remove` | Cofa polubienie. Utwór, który nie był polubiony, to nie błąd. | jak wyżej |

Każde polecenie to jedna transakcja. Zmiana wysyła `likes_changed` (§6) **przed**
odpowiedzią; gdy nic się nie zmieniło, zdarzenia nie ma.

```
{"id":42,"cmd":"like_add","args":{"uris":["local:C:/Muzyka/Łąka/żółw.flac","local:C:/Muzyka/b.mp3"]}}
{"id":42,"ok":true,"result":{"added":1}}
{"id":43,"cmd":"like_remove","args":{"uris":["local:C:/Muzyka/b.mp3"]}}
```

### Pliki bez tagów

Plik bez tagów to plik w bibliotece bez wykonawcy (także wykonawcy albumu) i bez tytułu;
puste i same spacje to brak. Plik, który ma którekolwiek z nich, nigdy nie jest
rozpoznawany. Wynik to **propozycja** w tabeli `tag_proposals` (`DATABASE.md`), którą
klienci czytają sami — po `proposals_changed`, po `library_scan_finished` i po każdym
(ponownym) połączeniu. Do plików z muzyką piszą wyłącznie `tagger_decide` z `accept`
i `tagger_undo` („Zapis tagów do plików”).

Bez `tagger_identify` nic nie wychodzi do sieci. Do AcoustID trafia odcisk dźwięku i długość
utworu, do MusicBrainz i Cover Art Archive identyfikatory z odpowiedzi AcoustID.

| `cmd` | Zachowanie | Błędy |
| --- | --- | --- |
| `tagger_identify` | Rozpoznaje w tle. Bez `uris`: wszystkie pliki bez tagów, które nie mają jeszcze propozycji ani wpisu „nie rozpoznano”; z `uris` (reguły jak w `queue_add`): wskazane, także ponownie; wskazane, które mają tagi albo nie są w bibliotece, odpadają. `offline` = `true`: tylko z nazw plików, bez sieci. Odpowiada od razu liczbą plików `files`; 0 = nie ma nic do zrobienia i nie będzie zdarzeń. | trwa inne rozpoznawanie, biblioteka niedostępna → `bad_state` |
| `tagger_cancel` | Przerywa rozpoznawanie, także trwające zapytanie. Gotowe propozycje zostają. Gdy zamiast niego trwa zapis tagów: kończy bieżący plik, a reszta zleceń wypada i ich propozycje wracają bez decyzji. Gdy nic nie trwa: zwykłe `ok`. | — |
| `tagger_status` | `running`, `done` i `total` jak w `tagger_progress` oraz czy są klucze AcoustID: aplikacji (`app_key`) i użytkownika (`user_key`). Samych kluczy demon nie oddaje. `waiting`: przyjęte, które czekają na zapis; `undo_files` i `undo_at` (s od epoki): co cofnie `tagger_undo`, 0 = nic. | — |
| `tagger_decide` | Zapamiętuje decyzje o propozycjach: `accept`, `reject`, `none` (cofnięcie). `tags` (nieobowiązkowe) zastępuje wszystkie pola propozycji naraz i musi mieć każde z nich; `null` = puste. `accept` wymaga wykonawcy i tytułu oraz pliku, który od rozpoznania się nie zmienił i nadal nie ma tagów; inne pozycje liczy `skipped`. `accept` zleca zapis („Zapis tagów do plików”); `reject` i `none` wycofują zlecenie, które jeszcze czeka. Najwyżej 200 pozycji; większe zlecenie wysyłaj w częściach o tym samym `batch` (dowolna liczba dodatnia, np. czas w µs), żeby cofało się razem. Czyta pliki, więc wysyłaj je osobnym połączeniem („Osobne połączenie na wolne polecenia”). | zły kształt pozycji → `bad_args` |
| `tagger_undo` | Cofa ostatnie zlecenie zapisu: usuwa z plików to, co apollon dopisał, albo same wartości z biblioteki. Pliki tego zlecenia, które jeszcze czekają, wypadają. Odpowiada liczbą plików `files`; 0 = nie ma czego cofnąć. Wynik niesie `tagger_write_finished` z `undo` = `true`. Następne `tagger_undo` cofa wcześniejsze zlecenie. | biblioteka niedostępna → `bad_state` |
| `tagger_set_user_key` | Zapisuje klucz użytkownika AcoustID w magazynie poświadczeń systemu (Windows: Menedżer poświadczeń, wpis `apollon/acoustid-user`); pusty go usuwa. Klucza nie ma w bazie, w plikach ani w dzienniku. | spacje w środku albo niedozwolone znaki → `bad_args`; system bez magazynu → `bad_state` |

Rozpoznawanie podtrzymuje demona jak skan. Serwer, który prosi o przerwę (429, 503), demon
pyta ponownie po `Retry-After` (bez niego po 5 i 10 s), najwyżej trzy razy.

`reason` w `tagger_finished`:

| `reason` | Znaczenie |
| --- | --- |
| `done` | przejrzano wszystkie pliki |
| `cancelled` | `tagger_cancel` |
| `network` | dwie porażki sieci z rzędu |
| `busy` | serwer wciąż prosi o przerwę |
| `app_key`, `user_key` | brak klucza AcoustID albo serwer go odrzucił |
| `internal` | nie da się zapisać do bazy |

Pliki, do których nie doszło, i te, przy których zawiodła sieć, liczy `skipped`: nie dostają
wpisu „nie rozpoznano”, więc następne `tagger_identify` weźmie je znowu.

#### Zapis tagów do plików

Zapis dotyczy wyłącznie plików, które nadal nie mają wykonawcy ani tytułu i od rozpoznania się
nie zmieniły. Demon dopisuje tylko brakujące pola i sprawdza gotową kopię przed podmianą;
oryginał zostaje nietknięty po każdym błędzie. Pliki idą po jednym, w tle.

Do biblioteki, bez zmiany pliku, tagi trafiają przy wyłączonym `tagger_write_files` oraz gdy
plik jest tylko do odczytu albo nie ma prawa zapisu. Plik zajęty (na przykład grany) czeka i
zapisuje się po zwolnieniu, także po ponownym uruchomieniu demona.

`reason` w `tagger_write_finished` to najczęstszy powód wśród `skipped`:

| `reason` | Znaczenie |
|---|---|
| `none` | nic nie pominięto |
| `changed` | plik zmienił się od rozpoznania (przy cofaniu: od zapisu) |
| `tagged` | plik ma już wykonawcę albo tytuł |
| `cloud` | plik tylko w chmurze: zapis wymusiłby pobranie |
| `linked` | plik ma twarde dowiązania, które podmiana by rozłączyła |
| `space` | za mało miejsca na kopię |
| `format` | budowa pliku nie pozwala na bezpieczny zapis |
| `verify` | gotowa kopia nie przeszła sprawdzenia |
| `io` | błąd dysku albo bazy |
| `busy`, `read_only` | tylko przy cofaniu |

```
{"id":80,"cmd":"tagger_identify"}
{"id":80,"ok":true,"result":{"files":12}}
{"id":81,"cmd":"tagger_identify","args":{"uris":["local:C:/Muzyka/track1.mp3"],"offline":true}}
{"id":82,"cmd":"tagger_cancel"}
{"id":83,"cmd":"tagger_status"}
{"id":83,"ok":true,"result":{"tagger":{"running":true,"done":5,"total":12,"app_key":true,"user_key":false,"waiting":1,"undo_files":8,"undo_at":1798640000}}}
{"id":84,"cmd":"tagger_decide","args":{"items":[{"uri":"local:C:/Muzyka/track1.mp3","decision":"accept","tags":{"artist":"Zażółć","title":"Gęśl","album":null,"album_artist":null,"track_no":3,"track_total":null,"disc_no":null,"disc_total":null,"year":1997}},{"uri":"local:C:/Muzyka/b.mp3","decision":"reject"}],"batch":1798640000123456}}
{"id":84,"ok":true,"result":{"decided":2,"skipped":0}}
{"id":85,"cmd":"tagger_set_user_key","args":{"key":""}}
{"id":86,"cmd":"tagger_undo"}
{"id":86,"ok":true,"result":{"files":8}}
```

Odbiorca rozpoznaje rodzaj wyniku po polach: `server` — wynik `hello`, `state` — wynik
`status`, `added` — wynik `queue_add`, `queue_replace`, `queue_insert`, `queue_play_next`,
`playlist_add` i `like_add`, `items` — wynik `queue_list`, `folder` — `library_add_folder`,
`folders` — `library_folders`, `scan_id` — `library_scan`, `playlist_id` —
`playlist_create`, `settings` — `settings_get`, `devices` — `audio_devices`, `lines` —
`lyrics_get`, `files` — `tagger_identify` i `tagger_undo`, `tagger` — `tagger_status`, `decided` —
`tagger_decide`.

## 6. Zdarzenia

Dostają je klienci z `events` równym `true`.

| `event` | Pola | Kiedy |
| --- | --- | --- |
| `state_changed` | `state` | zmiana stanu odtwarzania |
| `track_changed` | `queue_index`, `track` (obiekt albo `null`) | zmiana bieżącego utworu albo jego danych; `null` i −1, gdy kolejka się skończyła albo została wyczyszczona |
| `position` | `position_ms`, `duration_ms` | co 250 ms w stanie `playing` oraz od razu po skoku pozycji (`seek`, utwór od początku), także na pauzie |
| `volume_changed` | `volume` | zmiana głośności |
| `modes_changed` | `shuffle` (bool), `repeat` (jak w `status`) | zmiana trybu losowego albo powtarzania (`set_shuffle`, `set_repeat`, `queue_replace` z `shuffle`); przed `queue_changed` i przed odpowiedzią |
| `sleep_changed` | `sleep` (jak w `status`), `fired` (bool) | ustawienie, anulowanie i zadziałanie wyłącznika czasowego; `fired` = `true` tylko, gdy wyłącznik właśnie zatrzymał muzykę (za `state_changed`). Czas odlicza klient sam od `remaining_ms` |
| `replaygain_changed` | `replaygain_db`, `replaygain_mode` (jak w `track`) | zmiana wzmocnienia bieżącego utworu bez zmiany utworu: po `settings_set` (za `settings_changed`, przed odpowiedzią) albo gdy demon przeczytał tagi pliku spoza biblioteki, chwilę po `track_changed` |
| `library_scan_progress` | `scan_id`, `total`, `scanned`, `changed`, `removed`, `background` | co ok. 250 ms w trakcie skanu |
| `library_scan_finished` | jak wyżej oraz `failed`, `cancelled` | koniec skanu — dokładnie raz na każdy `scan_id`, także przerwanego |
| `queue_changed` | `queue_version`, `queue_length` | zmiana zawartości kolejki (`queue_add`, `queue_replace`, `queue_insert`, `queue_play_next`, `queue_remove`, `queue_move`, `queue_clear` niepustej, `set_shuffle`, nowy obieg w trybie losowym); ruch bieżącej pozycji niesie `track_changed` |
| `playlists_changed` | `playlist_id` (liczba albo `null`), `version` | udane polecenie `playlist_*`: `null` po `playlist_create`, `playlist_delete`, `playlist_rename`, `playlist_set_description` i `playlist_set_cover` (lista playlist, ich nazwy, opisy i okładki); id playlisty po `playlist_add`, `playlist_remove` i `playlist_move` (jej pozycje) |
| `likes_changed` | `version` | udane `like_add` albo `like_remove`, które coś zmieniło; skan, który rozpoznał przeniesione pliki |
| `settings_changed` | `settings` (jak w `settings_get`), `device_lost` (bool) | udane `settings_set`, które coś zmieniło; `device_lost` = `true`, gdy wybrane urządzenie zniknęło i demon sam wrócił na domyślne |
| `lyrics_changed` | `uri`, `status`: `"found"`, `"none"` (LRCLIB nie ma tekstu) albo `"failed"` (brak sieci, błąd serwera, limit zapytań) | koniec szukania w LRCLIB, na które `lyrics_get` odpowiedziało `pending`; bywa, że wyprzedza tę odpowiedź, gdy idzie innym połączeniem |
| `untagged_found` | `count` | po skanie (także w tle), gdy przybyło plików bez tagów, których nikt jeszcze nie rozpoznawał; `count` to ich liczba. Restart demona nie powtarza zdarzenia |
| `tagger_progress` | `done`, `total` | po każdym pliku w trakcie rozpoznawania |
| `tagger_finished` | `identified` (także z nazwy pliku), `unrecognized`, `skipped`, `cloud` (w tym pominięte, bo są tylko w chmurze), `reason` | koniec rozpoznawania — dokładnie raz na każde `tagger_identify` z `files` > 0 |
| `tagger_write_progress` | `done`, `total` | po każdym pliku w trakcie zapisu albo cofania |
| `tagger_write_finished` | `undo`, `written` (zapisane w plikach; przy cofaniu: cofnięte), `library_only`, `waiting`, `skipped`, `reason` | koniec zapisu albo cofania; także po późniejszym zapisie pliku, który czekał |
| `proposals_changed` | `version` | nowe propozycje (co najwyżej 50 plików naraz) i udane `tagger_decide`, przed odpowiedzią; po zapisie i cofnięciu |

```
{"event":"state_changed","state":"paused"}
{"event":"track_changed","queue_index":1,"track":{"uri":"local:C:/Muzyka/b.mp3","duration_ms":-1,"sample_rate":48000,"channels":2,"bits_per_sample":0,"codec":"mp3","replaygain_db":0.0,"replaygain_mode":null}}
{"event":"replaygain_changed","replaygain_db":-4.25,"replaygain_mode":"track"}
{"event":"replaygain_changed","replaygain_db":null,"replaygain_mode":null}
{"event":"track_changed","queue_index":-1,"track":null}
{"event":"position","position_ms":61750,"duration_ms":215000}
{"event":"volume_changed","volume":80}
{"event":"modes_changed","shuffle":true,"repeat":"one"}
{"event":"sleep_changed","sleep":{"mode":"minutes","minutes":30,"remaining_ms":1800000},"fired":false}
{"event":"sleep_changed","sleep":{"mode":"end_of_track"},"fired":false}
{"event":"sleep_changed","sleep":null,"fired":true}
{"event":"library_scan_progress","scan_id":7,"total":10023,"scanned":4512,"changed":120,"removed":3,"background":false}
{"event":"library_scan_finished","scan_id":7,"total":10023,"scanned":10023,"changed":250,"removed":3,"background":false,"failed":2,"cancelled":false}
{"event":"queue_changed","queue_version":4,"queue_length":12}
{"event":"playlists_changed","playlist_id":null,"version":1}
{"event":"playlists_changed","playlist_id":7,"version":2}
{"event":"likes_changed","version":1}
{"event":"settings_changed","settings":{"prev_restart_ms":5000,"restore_queue":true,"output_device":null,"replaygain":"auto","replaygain_preamp_db":0.0,"replaygain_untagged_db":0.0,"lyrics_online":true,"lyrics_save_lrc":false,"library_watch":"watch","library_scan_interval_min":60,"tagger_write_files":true},"device_lost":false}
{"event":"lyrics_changed","uri":"local:C:/Muzyka/Łąka/żółw.flac","status":"found"}
{"event":"untagged_found","count":12}
{"event":"tagger_progress","done":5,"total":12}
{"event":"tagger_finished","identified":9,"unrecognized":2,"skipped":1,"cloud":0,"reason":"done"}
{"event":"tagger_write_progress","done":3,"total":8}
{"event":"tagger_write_finished","undo":false,"written":6,"library_only":0,"waiting":1,"skipped":1,"reason":"changed"}
{"event":"proposals_changed","version":3}
```

**`playlists_changed`** nie niesie danych: klient czyta playlisty z bazy. `version` rośnie
o 1 przy każdym zdarzeniu (kolejność jak zmian w bazie), więc klient może pominąć odczyt,
gdy już przeczytał stan po nowszej wersji. Licznik żyje w procesie demona i po jego
ponownym uruchomieniu startuje od zera — dlatego **po każdym (ponownym) połączeniu
klient czyta playlisty od nowa, niezależnie od `version`** (jak przy `queue_version`).
Skan biblioteki nie wysyła `playlists_changed`, choć zmienia dostępność pozycji: to
sygnalizuje `library_scan_finished`. Wyjątek: skan, który rozpoznał przeniesione pliki
(niżej), wysyła `playlists_changed` z `null` i `likes_changed`. `version` w `likes_changed` to osobny licznik o tych
samych zasadach.

Liczniki skanu: `total` — pliki audio znalezione w folderach (0, dopóki demon przegląda
katalogi), `scanned` — pliki porównane z biblioteką, `changed` — nowe i zmienione,
zapisane (także przeniesione), `removed` — zniknięte z dysku i usunięte z biblioteki, `failed` — pliki,
których nie dało się odczytać (nowy nie trafia do biblioteki, zmieniony zostaje
w poprzedniej postaci; następny skan spróbuje znowu). `cancelled` — skan przerwał nowy
skan, `library_remove_folder` albo koniec pracy demona; to, co zdążył zapisać, zostaje.

`background` = `true`: skan w tle, w którym jest najwyżej 200 plików do odczytania albo
usunięcia — klient nie musi pokazywać postępu. Większy skan w tle ma `false`. Brak pola
to `false`. Skan w tle zaczyna wysyłać zdarzenia dopiero, gdy znajdzie zmiany; skan samych
zmienionych katalogów, w których dla biblioteki nic się nie zmieniło, nie wysyła żadnych.

**Przeniesione pliki.** Gdy w tym samym skanie jeden plik zniknął, a drugi — o tym samym
rozmiarze, długości i tagach — się pojawił (albo trafił do biblioteki w ciągu ostatnich
24 h), demon uznaje to za przeniesienie. Nowe `uri` dostają: biblioteka, polubienia,
playlisty, historia i kolejka (`queue_changed`, a dla bieżącego utworu `track_changed`).

Zdarzenia skanu dostają wszyscy subskrybenci, nie tylko klient, który go zlecił; klient
rozpoznaje swój skan po `scan_id`. Mogą one wyprzedzić odpowiedź na `library_scan` —
klient, który czeka na swój skan, zachowuje zdarzenia z nieznanym jeszcze `scan_id`.

Klient ignoruje zdarzenia, których nie zna.

Odpowiedzi i zdarzenia przychodzą na jednym połączeniu w kolejności, w jakiej powstały.
Odpowiedź na `hello` zawsze wyprzedza pierwsze zdarzenie. Zdarzenia wywołane poleceniem
wyprzedzają odpowiedź na nie, w kolejności `queue_changed`, `track_changed`,
`state_changed` (każde tylko wtedy, gdy dana rzecz się zmieniła).

**Klient musi czytać.** Demon nie czeka na wolnego odbiorcę:

- gdy u klienta czeka ponad 256 niewysłanych wiadomości, nowe zdarzenia `position` są
  dla niego pomijane (następna pozycja i tak je zastąpi); pozostałe zdarzenia
  i odpowiedzi nie giną;
- klient, który nie odbiera danych przez 2 sekundy, jest rozłączany.

## 7. Błędy

```
{"id":5,"ok":false,"error":{"code":"bad_args","message":"position_ms musi być liczbą >= 0"}}
{"id":null,"ok":false,"error":{"code":"parse_error","message":"niepoprawny JSON"}}
```

`code` jest dla programu, `message` dla człowieka (może być pusty albo pominięty).

| `code` | Znaczenie |
| --- | --- |
| `parse_error` | linia nie jest poprawnym JSON-em w UTF-8 |
| `too_long` | linia przekracza limit |
| `bad_message` | JSON poprawny, ale to nie jest wiadomość protokołu (zły korzeń, brak albo zły typ `id`, `cmd`) |
| `unknown_command` | nieznana wartość `cmd` |
| `bad_args` | brakujący argument, zły typ albo wartość spoza zakresu |
| `unsupported_version` | demon nie obsługuje wersji protokołu z `hello` |
| `hello_required` | polecenie przed `hello` |
| `bad_state` | polecenia nie da się wykonać w obecnym stanie (np. `seek` bez utworu) |
| `not_found` | nie ma takiego utworu, pozycji w kolejce, katalogu, folderu biblioteki, playlisty albo pozycji na playliście |
| `internal` | błąd po stronie demona |
| `conflict` | folder pokrywa się z folderem biblioteki dodanym wcześniej albo kolejka zmieniła się od wersji podanej w `queue_version` (`queue_insert`, `queue_remove`, `queue_move`) |

Klient, który dostanie nieznany `code`, traktuje go jak `internal`.

## 8. Zmiany protokołu

- Nowe polecenia, zdarzenia, pola i kody błędów nie zmieniają numeru wersji.
- Numer wersji rośnie, gdy zmienia się znaczenie albo typ czegoś, co już istnieje.
