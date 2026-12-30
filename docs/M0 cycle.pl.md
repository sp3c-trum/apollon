# apollon — raport z cyklu M0–M1 i aktualna specyfikacja techniczna

[English](M0%20cycle.md) · **Polski**

Stan na 2026-12-08, commit `ee302de` (gałąź `m1-sciezki-utf8`).

Ten dokument opisuje, **co faktycznie jest w repozytorium**: jak przebiegła praca,
jakie API mają moduły, co jest przetestowane, a co nie. Zamierzenia i dalsze kroki
są w `docs/SPEC.md` i `docs/ROADMAP.md`; zasady pracy w `CLAUDE.md`.

Zakres: cały dotychczasowy cykl, czyli M0 (szkielet) i M1 (odtwarzanie
z terminala). Oba kamienie są zamknięte; następny krok to **M2.1**.

---

## 1. Stan w skrócie

| | |
| --- | --- |
| Zrobione | M0 (4/4 kroki), M1 (6/6 kroków) |
| Następny krok | M2.1 — protokół IPC w `common/protocol.h` + `docs/PROTOCOL.md` |
| Build | zero ostrzeżeń przy `-Wall -Wextra -Wpedantic -Werror` |
| Testy | 9/9 OK pod ASan + UBSan |
| Kod | 40 plików w repozytorium, ok. 4270 linii (z dokumentacją) |
| Gałęzie | łańcuch gałęzi na kroki; `main` **nie istnieje**, nic nie jest wypchnięte |

Co program dziś umie: `apollond --play <plik> [--output default|null]` gra jeden
plik FLAC albo MP3, z pauzą (`p`), przewijaniem (`s <sekundy>`) i wyjściem (`q`)
z klawiatury. Ścieżka może zawierać dowolne znaki Unicode. `apollonctl` wypisuje
tylko wersję. Nie ma jeszcze IPC, kolejki, biblioteki ani GUI.

Ostatni pełny przebieg:

```
$ meson setup build -Db_sanitize=address,undefined
$ meson compile -C build
$ meson test -C build --print-errorlogs
1/9 apollon:version               OK              0.52s
2/9 apollon:apollond-version      OK              0.29s
3/9 apollon:apollonctl-version    OK              0.09s
4/9 apollon:ringbuf               OK              0.21s
5/9 apollon:output-null           OK              1.64s
6/9 apollon:decoder-flac          OK              0.09s
7/9 apollon:decoder-mp3           OK              0.06s
8/9 apollon:player                OK              8.84s
9/9 apollon:apollond-sciezki-utf8 OK              2.44s

Ok:                9
Fail:              0
```

---

## 2. Przebieg cyklu

Każdy krok szedł tym samym torem: gałąź → implementacja → `meson test` →
odsłuch ręczny → `/code-review` → poprawki → commit.

| Commit | Gałąź | Krok | Co doszło |
| --- | --- | --- | --- |
| `82cf5bc` | `m0-szkielet` | — | `docs/SPEC.md`, `CLAUDE.md` |
| `c15da47` | `m0-szkielet` | M0.1–M0.4 | Meson, `.clang-format`, `.gitignore`, `ROADMAP.md`, `apollond`/`apollonctl --version`, wrap yyjson, test `version` |
| `4644ac4` | `m1-dekoder-flac` | M1.1 | `decoder.h`, tablica backendów, dekoder FLAC, `platform/file.h` |
| `1f2ef25` | `m1-dekoder-mp3` | M1.2 | dekoder MP3 (libmpg123), dane gapless z nagłówka LAME |
| `82fd969` | `m1-ring-buffer` | M1.3 | ring buffer SPSC lock-free, test dwuwątkowy |
| `634aafe` | `m1-wyjscie-audio` | M1.4 | `output.h` na miniaudio (WASAPI współdzielony) + backend `null` |
| `530d4b5` | `m1-odtwarzacz` | M1.5 | `player.h`, wątek dekodujący, `apollond --play` |
| `ee302de` | `m1-sciezki-utf8` | M1.6 | `platform/startup.h`: argumenty i konsola w UTF-8, test ścieżek |

### M0 — przygotowanie

- Repozytorium było puste, a `C:\msys64\clang64\bin` nie zawierał narzędzi.
  Pakiety CLANG64 zostały doinstalowane pacmanem; `PATH` zmienił użytkownik.
- Zagnieżdżone, puste `docs/.git` zostało usunięte (blokowało commit `docs/SPEC.md`).
- yyjson z WrapDB budował się domyślnie jako DLL — wymuszone `default_library=static`.
- `SPEC.md` mówi w M0 o checkliście „M0–M9”, ale definiuje też M10; `ROADMAP.md`
  obejmuje M0–M10.

### M1 — decyzje projektowe, które zostają na dłużej

- **Jeden format wewnętrzny**: float32, kanały przeplecione, częstotliwość i układ
  kanałów pliku. Resamplingu w apollonie nie ma — robi go system (WASAPI shared).
- **Dekoder to „pull”**: `decoder_read()` wypełnia bufor w całości albo zgłasza
  koniec. libFLAC ma API „push”, więc dekoder FLAC trzyma jeden blok w buforze
  pośrednim.
- **Błędy dekodera są zatrzaśnięte**: po błędzie każdy odczyt zwraca ten sam kod,
  dopóki nie uda się `decoder_seek()`.
- **Trzy wątki w odtwarzaczu**: sterujący, dekodujący, audio. Wątek audio nie
  dotyka żadnej blokady.
- **Przewijanie w trakcie grania** nie zatrzymuje karty: wątek dekodujący prosi
  wątek audio (atomik `flush_req`) o wyczyszczenie bufora, bo ring buffer wolno
  czyścić tylko od strony konsumenta.
- **Wyjście otwiera i zamyka wątek dekodujący**, bo na Windowsie obie operacje
  muszą iść z tego samego wątku (COM).
- **Argumenty programu nie pochodzą z `main()`**: na Windowsie `argv` jest już
  przekodowane na stronę kodową i znaki spoza niej są stracone.

### Przeglądy kodu

Każdy krok M1 przeszedł `/code-review`; znaleziska były poprawiane przed commitem.
Dokładne liczby są zapisane dla dwóch ostatnich przeglądów:

- **M1.5 (poziom xhigh): 14 uwag.** 12 poprawionych w tym samym commicie, 2
  (argumenty spoza strony kodowej, krzaczki w konsoli) przeniesione do M1.6
  i tam załatwione. Najważniejsze: odrzucone przewinięcie w trakcie grania
  wycinało do 4096 ramek dźwięku; nieudany start karty zostawiał odtwarzacz
  w stanie „gra” bez dźwięku; `s nan` / `s 1e30` dawały niezdefiniowane
  zachowanie; pośredni bufor miniaudio gubił ok. 10 ms przy pauzie.
- **M1.6 (poziom xhigh): 10 uwag.** 9 poprawionych, 1 zostaje jako opisane
  ograniczenie (dwa programy w jednym oknie konsoli, patrz rozdział 7).
  Najważniejsze: konsola zostawała na stronie 65001 po Ctrl+C; testy brały
  argumenty od systemu, ale ich liczbę z `main()`, co przy cudzysłowach
  w wierszu poleceń kończyło się czytaniem poza tablicą (potwierdzone przez ASan).

Jedno znalezisko z M1.1 (wyciek `FILE*` przy nieudanym
`FLAC__stream_decoder_init_FILE`) zostało uznane za fałszywy alarm **z pamięci
o kodzie libFLAC, bez sprawdzenia w źródłach wersji 1.5.0**.

---

## 3. Środowisko i budowanie

| Element | Wersja / ustawienie |
| --- | --- |
| System | Windows 11, MSYS2 w środowisku CLANG64 |
| Kompilator | clang 21.1.5 |
| Meson | 1.12.1 (wymagane ≥ 1.7.0 przez wrap miniaudio) |
| Standard | C17, `warning_level=3`, `werror=true`, `b_lundef=false` |
| Sanitizery | AddressSanitizer + UBSan. LeakSanitizer i TSan nie działają na Windowsie |
| GLib | 2.86.1 (wymagane ≥ 2.70) |
| libFLAC | 1.5.0 |
| libmpg123 | 1.33.3 (wymagane ≥ 1.33.0 — przenośne API 64-bitowe) |
| miniaudio | 0.11.22, wrap Mesona, statycznie, tylko odtwarzanie |
| yyjson | 0.12.0, wrap Mesona, statycznie |
| ffmpeg | 8.0 — tylko do generowania plików testowych |
| Zainstalowane, jeszcze nieużywane | GTK4 4.18.6, libadwaita 1.7.8, SQLite 3.51.0 |

`meson` i `ninja` w tej instalacji rozwiązują się do `C:\Program Files\Meson`,
nie do MSYS2; kompilator i biblioteki pochodzą z `C:\msys64\clang64\bin`.

Komendy są w `CLAUDE.md`. Projekt ma wersję `0.1.0` i licencję MIT (pole
w `meson.build`; pliku `LICENSE` jeszcze nie ma).

---

## 4. Struktura repozytorium

```
meson.build              projekt, glib_dep, lista podkatalogów
common/                  version.h (generowany), yyjson_dep, common_dep
platform/                file.h, startup.h + win32/ i posix/ (platform_dep)
daemon/                  biblioteka apollond-core + program apollond
  decoder.h/.c           interfejs i wybór dekodera
  decoder_backend.h      tablica funkcji backendu
  decoder_flac.c         libFLAC
  decoder_mp3.c          libmpg123
  ringbuf.h/.c           ring buffer SPSC
  output.h/.c            wyjście audio (miniaudio)
  player.h/.c            odtwarzacz jednego pliku
  main.c                 apollond --version / --play
client-cli/main.c        apollonctl --version
client-gtk/              pusty (.gitkeep) — GUI od M4
tests/                   5 programów testowych, 9 testów Mesona
subprojects/*.wrap       yyjson, miniaudio (źródła pobierane, nie commitowane)
docs/                    SPEC.md, ROADMAP.md, ten plik
```

Cała logika demona jest w bibliotece statycznej `apollond-core`, żeby testy mogły
ją linkować; `daemon/main.c` to tylko wiersz poleceń.

Zależności Mesona między katalogami: `common_dep`, `platform_dep` (zawiera GLib
i na Windowsie `shell32`), `apollond_core_dep`.

---

## 5. Specyfikacja modułów

Wspólna konwencja: funkcje zwracają `int`, `0` = OK, `< 0` = kod błędu. Każdy
moduł ma własny `enum` kodów. Funkcje zwalniające przyjmują `NULL`.

### 5.1 `daemon/decoder.h`

```c
int  decoder_open(const char *path, decoder **out);
void decoder_close(decoder *d);
const decoder_format *decoder_get_format(const decoder *d);
int  decoder_read(decoder *d, float *out, size_t frames, size_t *frames_read);
int  decoder_seek(decoder *d, int64_t frame);
```

| Kod | Wartość | Znaczenie |
| --- | --- | --- |
| `DECODER_OK` | 0 | |
| `DECODER_ERR_INVAL` | -1 | błędny argument |
| `DECODER_ERR_NOMEM` | -2 | brak pamięci |
| `DECODER_ERR_IO` | -3 | nie da się otworzyć albo odczytać pliku |
| `DECODER_ERR_UNSUPPORTED` | -4 | żaden dekoder nie obsługuje pliku |
| `DECODER_ERR_FORMAT` | -5 | plik uszkodzony |
| `DECODER_ERR_SEEK` | -6 | przewijanie nieobsługiwane albo nieudane |

`decoder_format`: `sample_rate`, `channels`, `bits_per_sample` (0 dla kodeków
stratnych), `total_frames` (-1 = nieznana; dla uszkodzonego pliku bywa zawyżona),
`seekable`, `codec` (`"flac"`, `"mp3"`).

Kontrakt:

- Ścieżka w UTF-8. Backend jest wybierany **po rozszerzeniu pliku**, bez
  rozróżniania wielkości liter; zawartość nie jest sondowana.
- Wyjście: float32 przeplecione, pełna skala `[-1.0, 1.0)`. Kodeki stratne mogą
  ją przekraczać — dekoder nie przycina, robi to dopiero wyjście.
- `decoder_read()` wypełnia bufor w całości, chyba że skończył się strumień;
  krótszy odczyt = koniec utworu, kolejne wywołania dają 0 ramek.
- Przy błędzie `*frames_read` mówi, ile poprawnych ramek trafiło do bufora.
  Błąd jest zatrzaśnięty do udanego `decoder_seek()`.
- `decoder_seek()`: `0 <= frame <= total_frames`; poza zakresem `ERR_INVAL`
  (dekoder nietknięty), strumień bez przewijania `ERR_SEEK`.
- Nie jest bezpieczny wątkowo; nie wolno go wołać z wątku audio.

Nowy dekoder (np. FFmpeg) to nowa struktura `decoder_backend` w
`decoder_backend.h` — pola `name`, `extensions`, `open`, `read`, `seek`, `close`
— dopisana do listy w `decoder.c`.

Szczegóły backendów:

- **FLAC**: plik otwierany przez `g_fopen`, przekazywany do libFLAC przez
  `init_FILE`. Obsługuje do 24 bitów bez strat.
- **MP3**: własne funkcje odczytu na `FILE*` z `g_fopen` i 64-bitowe
  `platform_file_seek/tell`. Wyjście float32, bez resamplingu w mpg123.
  Opóźnienie enkodera i dopełnienie są obcinane na podstawie nagłówka LAME;
  gdy go nie ma, plik jest skanowany, żeby poznać długość.

### 5.2 `daemon/ringbuf.h`

```c
int    ringbuf_new(size_t min_capacity, ringbuf **out);
void   ringbuf_free(ringbuf *rb);
size_t ringbuf_capacity(const ringbuf *rb);
size_t ringbuf_write(ringbuf *rb, const float *src, size_t count);   /* producent */
size_t ringbuf_read(ringbuf *rb, float *dst, size_t count);          /* konsument */
size_t ringbuf_clear(ringbuf *rb);                                   /* konsument */
size_t ringbuf_available_read(const ringbuf *rb);                    /* dowolny wątek */
size_t ringbuf_available_write(const ringbuf *rb);                   /* dowolny wątek */
```

- Dokładnie jeden wątek pisze i dokładnie jeden czyta. Jednostką jest próbka
  `float`, nie ramka.
- Pojemność zaokrąglana w górę do potęgi dwójki. Liczniki głowy i ogona są
  monotoniczne (`stdatomic.h`), rozdzielone dopełnieniem do linii cache.
- Poza `new`/`free` nic nie blokuje, nie alokuje i nie robi I/O.
- Zapis nigdy nie nadpisuje nieodczytanych próbek; zwraca, ile się zmieściło.
- Kody: `RINGBUF_OK` 0, `RINGBUF_ERR_INVAL` -1, `RINGBUF_ERR_NOMEM` -2.

### 5.3 `daemon/output.h`

```c
typedef void (*output_render_fn)(void *user, float *out, size_t frames);

int  output_open(const output_config *config, output **out);
void output_close(output *o);
int  output_start(output *o);
int  output_stop(output *o);
bool output_is_lost(output *o);
```

`output_config`: `backend`, `sample_rate`, `channels`, `render`, `user`.

- Backendy: `"default"` albo `NULL` — domyślne urządzenie systemu (WASAPI,
  tryb współdzielony); `"null"` — bez karty, próbki pobierane w tempie
  prawdziwego odtwarzania i wyrzucane.
- Częstotliwość 8000–384000 Hz (`OUTPUT_MIN/MAX_SAMPLE_RATE`).
- Wyjście otwiera się zatrzymane. `output_stop()` wraca dopiero, gdy `render`
  na pewno się nie wykonuje.
- `render` dostaje dokładnie tyle ramek, ile chce urządzenie (miniaudio bez
  pośredniego bufora stałej wielkości); obowiązują go zasady wątku audio.
- `output_open()` i `output_close()` z tego samego wątku.
- Utraconego urządzenia nie da się wznowić — trzeba zamknąć i otworzyć od nowa.
- Kody: `OUTPUT_OK` 0, `ERR_INVAL` -1, `ERR_NOMEM` -2, `ERR_UNSUPPORTED` -3,
  `ERR_DEVICE` -4.

### 5.4 `daemon/player.h`

```c
int  player_open(const char *path, const char *output_backend, player **out);
void player_close(player *p);
int  player_play(player *p);
int  player_pause(player *p);
int  player_seek(player *p, int64_t frame);
int  player_get_status(player *p, player_status *status);
```

Stany: `PLAYER_PAUSED` (także zaraz po otwarciu), `PLAYER_PLAYING`,
`PLAYER_ENDED`, `PLAYER_FAILED`.

`player_status`: `state`, `error`, `position_frames`, `total_frames`,
`sample_rate`, `channels`, `bits_per_sample`, `codec`, `underruns`.

Kody błędów -1…-6 są równe kodom dekodera (pilnuje tego `_Static_assert`);
dodatkowo `PLAYER_ERR_OUTPUT` = -7.

Zachowanie:

- Odtwarzacz startuje wstrzymany i od razu buforuje początek, więc `player_play()`
  daje dźwięk bez zwłoki.
- Pozycja to liczba ramek **oddanych wyjściu**, nie zdekodowanych.
- Pauza zachowuje bufor. Przewinięcie na pauzie ustawia pozycję co do ramki.
- Złe przewinięcie (`< 0`, `> total_frames`, strumień bez przewijania) jest
  odrzucane przed obudzeniem wątku dekodującego i nie zakłóca dźwięku.
- Przewinięcie po końcu utworu wznawia granie od nowego miejsca.
- Błąd dekodera jest zgłaszany dopiero po dograniu tego, co zdążyło się
  zdekodować.
- Utracone wyjście jest zamykane i co 1 s otwierane od nowa; bufor i pozycja
  zostają. W tym czasie stan to `PLAYER_FAILED` z `PLAYER_ERR_OUTPUT`.
- Jednego odtwarzacza nie należy sterować z kilku wątków naraz.

Parametry wewnętrzne (`player.c`):

| Stała | Wartość | Znaczenie |
| --- | --- | --- |
| `PLAYER_CHUNK_FRAMES` | 4096 | ile ramek dekoduje jedno wywołanie |
| bufor | 0,5 s dźwięku, min. 4 × 4096 ramek | pojemność ring buffera |
| `PLAYER_POLL_US` | 5 ms | jak często wątek dekodujący sprawdza miejsce |
| `PLAYER_FLUSH_TIMEOUT_US` | 500 ms | ile czeka na wątek audio po przewinięciu |
| `PLAYER_REOPEN_INTERVAL_US` | 1 s | odstęp prób ponownego otwarcia wyjścia |

Atomiki wspólne z wątkiem audio: `flush_req`, `flush_pos`, `position`,
`source_done`, `ended`, `underruns`, `refilling`. Reszta stanu jest pod blokadą
i wątek audio jej nie dotyka.

### 5.5 `platform/`

```c
/* platform/file.h */
int     platform_file_seek(FILE *file, int64_t offset, int whence);  /* 0 albo -1 */
int64_t platform_file_tell(FILE *file);                              /* pozycja albo -1 */

/* platform/startup.h */
int  platform_args_utf8(int argc, char **argv, int *out_argc, char ***out);
void platform_console_init(void);
```

- `platform_file_*`: 64-bitowe przesunięcia w pliku (na Windowsie `long` ma 32 bity).
- `platform_args_utf8()`: nowa tablica argumentów w UTF-8, zwalniana przez
  `g_strfreev()`. Na Windowsie bierze wiersz poleceń w UTF-16 od systemu
  i **ignoruje `argc`/`argv`** — liczba argumentów może się różnić od `argc`
  z `main()`, dalej trzeba używać `*out_argc`. Kody: `PLATFORM_OK` 0,
  `ERR_INVAL` -1, `ERR_NOMEM` -2, `ERR_ENCODING` -3.
- `platform_console_init()`: jeśli stdout albo stderr jest konsolą, przestawia ją
  na stronę kodową UTF-8 i przywraca poprzednią przy wyjściu, także po Ctrl+C.
  Przy wyjściu do pliku albo potoku nic nie robi.
- Wersja posix: argumenty są sprawdzane, czy są poprawnym UTF-8
  (`ERR_ENCODING`, gdy nie); konsola nie wymaga przygotowań.

Każdy `main()` w projekcie zaczyna od tych dwóch wywołań.

### 5.6 Programy

**`apollond`**

```
apollond --version
apollond --play <plik> [--output default|null]
```

W trakcie `--play` czyta polecenia ze standardowego wejścia (każde zakończone
Enterem): `p` — pauza/wznowienie, `s <sekundy>` — przewiń (ułamki dozwolone,
wartość przycinana do długości utworu), `q` — koniec. Pozycja jest wypisywana
co 100 ms w jednym, nadpisywanym wierszu.

Kody wyjścia: 0 — utwór dograł albo `q`; 1 — błąd pliku, wyjścia albo
odtwarzania; 2 — złe argumenty. Po zakończeniu wypisuje liczbę przerw
w dźwięku, jeśli jakieś były.

To interfejs tymczasowy na czas M1 — w M2 zastąpi go demon z IPC.

**`apollonctl`**: tylko `--version`.

---

## 6. Testy

| Test Mesona | Program | Co sprawdza |
| --- | --- | --- |
| `version` | `test_version` | `APOLLON_VERSION` niepuste; yyjson parsuje JSON pod ASan |
| `apollond-version` | `apollond` | `--version` zwraca 0 |
| `apollonctl-version` | `apollonctl` | `--version` zwraca 0 |
| `ringbuf` | `test_ringbuf` | zawijanie, pełny/pusty, czyszczenie, przesył między dwoma wątkami |
| `output-null` | `test_output` | start/stop, tempo wołania `render`, błędne argumenty |
| `decoder-flac` | `test_decoder flac` | liczba ramek, formaty, przewijanie, pliki uszkodzone |
| `decoder-mp3` | `test_decoder mp3` | to samo dla MP3, w tym plik bez nagłówka Xing |
| `player` | `test_player` | granie do końca, pauza, przewijanie na pauzie i w trakcie, błędy |
| `apollond-sciezki-utf8` | `test_cli` | `apollond --play` na ścieżkach z polskimi znakami, cyrylicą i japońskim |

- Pliki audio powstają przy budowaniu (`ffmpeg -f lavfi`, cele `custom_target`)
  w `build/tests`: `sine_16_44.flac`, `sine_24_96.flac`, `sine_mono_48.flac`,
  `sine_44.mp3`, `sine_mono_48.mp3`, `sine_44_noxing.mp3`. W repozytorium nie ma
  żadnych plików dźwiękowych.
- Bez ffmpeg testy potrzebujące plików kończą się jako SKIP (kod 77), nie FAIL.
  Bez enkodera `libmp3lame` pomijany jest `decoder-mp3`, a `player` biegnie
  tylko na FLAC.
- Testy zależne od zegara (`output-null`, `player`, `apollond-sciezki-utf8`)
  mają `is_parallel: false`. `player` trwa ok. 9 s, bo wyjście `null` trzyma
  tempo prawdziwego odtwarzania.
- Żaden test nie używa prawdziwej karty dźwiękowej.

---

## 7. Czego nie sprawdzono i znane ograniczenia

**Sprawdzone tylko ręcznie przez użytkownika:** słyszalne odtwarzanie FLAC i MP3,
pauza i przewijanie na prawdziwej karcie (stan po M1.5, przed poprawkami
z przeglądu).

**Do sprawdzenia ręcznie po M1.6** (cmd albo PowerShell, nie Git Bash):

- `.\build\daemon\apollond.exe --play "C:\Muzyka\Łąka\żółw.flac"` — plik gra,
  polskie znaki w nazwie i komunikatach są poprawne.
- Przerwać Ctrl+C i wpisać `chcp` — powinna wrócić strona sprzed uruchomienia
  (zwykle 852), nie 65001.
- Pauza i wznowienie na słuch — wyłączenie pośredniego bufora miniaudio było
  testowane tylko na wyjściu `null`.
- Z kryteriów M1 w `SPEC.md`: FLAC 24 bit / 96 kHz na słuch.

**Nigdy nie uruchomione:**

- Utrata urządzenia i ponowne otwarcie wyjścia (odłączenie karty, zmiana
  formatu w ustawieniach systemu) — kod istnieje, nie ma jak go przetestować
  automatycznie.
- Błędy I/O w trakcie odczytu pliku (np. wyjęty dysk).
- Plik FLAC z `max_blocksize = 0` w nagłówku.
- Cała implementacja `platform/posix/` — nigdy nie była kompilowana.
- Gałąź budowania „ffmpeg bez libmp3lame”.
- Przywracanie strony kodowej konsoli po Ctrl+C.

**Znane ograniczenia:**

- Dwa programy apollon piszące naraz w tym samym oknie konsoli mogą sobie
  nawzajem przywrócić stronę kodową za wcześnie (ustawienie należy do okna,
  nie do procesu). Stanie się to realne przy potokach `apollonctl` w M2.
  Pewne rozwiązanie: pisać na konsolę bezpośrednio w UTF-16 własną funkcją
  zamiast `printf`.
- Format pliku jest rozpoznawany wyłącznie po rozszerzeniu.
- Windows nie ma LeakSanitizera, więc zasada „ASan bez wycieków” jest
  sprawdzana tylko czytaniem kodu.
- `apollond --play` kończy się błędem od razu po utracie wyjścia, mimo że
  sam odtwarzacz próbowałby otworzyć je od nowa.
- Nie ma jeszcze regulacji głośności ani ReplayGain (M4, M8).

---

## 8. Stan gita

- Gałęzie tworzą łańcuch, każda wyrasta z poprzedniej: `m0-szkielet` →
  `m1-dekoder-flac` → `m1-dekoder-mp3` → `m1-ring-buffer` → `m1-wyjscie-audio` →
  `m1-odtwarzacz` → `m1-sciezki-utf8`. Ostatnia zawiera wszystko.
- **Gałąź `main` nie istnieje** i nic nie zostało scalone ani wypchnięte.
  `SPEC.md` zakłada scalanie każdego kroku z `main` — do decyzji użytkownika.
  Najprościej: `git branch main m1-sciezki-utf8`.
- Komunikaty commitów są po polsku, w formie `M1.5: opis`.

---

## 9. Co dalej: M2

Następny krok to **M2.1**: protokół w `common/protocol.h` i opis w
`docs/PROTOCOL.md` (polecenia `play`, `pause`, `next`, `prev`, `seek`,
`queue_add`, `queue_clear`, `status`; zdarzenia `state_changed`,
`track_changed`, `position`). Format: JSON, jedna wiadomość na linię.

Co z obecnego kodu ma znaczenie dla M2:

- **yyjson jest już podpięty** (`yyjson_dep` w `common/meson.build`), ale używa
  go na razie tylko `test_version`.
- **`player` gra jeden plik.** Kolejka (M2.3) i gapless (M2.5) wymagają albo
  odtwarzacza z dwoma dekoderami na jednym ring bufferze, albo kontrolera nad
  nim. Gapless ma sens tylko wtedy, gdy kolejny utwór trafia do tego samego
  ring buffera bez zatrzymywania wyjścia; przy zmianie częstotliwości albo
  liczby kanałów wyjście trzeba otworzyć od nowa.
- **Zdarzenie `position`** może brać dane z `player_get_status()` — jest tanie
  i bezpieczne wątkowo względem wątków odtwarzacza.
- **Serwer IPC (M2.2) idzie do `platform/`**: named pipe `\\.\pipe\apollon` na
  Windowsie. Wersja posix (gniazdo Unix) powinna powstać przynajmniej jako
  kompilujący się szkielet.
- **M2.6 (apollond bez okna konsoli)** zmienia sens `platform_console_init()`
  w demonie: program bez konsoli nie ma czego przestawiać, a `--play`
  z poleceniami z klawiatury przestaje mieć zastosowanie. Tryb `--play` można
  wtedy usunąć albo zostawić wyłącznie do testów.
- **`test_cli.c`** pokazuje, jak test uruchamia `apollond` jako osobny proces
  (`g_spawn_sync`) — wzór dla testu integracyjnego z M2.7.
