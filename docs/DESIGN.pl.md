# apollon — wygląd interfejsu (kierunek A+C 1)

[English](DESIGN.md) · **Polski**

Ten dokument opisuje słowami to, co pokazują makiety w `docs/mockups/`. Gdy makieta
i ten dokument się różnią, **rozstrzyga ten dokument**: makiety to obrazki poglądowe
(okładki są zastępcze, ikony przykładowe).

Kierunek: ciemny, „studyjny” układ z panelem bocznym (jak Spotify) i delikatną
**poświatą w kolorach okładki** grającego utworu. Ciemny motyw jest domyślny i najważniejszy;
oprócz niego są Jasny, Czarny OLED i Automatyczny (wg trybu Windows).

## 0. Zasady nadrzędne

1. **W kodzie C nie ma kolorów, rozmiarów czcionek, odstępów ani promieni.** Widżety dostają
   klasy CSS, a wartości żyją wyłącznie w `client-gtk/data/style.css`. Bez tego motywy z M7
   nie zadziałają.
2. Kolory są nazwane (sekcja 2) i używane tylko przez nazwy.
3. Akcent (`accent`) i drugi kolor poświaty (`glow_2`) są **dynamiczne**: od M7 liczone
   z okładki grającego utworu (domyślne motywu: `#F5A524`, `#6D3FD1`). Idą wyłącznie przez
   nazwy, więc podmiana to kilka wartości w jednym miejscu.
4. Cele kliknięcia mają co najmniej 44×44 px. Każdy przycisk z samą ikoną ma podpowiedź
   (tooltip) i etykietę dostępności.
5. Liczby, które się zmieniają (czasy, liczniki), mają cyfry tabelaryczne
   (`font-feature-settings: "tnum"`), żeby nie skakały.

## 1. Makiety

| Plik w `docs/mockups/` | Artboard na kanwie | Kiedy używać |
| --- | --- | --- |
| `albumy.png` | A+C 1 — WYBRANY kierunek | siatka albumów, panel boczny, pasek odtwarzania (M4.2, M4.3, M4.5) |
| `album.png` | Widok albumu | M4.4 |
| `utwory.png` | Utwory (tabela) | M4.4 |
| `wykonawcy.png` | Wykonawcy | M4.4 |
| `teraz.png` | Teraz odtwarzane | M4.6 |
| `start.png` | Pusta biblioteka i skan | M4.3 (stan pusty) |
| `mini.png` | Miniodtwarzacz | M5 |
| `system.png` | System wyglądu | zawsze, razem z tym plikiem |

## 2. Kolory

Zmienne CSS w bloku „tokeny” na górze `style.css` — jedyne miejsce na literały kolorów
(test gtk-css to sprawdza). W CSS nazwa ma `-` zamiast `_` (`--window-bg`). Motyw
(M7.1, docs/THEMES.md) nadpisuje te same nazwy; akcent i `glow_2` z okładki nadpisuje
w czasie działania mały `GtkCssProvider` przypięty do poddrzew grającego utworu. Każdy
token ma jedną rolę — ta sama wartość w dwóch rolach to dwa tokeny (jasny motyw musi
móc je rozdzielić). Wartości dla trzech wbudowanych motywów (M7.5).

| Nazwa | Ciemny | Jasny | Czarny OLED | Rola |
| --- | --- | --- | --- | --- |
| `window_bg` | `#0E0F11` | `#F6F6F8` | `#000000` | tło okna i widoków; przerwa w pierścieniu fokusu |
| `sidebar_bg` | `#0B0C0E` 80% | `#EDEDF0` 85% | `#000000` | panel boczny (poświata lekko prześwituje) |
| `surface` | `#141518` | `#FFFFFF` | `#0B0B0C` | karty, panele, dialogi |
| `surface_bar` | `#141518` 90% | `#FFFFFF` 90% | `#000000` 92% | pasek odtwarzania |
| `field_bg` | `#17191C` | `#EEEFF2` | `#101113` | pola tekstowe, grupy pigułek, najechanie na wiersz, tło miniatur |
| `raised` | `#1E2024` | `#E6E7EB` | `#16171A` | aktywny element panelu, przyciski drugorzędne, zaznaczony wiersz, menu |
| `control` | `#2A2C31` | `#D5D7DC` | `#222428` | tor suwaka, aktywna pigułka, ramka plakietek |
| `queue_panel_bg` | `#141518` 60% | `#FFFFFF` 60% | `#000000` 60% | panel kolejki w „Teraz odtwarzane” |
| `border` | `#1D1F23` | `#DCDDE1` | `#16171A` | linie podziału, krawędzie paneli |
| `border_subtle` | biały 7% | czarny 8% | biały 7% | ramka okna, wewnętrzne obwódki kart |
| `shadow` | czarny 45% | czarny 12% | czarny 60% | cienie okładek i gałek |
| `shadow_strong` | czarny 55% | czarny 18% | czarny 70% | cień dużej okładki „Teraz odtwarzane” |
| `shade`, `shade_strong` | `#000006` 25% / 36% | `#000006` 7% / 12% | czarny 40% / 55% | cienie widżetów libadwaita (popover, karty) |
| `scrim_cover` | `#0E0F11` 35% | `#0E0F11` 35% | czarny 40% | przyciemnienie okładki przy najechaniu (zawsze ciemne) |
| `scrim_view` | `#0E0F11` 35% | `#F6F6F8` 55% | czarny 45% | tło „Teraz odtwarzane” nad poświatą i rozmytą okładką |
| `text` | `#ECECEF` | `#1A1B1F` | `#ECECEF` | tekst główny |
| `text_strong` | `#FFFFFF` | `#000000` | `#FFFFFF` | tekst wyróżniony (tytuły, aktywne elementy) |
| `text_2` | `#B4B6BD` | `#45484F` | `#B4B6BD` | tekst drugorzędny, nieaktywne elementy panelu |
| `text_muted` | `#8B8E96` | `#686B74` | `#8B8E96` | podpisy, czasy, nagłówki sekcji, numery ścieżek |
| `play_bg` / `play_bg_hover` | `#FFFFFF` / `#ECECEF` | `#1A1B1F` / `#33353B` | `#FFFFFF` / `#ECECEF` | tło okrągłego przycisku Odtwórz / przy najechaniu |
| `on_play` | `#0E0F11` | `#FFFFFF` | `#000000` | ikona na przycisku Odtwórz |
| `slider_knob` | `#FFFFFF` | `#FFFFFF` | `#FFFFFF` | gałka suwaków |
| `volume_fill` | `#ECECEF` | `#1A1B1F` | `#ECECEF` | wypełnienie suwaka głośności i jego obwódka |
| `fill_disabled` | `#8B8E96` | `#9A9DA5` | `#8B8E96` | wypełnienie nieaktywnego suwaka postępu |
| `on_cover` | `#FFFFFF` | `#FFFFFF` | `#FFFFFF` | ikona na przyciemnionej okładce (play na miniaturze) |
| `focus_ring` | `#FFFFFF` | `#1A1B1F` | `#FFFFFF` | pierścień fokusu klawiatury |
| `hover_mix` | `#FFFFFF` | `#000000` | `#FFFFFF` | kolor domieszany do akcentu przy najechaniu (10–12%) |
| `toast_bg` / `toast_fg` | `#505053` / `#FFFFFF` | `#2A2C31` / `#FFFFFF` | `#2A2C31` / `#FFFFFF` | powiadomienie w oknie (toast) |
| `accent` (`accent_default`) | `#F5A524` | `#954B00` | `#F5A524` | główny przycisk, wypełnienie postępu, grający utwór, ikona aktywnego widoku, fokus pól; w czasie działania z okładki |
| `on_accent` (`on_accent_default`) | `#0E0F11` | `#FFFFFF` | `#000000` | tekst i ikony na tle akcentu |
| `glow_2` (`glow_2_default`) | `#6D3FD1` | `#6D3FD1` | `#6D3FD1` | drugi kolor poświaty; w czasie działania z okładki |
| `accent_tint` | akcent 10% (liczony) | jw. | jw. | tło grającego wiersza i elementu kolejki |
| `glow_opacity`, `glow_2_opacity` | 0,22 / 0,2 | 0,12 / 0,1 | 0,14 / 0,12 | krycie plam poświaty |
| `glow_opacity_strong`, `glow_2_opacity_strong` | 0,34 / 0,3 | 0,18 / 0,16 | 0,2 / 0,18 | poświata w „Teraz odtwarzane” |
| `mini_glow_opacity` | 0,3 | 0,15 | 0,18 | poświata miniodtwarzacza |
| `halo_opacity`, `halo_opacity_paused` | 1 / 0,5 | 0,7 / 0,35 | 0,8 / 0,4 | halo grającej karty / na pauzie |
| `backdrop_opacity` | 0,6 | 0,45 | 0,4 | rozmyta okładka w „Teraz odtwarzane” |
| `heat_1_opacity`, `heat_2_opacity`, `heat_3_opacity` | 0,22 / 0,45 / 0,7 | 0,2 / 0,42 / 0,68 | 0,24 / 0,46 / 0,7 | krycie akcentu w mapie nawyków, poziomy 1–3 |

Procent = krycie koloru. Pliki: `client-gtk/data/themes/{ciemny,jasny,oled}.css`
(Ciemny = wartości z `style.css`). Motyw Automatyczny nie ma własnych wartości: bierze
Ciemny albo Jasny wg trybu aplikacji w Windows.

Widżety libadwaita (menu, dialogi, przełączniki, karty) biorą kolory ze swoich zmiennych
(`--window-bg-color`, `--popover-bg-color`, `--accent-bg-color`…), które `style.css`
kieruje na powyższe tokeny — motyw ich nie zna. Kolory stanów (`destructive`, `success`,
`warning`, `error`) zostają z Adwaity.

Kontrast pilnuje test theme-contrast (wartości czytane z plików motywów): `text`
i `text_2` ≥ 4,5:1, `text_muted` ≥ 3:1 na `window_bg`, `surface`, `raised`, `field_bg`,
`sidebar_bg` i `surface_bar` złożonych na `window_bg`; `accent_default` ≥ 4,5:1 na tłach,
`raised` i `accent_tint`; `on_accent` i `on_play` ≥ 4,5:1; `focus_ring` ≥ 3:1. Akcent z okładki (M7)
musi mieć kontrast co najmniej 4,5:1 z `window_bg` i `surface` (tekst w akcencie) oraz
z `on_accent` (tekst na przycisku w akcencie).

Akcent z okładki (M7, `client-gtk/cover_colors.c`): miniatura 256 px, próbka pikseli
w OKLab bez prawie białych, prawie czarnych i prawie szarych; k-means na 6 kolorów.
`accent` = kolor z dużym udziałem i wysokim nasyceniem, `glow_2` = drugi kolor o odcieniu
różnym o co najmniej 60° (okładka jednobarwna: odcień akcentu przesunięty o 60°).
Jasność akcentu zmienia się w OKLab (odcień zostaje) tylko tyle, ile trzeba do 4,5:1
z tłami motywu i z `accent_tint` na każdym z nich (tytuł grającego wiersza stoi na tincie;
liczony i przy mieszaniu w sRGB, i liniowym) — w ciemnym rozjaśnia, w jasnym przyciemnia. `on_accent` = czarny albo
biały, co daje wyższy kontrast. Okładka szara albo czarno-biała i brak okładki →
domyślne motywu. Pauza i stop zostawiają kolory ostatniego utworu. Wyłączenie:
`[appearance] dynamic_accent=false` w gui.ini (Ustawienia → Wygląd → „Kolory z okładki”).

Akcent z okładki obejmuje tylko to, co dotyczy grającego utworu: poświatę, pasek
odtwarzania, „Teraz odtwarzane”, miniodtwarzacz, grający wiersz i halo grającej karty.
Panel boczny (aktywny widok), pierścienie fokusu, pola i reszta okna zostają w akcencie
motywu — zmiana płyty nie przemalowuje całego okna (i nie przelicza jego stylów).

## 3. Typografia

Krój: **Inter** (licencja OFL), oczekiwany jako font systemowy: instaluje go instalator
dla bieżącego użytkownika (M10, pliki w `third_party/inter`). Aplikacja fontów nie
rejestruje — dodanie fontu do Pango w czasie działania kosztuje na Windowsie ~2 s na plik,
a rejestracji `FR_PRIVATE` Pango nie widzi. Zapas: Segoe UI Variable (w DirectWrite
„Segoe UI Variable Text”), potem `Segoe UI` i domyślny krój systemu. Cyfry Inter i Segoe UI
Variable są proporcjonalne, więc liczby, które się zmieniają (czasy, numery, kolumny
liczbowe), mają `font-feature-settings: "tnum"`.

| Klasa CSS | Rozmiar / grubość / odstęp liter | Gdzie |
| --- | --- | --- |
| `.display` | 52 / 700 / −0.035em, interlinia 1.0 | tytuł w „Teraz odtwarzane” |
| `.title-album` | 40 / 700 / −0.03em | tytuł w widoku albumu |
| `.title-view` | 32 / 700 / −0.02em | „Albumy”, „Utwory”, „Wykonawcy” |
| `.heading` | 22–24 / 700 / −0.02em | nagłówki sekcji, „Twoja biblioteka jest pusta” (28) |
| `.body` | 15 / 400, interlinia 1.5 | teksty opisowe |
| `.item-title` | 14 / 600 | tytuły na kartach, tytuł na pasku |
| `.secondary` | 13 / 400, kolor `text_2` lub `text_muted` | wykonawca, statystyki |
| `.caption` | 12 / 400, `text_muted`, cyfry tabelaryczne | czasy, daty |
| `.label-caps` | 11 / 600 / +0.08em, WERSALIKI, `text_muted` | „TWOJE PLAYLISTY”, „PŁYTA 1”, „DALEJ” |

## 4. Odstępy, promienie, wymiary

- Siatka 4 px. Używane wartości: 4, 8, 12, 16, 20, 24, 32, 40.
- Treść widoku: odstęp 32 px góra/dół, 40 px lewo/prawo. Odstęp między blokami: 24 px.
- Siatka albumów i wykonawców: kolumny min. 150 px, odstęp 28 px pionowo × 24 px poziomo.
- Panel boczny: 240 px (220–240). Pasek odtwarzania: min. 84 px wysokości.
- Okładka w nagłówku albumu i playlisty ma stały rozmiar, niezależny od miejsca i długości
  listy: 200 px, w oknie do 900 px 160 px, do 640 px 128 px (klasy okna `.width-medium`
  i `.width-narrow`). Stałe są też: „Teraz odtwarzane” 400 px (z tekstem 320, wąsko 280),
  „Najlepszy wynik” 96 px, pasek 56 px, mini 108 px. Skalują się tylko karty w siatkach,
  razem z kolumną.
- Promienie: 6 (miniatury w tabeli), 8 (wiersze, miniatura na pasku), 10 (karty, okładki
  w siatce, elementy panelu, pola), 12 (grupy pigułek, okładka w widoku albumu), 14 (panele),
  18 (duża okładka „Teraz odtwarzane”), 999 (pigułki i przyciski okrągłe).

## 5. Układ głównego okna

```
┌───────────┬──────────────────────────────────────────────┐
│ panel     │ widok (GtkStack / AdwNavigationView)         │
│ boczny    │   poświata w prawym górnym rogu (pod treścią) │
│ 240 px    │                                              │
├───────────┴──────────────────────────────────────────────┤
│ pasek odtwarzania (cała szerokość okna)                  │
└──────────────────────────────────────────────────────────┘
```

- Panel boczny, od góry: znak „apollon” (22/700), pole wyszukiwania, sześć widoków
  (Start, Albumy, Wykonawcy, Utwory, Playlisty, Statystyki), sekcja „TWOJE PLAYLISTY”,
  na dole stan biblioteki („C:/Muzyka · 3 104 utwory · zeskanowano dziś”), a obok niego
  po prawej przycisk ikony „Ustawienia” (Ctrl+,) — zawsze w tym samym miejscu, także
  gdy nic nie gra i bez połączenia z demonem. Mały skan w tle (kopiowanie albumu) widać
  tylko tu: ostatni wiersz zmienia się na „Aktualizuję bibliotekę…” na co najmniej 1,2 s,
  bez karty skanu i bez zmiany wysokości stopki.
- Pasek odtwarzania w trzech strefach: lewa (okładka 56 px z poświatą w akcencie, tytuł,
  „wykonawca · album”, klik → widok albumu), środek (losowo, poprzedni, play/pauza,
  następny, powtarzaj; pod spodem czas, suwak, czas całkowity), prawa (głośność,
  przyciski „Miniodtwarzacz”, „Tekst utworu” i kolejka). Formatu pliku pasek nie pokazuje.
- Panel kolejki (M6.5) po prawej, 340 px, przełączany przyciskiem kolejki w pasku
  i Ctrl+Q (wyjście z aplikacji: Ctrl+Shift+Q); stan w gui.ini. Opis w §7.
- Punkty przełamania (`AdwBreakpoint`): poniżej 1180 px panel kolejki jest nakładką
  nad treścią (240 + 340 + treść ≥ 600 px); poniżej 900 px panel boczny chowa się
  (przycisk w nagłówku go wysuwa); poniżej 640 px pasek ukrywa losowo/powtarzaj,
  „Tekst utworu” i suwak głośności.

### Wyłącznik czasowy (bez makiety, M12.4)

```
 „Teraz odtwarzane”:  … ♡ [☾ 28 min] 🔊 ───●──

 ┌ Wyłącznik czasowy ───────────────────┐
 │ Muzyka zatrzyma się za 28 minut      │  ← tylko ustawiony
 │ (15) (30) (45) (60) (90) min         │
 │ Własny czas   [ 25  −  + ]  (Ustaw)  │  5–180 min
 │ Po tym utworze                     ✓ │
 │ Po tym albumie                       │
 │ Na końcu kolejki                     │
 │ (        Anuluj wyłącznik         )  │  ← tylko ustawiony
 └──────────────────────────────────────┘
```

Przycisk (`ApollonSleepButton`) jest tylko w „Teraz odtwarzane”, za sercem, w rozmiarze
ikony głośności; Ustawienia → Odtwarzanie → „Przycisk w „Teraz odtwarzane”” go chowa
(domyślnie widoczny; gui.ini `[sleep] button`). Bez wyłącznika to zwykła ikona księżyca. Ustawiony: ikona
w akcencie, a przy minutach obok liczba — pełne minuty w górę („28 min”), w ostatniej
minucie sekundy („45 s”). Przy utworze, albumie i kolejce liczby nie ma; cel mówi
podpowiedź. Zaznaczenie w okienku pochodzi z demona, wybór zamyka okienko. Gdy nic nie
gra, opcje są nieaktywne z napisem „Najpierw włącz muzykę”. Ctrl+T otwiera okienko w obu
oknach: przy przycisku, a gdy go nie ma, nad paskiem odtwarzania albo na środku mini. Menu grającego utworu ma „Zatrzymaj po bieżącym” albo „Nie zatrzymuj po bieżącym”.

Ustawienia → Odtwarzanie → „Po wyłączniku zamknij apollona” (domyślnie nie; gui.ini
`[sleep] quit`). Bez tego, gdy żadne okno nie ma fokusu, powiadomienie „Wyłącznik zatrzymał
muzykę” (te same warunki i kanał co przy zmianie utworu, bez okładki).

## 6. Komponenty → widżety GTK

| Komponent | Widżet | Klasa | Stany |
| --- | --- | --- | --- |
| Element panelu | `GtkListBoxRow` / przycisk w `GtkListBox` | `.sidebar-item` | zwykły: `text_2`; najechanie: tło `field_bg`, tekst `text`; aktywny: tło `raised`, tekst `text_strong` 600, ikona w akcencie |
| Przycisk główny | `GtkButton` | `.pill .primary` | tło akcent, tekst `on_accent` 600; najechanie: jaśniejszy o ~10%; wciśnięcie: skala 0,97 przez 80 ms; nieaktywny: 40% krycia |
| Przycisk drugorzędny | `GtkButton` | `.pill .secondary` | tło `raised` |
| Przycisk ikony | `GtkButton` z ikoną | `.icon-button` | 44 px, okrągły; tło `raised` albo przezroczyste |
| Play/pauza | `GtkButton` | `.play-button` | biały krąg 44 px (68 px w „Teraz odtwarzane”), ikona `window_bg` |
| Przełącznik (losowo, powtarzaj) | `GtkToggleButton` | `.toggle-icon` | wył.: `text_muted`; wł.: akcent; „jeden utwór” ma ikonę z jedynką. Stan pokazuje wyłącznie to, co potwierdził demon; tooltip i nazwa dla czytnika niosą stan („Powtarzaj: wszystko”), tooltip także skrót (Ctrl+S, Ctrl+R) |
| Serce (Polubione) | `ApollonHeartButton` (`GtkButton`) | `.heart`, w wierszu `.row-heart`, polubiony `.liked` | puste: obrys w `text_muted`, najechanie `text`; polubiony: pełne w akcencie. Opis niżej |
| Pigułki sortowania | `GtkToggleButton` w grupie (`.linked`) | `.segmented` | grupa na `field_bg`, aktywna: `control` + 600 |
| Karta albumu | element `GtkGridView` | `.album-card` | najechanie: przyciemnienie `scrim_cover` + okrągły przycisk Odtwórz 44 px w akcencie w prawym dolnym rogu (150 ms); gra teraz: „halo z płyty” — za okładką powoli (8 s) krążą dwa miękkie światła w `accent` i `glow_2` po przeciwnych stronach, jakby spod okładki przeświecała krawędź obracającej się płyty; na pauzie stoją i przygasają (bez plakietki z napisem); brak okładki: tło `field_bg` + ikona nuty |
| Wiersz utworu | wiersz `GtkColumnView` / `GtkListView` | `.track-row` | najechanie: tło `field_bg`, numer → ikona play; gra teraz: tło `accent_tint`, tytuł i wykonawca w akcencie 600, w miejscu numeru animowane trzy słupki (zatrzymane na pauzie); zaznaczony: tło `raised` + wewnętrzna ramka 1 px `control` |
| Suwak pozycji/głośności | `GtkScale` | `.progress`, `.volume` | spoczynek: tor 4 px bez gałki; najechanie/przeciąganie: tor 6 px + biała gałka 14 px z cieniem |
| Plakietka formatu | `GtkLabel` | `.format-badge` | ramka 1 px `control`, promień 6, 11/600, np. „FLAC 24/96”, „MP3 320” |
| Pole wyszukiwania | `GtkSearchEntry` | `.search` | tło `field_bg`; fokus: pierścień 2 px w akcencie |
| Nagłówek sekcji | `GtkLabel` | `.label-caps` | patrz typografia |
| Pasek postępu skanu | `GtkProgressBar` | `.scan-progress` | tor 6 px `control`, wypełnienie akcent |
| Mozaika playlisty | `ApollonPlaylistCover` (węzeł `playlistcover`) | `.playlist-hero-cover`, `.playlist-card-cover`, `.sidebar-playlist-cover` | okładki pierwszych różnych albumów z okładką w kolejności playlisty: ≥ 4 → 2×2 z pierwszych czterech, 1–3 → okładka pierwszego, 0 → tło `field_bg` + ikona listy w `text_muted`; własna okładka playlisty zastępuje mozaikę wszędzie; rysowana z miniatur 256/512, bez plików na dysku |
| Wiersz playlisty | wiersz `GtkListView` | `.playlist-row` | jak wiersz utworu; niedostępny (pliku nie ma w bibliotece): tekst `text_muted`, miniatura 50 %, bez play, podpowiedź „Brak pliku”; linia wstawienia przy przeciąganiu: 2 px w akcencie u góry (`.drop-before`) albo u dołu (`.drop-after`) wiersza |

| Kafelek „Wróć do” | `ApollonHomeTile` (`GtkButton`) w `ApollonCardRow` | `.home-tile` | 64 px wysokości, tło `surface`, promień 12; po lewej okładka (album, mozaika albo gradient Polubionych) na całą wysokość, nazwa 14/600 w jednej linii; najechanie: tło `raised` i przycisk Odtwórz 36 px w `accent` (`.home-tile-play`, także przy fokusie); pusta playlista bez Odtwórz |

Fokus klawiatury na przyciskach: pierścień 2 px `focus_ring` z odstępem 2 px (podwójny
cień jak w arkuszu systemu). Fokus nie może zniknąć przez własny CSS. Ten sam pierścień
mają karty, wiersze list, pola nazw, gałki suwaków i kafle motywów; wyjątkiem są pola
tekstowe (pierścień w akcencie). Okładka w pasku ma pierścień jako `outline`, bo jej
poświata zasłaniałaby cień.

Tab zatrzymuje się na każdej liście i siatce raz (na elemencie), a w jej środku chodzą
strzałki; samo wejście Tabem do panelu bocznego nie zmienia widoku. Test `focus`
przechodzi Tabem główne ekrany w trzech motywach i szuka pierścienia w pikselach.

### Serce (M12.1)
Jeden przycisk wszędzie. W wierszach (album, Utwory, playlista, kolejka, wyniki) stoi przed
„…” i pokazuje się jak „…”: przy najechaniu na wiersz i na zaznaczonym wierszu, a polubiony
zawsze. Miejsce zajmuje stale, więc nic się nie przesuwa; nie bierze fokusu (klawiatura ma
menu i Ctrl+L). W pasku stoi za tytułem, w miniodtwarzaczu przy tytule, a w „Teraz
odtwarzane” przed głośnością i w tym samym rozmiarze co jej ikona; tam bierze fokus; bez utworu albo bez połączenia nieaktywny.
Zmienia się od razu po kliknięciu, a błąd demona go cofa (toast z treścią błędu). Kliknięcie
i Ctrl+L nie pokazują toastu, menu i upuszczenie pokazują. Dla czytnika ekranu to
przełącznik: stan „wciśnięty” i nazwa „Dodaj do Polubionych” / „Usuń z Polubionych”,
taka sama w podpowiedzi.

### Wykres słupkowy (M11.2)
`ApollonBarChart` (węzeł `barchart`): jedna seria w akcencie motywu, bez legendy i animacji.
Słupek najwyżej 24 px, góra zaokrąglona 4 px, odstęp ≥ 2 px (przy 365 słupkach ustępuje do
⅓ kolumny). Najwyżej cztery linie podziałki 1 px `border` z okrągłym krokiem, podpisy 12 px
`text-muted` cyframi stałej szerokości; podpisy, które by się nakładały, znikają. Najechanie
podświetla całą kolumnę (`raised`) i pokazuje dymek „wt. 23 grudnia · 2 godz. 14 min”.
Klawiatura: Tab na wykres, ←/→, Home/End; opis słupka zastępuje opis pod tytułem i jest
opisem dostępności. Wygląd w węzłach-wzorcach `.chart-bar`, `.chart-column`, `.chart-line`,
`.chart-axis`, `.chart-tick`.

### Mapa nawyków (M11.3)
`ApollonHeatmap` (węzeł `heatmap`): siatka 7 × 24, pola wysokości 20 px, promień 4,
odstęp 2 px, bez animacji. Jeden odcień — akcent motywu: poziom 0 (cisza) to `raised`, 1–3
akcent z kryciem `heat_1…3_opacity`, 4 pełny akcent; poziom to ćwiartka najmocniejszego pola
okresu. Podpisy 12 px `text-muted`: dni z lewej, godziny co trzy pod siatką; pod nią
legenda „mniej ▢▢▢▢▢ więcej”. Najechanie albo klawiatura (strzałki, Home/End) obwodzi pole
ramką 2 px `text-strong`; dymek „środa, 21:00–22:00 · 6 godz. w tym roku”. Opis wybranego
pola, a bez niego wniosek z całości, jest podpisem i opisem dostępności. Wygląd w węzłach
`.heat-cell.heat-0…4`, `.heat-mark`, `.chart-axis`, `.chart-tick`; rysowanie wspólne
z wykresem (`chart_style`).

### Menu kontekstowe (M6.4)
Jedno menu utworu we wszystkich listach (widok albumu, Utwory, strona playlisty, kolejka
w „Teraz odtwarzane”) i jedno menu albumu (karta siatki, „…” w nagłówku albumu).
Otwiera je prawy klik, Shift+F10, klawisz Menu (na wierszu z fokusem) i przycisk „…”
(`.row-more`, ikona 16 px, `view-more-symbolic`) w ostatniej kolumnie wiersza —
niewidoczny, pokazuje się przy najechaniu na wiersz, na zaznaczonym wierszu i przy
najechaniu na sam przycisk; nie bierze fokusu (klawiatura ma Shift+F10).
Pozycje, w sekcjach oddzielonych kreską:
1. Odtwórz następne · Dodaj do kolejki · Dodaj do playlisty ▸ · Dodaj do Polubionych
   (albo „Usuń z Polubionych”, gdy polubiony jest cały cel: zaznaczenie albo album)
2. Przejdź do albumu (gdy jeden album; nie na stronie tego albumu) · Przejdź do
   wykonawcy (gdy jeden wykonawca) · Pokaż w folderze (jeden utwór albo album)
3. Usuń z tej playlisty (tylko na playliście)

Podmenu „Dodaj do playlisty”: najwyżej 10 ostatnio zmienianych playlist, potem
„Nowa playlista…” i — gdy playlist jest więcej — „Wszystkie playlisty…” (dialog z polem
szukania i listą, `.playlist-picker`). Menu działa na zaznaczeniu, jeśli kliknięty wiersz
jest zaznaczony, inaczej na samym wierszu (prawy klik zaznacza go). Ctrl+klik, Shift+klik
i Ctrl+A zaznaczają wiele; dwuklik i Enter grają jak dotąd. Duplikaty przy dodawaniu do
playlisty: dialog „Dodać mimo to?” (Dodaj / Pomiń duplikaty; zamknięcie = pomiń). Po
każdym poleceniu toast z liczebnikiem („Dodano 3 utwory do „Wieczór””).

## 7. Ekrany

### Start (bez makiety, M12.3)

```
 Dobry wieczór
 ┌────┬──────────────┐ ┌────┬──────────────┐ ┌────┬──────────────┐ ┌────┬──────────────┐
 │ ♥  │ Polubione    │ │okł.│ Album A    ▶ │ │moz.│ Na lato      │ │okł.│ Album B      │
 └────┴──────────────┘ └────┴──────────────┘ └────┴──────────────┘ └────┴──────────────┘
 ┌────┬──────────────┐ ┌────┬──────────────┐ ┌────┬──────────────┐ ┌────┬──────────────┐
 │okł.│ Album C      │ │okł.│ Album D      │ │moz.│ Do pracy     │ │okł.│ Album E      │
 └────┴──────────────┘ └────┴──────────────┘ └────┴──────────────┘ └────┴──────────────┘

 Ostatnio dodane                               rząd kart albumów (jak w siatce)

 Twój tydzień                                                    Zobacz statystyki
 [ CZAS SŁUCHANIA ]  [ (okrągła) WYKONAWCA TYGODNIA ]  [ (okładka) ALBUM TYGODNIA ]

 Dawno niesłuchane                             rząd kart, podpis „ostatnio w marcu 2026”

 Polubione ostatnio                                              Pokaż wszystkie
 miniatura  tytuł / wykonawca                   czas  ♥  …       5 wierszy
```

Pierwszy widok w panelu (`go-home-symbolic`) i domyślny po uruchomieniu; „Widok startowy:
Ostatnio otwarty” w Ustawieniach → Wygląd wraca do widoku z poprzedniego razu
(`[view] start=last` w gui.ini). Złożony z istniejących części: karty i rzędy jak
w Wynikach, kafelki i podpisy jak w Statystykach, wiersze jak w Wynikach. Akcent motywu,
nie okładki. Pusta sekcja znika razem z nagłówkiem. Definicje sekcji: DATABASE.md
„Strona startowa”.

- **Powitanie** (`.title-view`): „Dzień dobry” 5:00–17:59, „Dobry wieczór” 18:00–4:59.
- **„Wróć do”** (bez nagłówka, zaraz pod powitaniem): Polubione zawsze pierwsze, potem
  albumy i playlisty razem, od ostatnio używanych. Najwyżej 8 kafelków w 4 kolumnach;
  przy 3 i 2 kolumnach 6. Klik otwiera, Odtwórz na najechaniu gra.
- **Ostatnio dodane**, **Dawno niesłuchane**: tyle kart, ile mieści się w jednym rzędzie.
- **Twój tydzień**: od poniedziałku, jak tydzień w Statystykach, do których prowadzi link.
  W wąskiej treści kafelki stoją jeden pod drugim.
- **Polubione ostatnio**: pięć wierszy z sercem i „…”.
- Album i wykonawca otwierają się na stosie Startu („wstecz” wraca), playlista i Polubione
  w widoku Playlisty. Menu i przeciąganie albumów jak w siatce; playlisty, jak wszędzie,
  bez menu.
- **Bez przeskakiwania:** strona odświeża się po skanie, zmianie polubionych i playlist
  oraz po końcu utworu (najwyżej raz na 30 s). Dopóki wskaźnik albo fokus klawiatury jest
  w sekcji, jej kolejność czeka; liczby tygodnia zmieniają się od razu.
- Przy pierwszym pokazaniu dwie dolne sekcje dochodzą klatkę po górnych.
- Pusta biblioteka: ekran „Pusta biblioteka i skan” zamiast strony. Zanim biblioteka się
  wczyta, treść jest pusta (bez ekranu ładowania).

### Albumy (`albumy.png`)
Nagłówek: „Albumy” (`.title-view`) i pod nim „248 albumów · 3 104 utwory · 214 godzin
muzyki” (`.secondary`, `text_muted`). Po prawej grupa sortowania: Wykonawca, Tytuł, Rok,
Ostatnio dodane. Siatka kart: okładka 1:1, pod nią tytuł (`.item-title`, jedna linia
z wielokropkiem) i „wykonawca · rok”. Grający album ma „halo z płyty” wokół okładki (§5).

### Widok albumu (`album.png`)
Przycisk „‹ Albumy” (powrót). Nagłówek: okładka 200 px (wąsko mniejsza, §4; promień 12, cień + słaba poświata
w akcencie), obok etykieta „ALBUM” w akcencie, tytuł (`.title-album`), wiersz „Wykonawca
(link) · rok · N utworów na K płytach · czas”, przyciski: Odtwórz (główny), Losowo
(drugorzędny), „…” (ikona) i plakietka formatu. Lista: nagłówek „# / Tytuł / Czas”,
przy albumach wielopłytowych nagłówki „PŁYTA 1”, „PŁYTA 2”. Wykonawca utworu pokazywany
po tytule tylko, gdy różni się od wykonawcy albumu (np. „feat. Wilga” w `text_muted`).

### Utwory (`utwory.png`)
Tabela: miniatura 36 px, Tytuł, Wykonawca, Album, Rok, Czas, Dodano. Aktywna kolumna
sortowania ma nagłówek w `text` 600 i strzałkę. Wiersze 48 px. Pole filtrowania po prawej
nad tabelą. Stany wierszy jak w sekcji 6.

### Playlisty (bez makiety, M6.3)
Panel: sekcja „TWOJE PLAYLISTY” z przyciskiem „+” (ikona 28 px, okrągła, `text_muted`,
najechanie `field_bg`) — tworzy „Nowa playlista N” i otwiera ją z nazwą w edycji — i obok
takim samym „Importuj playlistę…” (ikona otwierania pliku, M6.7). Wiersz
playlisty 40 px: mozaika 28 px (promień 6), nazwa; wiersz otwartej playlisty jak aktywny
element panelu (`raised`, `text_strong` 600). Widok „Playlisty” (korzeń): „Playlisty”
(`.title-view`), „N playlist”, „Nowa playlista” (drugorzędny) i siatka kart jak albumy
(mozaika 1:1, promień 10, nazwa, „N utworów”); bez playlist — stan pusty jak `start.png`.

Strona playlisty jak widok albumu: „‹ Playlisty”, mozaika 200 px (wąsko mniejsza, §4; promień 12, cień
i poświata jak okładka albumu), „PLAYLISTA” w akcencie, nazwa (`.title-album`, klik =
zmiana nazwy w miejscu, Enter zatwierdza, Esc wraca), opis (`.body`, `text_2`, tylko gdy
jest), „N utworów (K niedostępnych) · czas”, Odtwórz / Losowo / „…” (Zmień nazwę,
Zmień okładkę…, Usuń własną okładkę — aktywne, gdy playlista ją ma, Usuń
playlistę — z potwierdzeniem, Eksportuj…). Lista: „# / miniatura / Tytuł / Wykonawca
/ Album / Dodano / Czas”, wiersze 44 px. Kolejność zmienia przeciąganie (wszystkie
zaznaczone, jeśli łapany wiersz jest zaznaczony) i Alt+↑/↓; Delete usuwa zaznaczone.

Okładka na stronie jest przyciskiem: klik otwiera wybór obrazu JPEG albo PNG. Najechanie
i fokus klawiatury przyciemniają ją (`scrim_cover`) i pokazują u dołu pigułkę „Zmień
okładkę” z ołówkiem (`play_bg` / `on_play`), krycie 150 ms. Obraz niekwadratowy jest
przycinany do środka.

Import i eksport M3U (M6.7):
- Import: przycisk w panelu (okno wyboru, kilka plików naraz) albo plik .m3u/.m3u8
  upuszczony na okno (ten sam cel co folder do biblioteki). Powstaje playlista z nazwą
  z `#PLAYLIST` albo pliku i otwiera się; toast „Zaimportowano 48 z 50 utworów (2 nie
  znaleziono)”, adresy internetowe dopisane jako pominięte.
- Pozycja, której pliku nie ma w bibliotece, ale jest na dysku: tytuł z nazwy pliku,
  w kolumnie Album „Poza biblioteką”, dymek ze ścieżką, gra normalnie (klasa
  `.outside` na wierszu). Bez pliku — niedostępna jak dotąd.
- Eksport („…” → Eksportuj…): okno z przełącznikiem „Ścieżki względne” (ostatni wybór
  zostaje do końca sesji), potem okno zapisu z nazwą playlisty (znaki zabronione
  w Windowsie → `_`, `.m3u8`); toast „Zapisano N utworów do „…””.

Przeciąganie na panel (M6.4): utwory (wiersze albumu, Utworów, playlisty — całe
zaznaczenie, gdy łapany wiersz jest zaznaczony) i karta albumu dają się upuścić na
wiersz playlisty w panelu. Wiersz pod kursorem: tło `accent_tint` i wewnętrzna ramka
1 px w akcencie (`.drop-target`); przeciągany wiersz ma 50 % krycia (`.dragging`).
Upuszczenie robi to samo co „Dodaj do playlisty” (duplikaty, toast). Przeciąganie
zostaje wewnątrz apollona (własny typ danych — pola tekstowe go nie przyjmują).

### Polubione (bez makiety, M12.1)
Stała playlista: pierwsza pozycja w „TWOJE PLAYLISTY” i pierwsza karta w siatce, także gdy
nie ma żadnej innej playlisty (podpowiedź o tworzeniu playlist stoi wtedy pod kartą).
Okładka we wszystkich rozmiarach to gradient 135° `accent` → `glow_2` z pełnym sercem
w `on_accent` (≥ 3:1 w każdym motywie), rysowany z CSS, bez plików.
Strona jak strona playlisty, z różnicami:
- bez zmiany nazwy, okładki, usuwania i przestawiania; w „…” tylko „Eksportuj…”;
- kolumna „Polubiono” zamiast „Dodano”; nagłówki kolumn sortują, drugi klik odwraca,
  aktywny ma strzałkę. Każde otwarcie zaczyna od ostatnio polubionych. Odtwórz i dwuklik
  grają w widocznej kolejności;
- Delete cofa polubienie; utwory i album upuszczone na stronę albo na wiersz panelu
  zostają polubione (`.drop-target`);
- pusto: „Nie masz jeszcze polubionych utworów” i podpowiedź o sercu i Ctrl+L.

### Wykonawcy (`wykonawcy.png`)
Siatka okrągłych awatarów (okładka pierwszego albumu wykonawcy przycięta do koła), nazwa,
„N albumów · M utworów” (odmiana liczebników!). Grający wykonawca: pierścień 3 px w akcencie.
Sortowanie: A–Z, Najczęściej słuchani (z tabeli `plays`), Liczba albumów.

### Teraz odtwarzane (`teraz.png`)
Pełny widok bez panelu bocznego i bez paska odtwarzania (sterowanie jest w środku).
Tło: mocniejsza poświata (krycie 30–35%) + `scrim_view`, nad nimi rozmyta okładka
(M7, §8) z własnym `scrim_view`. U góry: „˅ Zwiń”, napis „Teraz odtwarzane ·
z albumu X”, przełącznik panelu Kolejka/Tekst. Środek: okładka 400 px (miniatura 1024 px,
promień 18, duży cień), obok tytuł `.display`, „Wykonawca ·
Album · rok” (linki), plakietki (FLAC, 24 bit / 96 kHz, Stereo, ReplayGain), duży suwak
z gałką, czasy (pozostały czas ze znakiem minus), przyciski (play 68 px), serce i głośność.
Po prawej panel kolejki 300 px na półprzezroczystym tle: „TERAZ” (wiersz w `accent_tint`)
i „DALEJ · N UTWORÓW”.
Plakietka ReplayGain pokazuje wzmocnienie zastosowane przez demona, po ograniczeniu
szczytem, i jego źródło: „ReplayGain −6,5 dB · album”, „· utwór” albo „· bez tagów”.
Nie ma jej, gdy wyrównywanie jest wyłączone i gdy utwór bez tagów gra bez zmiany (0 dB).

### Pliki bez tagów (bez makiety, M12.7)

- **Pasek** (`.untagged-bar`, pod paskiem tytułu, nad widokami; nie toast): „Znaleziono
  12 plików bez tagów” z przyciskami „Rozpoznaj” (`.pill.primary`) i „Nie teraz”; w trakcie
  „Rozpoznawanie plików: 5 z 12”, postęp i „Anuluj”; potem „Propozycje tagów czekają na
  sprawdzenie: 8 plików” i „Przejrzyj” albo powód przerwania. „Nie teraz” chowa pasek do
  wzrostu liczby. Ustawienie „Pytaj o rozpoznawanie plików bez tagów” wyłącza go całkiem.
- **Zgoda**: pierwsze „Rozpoznaj” mówi, co i dokąd trafia. Bez klucza AcoustID okno daje
  „Otwórz ustawienia” albo „Tylko z nazw plików” (bez sieci).
- **Przegląd** (`ApollonProposalsDialog`): grupy po albumie (okładka 44 px, tytuł, wykonawca ·
  rok · liczba plików), potem „Bez albumu” i „Nie rozpoznano” („Spróbuj ponownie”). Wiersz:
  zaznaczenie, nazwa pliku, propozycja, pewność, źródło, edycja. Pewność to kropki i słowo
  („●●○ średnia”), nigdy sam kolor. Zaznaczona jest na starcie tylko wysoka. Zaznaczenie
  nagłówka dotyczy całej grupy, jego edycja wspólnych pól albumu.
- **Zapis**: stopka mówi z góry, co zrobi „Zastosuj zaznaczone”: „Tagi zostaną zapisane w 8
  plikach.” albo, przy wyłączonym zapisie, „Tagi 8 plików trafią tylko do biblioteki, pliki
  się nie zmienią.” Potem na miejscu postępu rozpoznawania „Zapisywanie tagów: 3 z 8”
  z „Anuluj”, a na końcu jeden toast: ile zapisano, ile jest tylko w bibliotece, ile czeka
  i ile pominięto wraz z powodem. Zapisane wiersze znikają z listy.
- Zostają wiersze z powodem w miejscu źródła: „Czeka, bo plik jest używany” (zaznaczony;
  odznaczenie wycofuje zlecenie) i „Pominięto: plik ma już tagi” (odznaczony).
- Ustawienia → Biblioteka: „Zapisuj tagi do plików” i, gdy jest co cofnąć, „Cofnij ostatnie
  tagowanie” z liczbą plików i datą oraz pytaniem przed cofnięciem.

### Panel tekstu (bez makiety, M8.2)
W „Teraz odtwarzane” w miejscu panelu kolejki, na tym samym tle; przełącznik
„Kolejka / Tekst” pokazuje najwyżej jeden z nich, ponowne kliknięcie chowa. Wybór
zostaje (`[now] panel` w gui.ini: `queue`, `lyrics`, `none`). Przycisk „Tekst utworu” na
pasku odtwarzania, między miniodtwarzaczem a kolejką, otwiera „Teraz odtwarzane” od razu
z tekstem; bez utworu jest nieaktywny.
- Szerokość 420 px (kolejka 342 px z odstępami); 80 px oddaje okładka, 400 → 320 px, więc
  próg wąskiego układu (1220 px) zostaje. Węziej panel zastępuje środek, jak kolejka.
- Nagłówek: „TEKST” (`.label-caps`) i korekta przesunięcia dla bieżącego utworu:
  „−0,5 s” (tekst wcześniej), wartość (`.caption`, tylko niezerowa), „+0,5 s” (później);
  skróty `[` i `]`. Granica ±60 s. Pamiętana per uri w `lyrics-offsets.tsv` obok gui.ini;
  pliku .lrc nikt nie zmienia. Przy tekście bez czasów korekty nie ma.
- Tekst synchronizowany: linie `.heading` w 22 px / 700, odstęp 8 px, zawijane. Minione
  `text_muted`, bieżąca w akcencie (z okładki), przyszłe `text_2`; przerwa „· · ·”. Stany
  różnią się tylko kolorem, więc zmiana linii nie rusza układu. Najechanie: tło `raised`.
  Klik i Enter przewijają utwór do początku linii.
- Bieżąca linia stoi środkiem na 1/3 wysokości panelu. Przewinięcie ręką (kółko, pasek,
  strzałki) wstrzymuje przewijanie i pokazuje u dołu „Wróć do bieżącej linii”; widok
  wraca przyciskiem, kliknięciem linii albo po 5 s grania bez ruchu — na pauzie nie wraca
  sam, żeby dało się czytać.
- Tekst bez czasów: `.body` w `text`, bez podświetlenia i klikania, zwykłe przewijanie.
- Stany: „Brak tekstu dla tego utworu” z nazwą pliku .lrc, który wystarczy położyć obok;
  „Wczytuję tekst…” dopiero po 300 ms (zwykle trwa to kilka ms); „Nie da się wczytać
  tekstu” z powodem; „Brak połączenia z apollond”.
- LRCLIB (M8.4) w stanie „Brak tekstu”, pod opisem: przycisk `.pill` „Szukaj tekstu
  w LRCLIB” i `.caption .muted` z tym, co trafi do serwera. W trakcie: „Szukam w LRCLIB…”,
  spinner, przycisk nieaktywny. Potem tekst albo „LRCLIB nie ma tego tekstu” („Szukaj
  jeszcze raz”) albo „Nie udało się pobrać tekstu z LRCLIB” („Spróbuj ponownie”). Plik bez
  tagów: przycisk nieaktywny z wyjaśnieniem.
- Pobrany tekst ma pod listą podpis „Tekst: LRCLIB” (`.caption .muted`), a w nagłówku menu
  `view-more-symbolic` z „Zapisz jako .lrc obok utworu”. Dla .lrc i tagu nie ma obu.
- Nowa bieżąca linia jest ogłaszana czytnikowi ekranu raz, przy zmianie, tylko w czasie
  grania i przy widocznym panelu.

### Panel kolejki (bez makiety, M6.5)
Prawa kolumna okna (`AdwOverlaySplitView`, `sidebar-position: end`), tło `raised`
z krawędzią 1 px `control` po lewej, nagłówek „Kolejka” z „×”. Ten sam widżet
(`ApollonQueuePanel`) co kolejka w „Teraz odtwarzane”, na jednym modelu:
- „TERAZ”: bieżący utwór (okładka 48 px, wiersz w `accent_tint`);
- „DALEJ · N UTWORÓW” z płaskim przyciskiem „Wyczyść” (aktywny przy aktualnej,
  niepustej reszcie) — usuwa wszystko za bieżącym, toast „Usunięto N utworów
  z kolejki” z „Cofnij”;
- lista z sekcjami „Następne w kolejce” (dodane przez „Odtwórz następne”, tuż za
  bieżącym) i „Dalej” — nagłówki tylko, gdy pierwsza sekcja nie jest pusta;
- zaznaczanie wielu, dwuklik/Enter = graj od tej pozycji, menu z „Usuń z kolejki”,
  Delete, Alt+↑/↓ (ciągły blok), przeciąganie z linią wstawienia (2 px akcentu)
  i autoprzewijaniem; utwory i albumy z biblioteki upuszczone na panel wchodzą
  w miejsce linii (pod listą: na koniec). Usunięcie więcej niż jednego utworu
  też daje „Cofnij”.
- Zmiana utworu nie przewija listy (ubywa tylko wiersz z góry); zmiana kolejki
  w trakcie przeciągania anuluje upuszczenie z toastem.
- Poniżej 1180 px panel wysuwa się nad treść (nakładka), zamiast ją ściskać.

### Wyniki wyszukiwania (bez makiety, M6.6)
Strona „Wyniki” w miejscu treści, otwierana pisaniem w polu „Szukaj w bibliotece”
(Ctrl+F); lista widoków w panelu jest wtedy bez zaznaczenia. Esc (w polu albo
w wynikach) czyści pole i wraca do poprzedniego widoku; strony albumu, wykonawcy
i playlisty na stosach zostają. Klik widoku w panelu zamyka wyniki, tekst zostaje.
- Góra: „Najlepszy wynik” (karta `surface`, promień 12, okładka kwadrat 96 px — wykonawca
  okrągła; karta w naturalnym rozmiarze, nie rozciąga się do wysokości ani szerokości utworów, playlista mozaika — tytuł 28 px, rodzaj „Album · X”/„Utwór · X”, przy
  utworze i albumie okrągły przycisk Odtwórz w akcencie) obok „Utworów” (5 wierszy
  jak w albumie, „Pokaż wszystkie” → pełna lista z powrotem „Wszystkie wyniki”).
  Poniżej 760 px szerokości treści najlepszy wynik nad utworami.
- Albumy, Wykonawcy, Playlisty: po jednym rzędzie kart z siatek — tyle, ile się
  mieści; sekcje bez wyników znikają.
- Pusto: „Brak wyników dla „…”” z podpowiedzią (ikona szukania).
- Klawiatura: ↓ z pola na najlepszy wynik, ↑ z niego do pola; Enter w polu gra
  albo otwiera najlepszy wynik pełnej frazy (także gdy wynik jeszcze nie doszedł);
  fokus na karcie pokazuje przycisk Odtwórz. Menu kontekstowe i przeciąganie jak
  w siatkach i listach.

### Statystyki (bez makiety, M11.2–M11.3)
```
 Statystyki                         ( Tydzień | Miesiąc | Rok | Cały czas )
 Porównanie z poprzednimi 28 dniami            ‹   grudzień 2026   ›
 ───────────────────────────── przewijane ─────────────────────────────────
 [ CZAS SŁUCHANIA ]  [ ODSŁUCHANIA ]  [ DNI ZE SŁUCHANIEM ]
 [ UTWORY         ]  [ WYKONAWCY   ]  [ ALBUMY            ]
 Dzień po dniu       wykres słupkowy, pod tytułem średnia i najlepszy dzień
 Kiedy słuchasz      wniosek, mapa nawyków, legenda
 Dni z rzędu         [ NAJDŁUŻEJ W OKRESIE ] [ NAJDŁUŻEJ W HISTORII ] [ TRWA TERAZ ]
 Najczęściej słuchane utwory      10 wierszy
 Najczęściej słuchane albumy      rząd kart
 Najczęściej słuchani wykonawcy   rząd okrągłych kart
 Odkrycia            liczby, 10 utworów, rząd okrągłych kart
```
- Nagłówek stoi, przewija się reszta. Okres: `.segmented`; strzałki ‹ › zmieniają go na
  poprzedni i następny, wstecz do pierwszego wpisu historii, naprzód do dzisiaj; przy „Cały
  czas” obie gasną. Etykieta: „tydzień 21–27 grudnia” (rok tylko, gdy inny niż bieżący),
  „grudzień 2026”, „2026”, „od 3 stycznia 2024”. Zmiana rodzaju okresu zostaje przy
  oglądanym czasie. Rodzaj okresu jest w gui.ini, przesunięcie strzałkami nie.
- Liczniki: karty `surface`, promień 16, etykieta 11 px wersalikami, liczba 24 px / 700,
  pod nią zmiana słowami i znakiem, bez koloru: „+12 % · było 190 godz.”, „−5 % · było
  3 267”, „bez zmian”, „poprzednio 0”. Trwający okres porównuje się z tyloma samymi dniami
  poprzedniego (podtytuł mówi z iloma). „Cały czas” nie ma porównania.
- Wykres (`ApollonBarChart`, §6): słupek na dzień; „Cały czas” — na tydzień, a po dwóch
  latach historii na miesiąc. Średnia liczy dni od początku historii do dzisiaj.
- „Kiedy słuchasz” (§6): „Najczęściej słuchasz w środy wieczorem · szczyt: środa,
  21:00–22:00 (6 godz.)”. Dzień pada tylko, gdy wyraźnie wystaje (≥ 1,2 średniej tej pory);
  dla tygodnia i minionych okresów „Najwięcej słuchania: …”.
- „Dni z rzędu”: trzy karty jak liczniki, z datami; „Cały czas” bez pierwszej.
- „Odkrycia”: „12 nowych utworów · 3 nowych wykonawców”; w wierszu zamiast czasu dzień
  pierwszego odsłuchania, na karcie „4 marca · 5 odsłuchań”. W okresie, w którym zaczyna się
  historia, podpis mówi, że nowe jest wszystko. Przy „Całym czasie” sekcji nie ma.
- Utwory: miejsce, miniatura, tytuł i wykonawca, odsłuchania, czas, „…”. Karty jak
  w siatkach, tyle, ile się mieści, z podpisem „1 · 24 odsłuchania”. Klik albumu i wykonawcy
  otwiera stronę na stosie Statystyk; utwór gra po dwukliku, Enterze albo z miniatury.
- Poza biblioteką (plik usunięty): wyszarzone, tooltip „Poza biblioteką”, bez akcji i menu.
- W trakcie oglądania liczby odświeżają się najwyżej co 30 s, a kolejność rankingów stoi;
  nowa przychodzi przy wejściu do widoku, zmianie okresu i po skanie.
- Pusto: „Za mało słuchania w tym okresie”. Poniżej 760 px szerokości treści okres jest pod
  tytułem, a liczniki w dwóch kolumnach, serie jedna pod drugą;
  poniżej 520 px wiersz utworu ma jedną kolumnę: odsłuchania, a w odkryciach dzień.

### Pusta biblioteka i skan (`start.png`)
Na środku: koło 88 px z ikoną folderu w akcencie, „Twoja biblioteka jest pusta”, opis,
przycisk „Dodaj folder z muzyką”, podpowiedź o przeciąganiu folderu. Po dodaniu folderu
pojawia się karta skanu: „Skanuję C:/Muzyka…”, przycisk „Przerwij”, pasek postępu,
„4 512 z 10 023 plików · 120 nowych · albumy pojawiają się na bieżąco”. Pasek odtwarzania
w stanie pustym: wyśrodkowany tekst „Nic nie gra — wybierz album, żeby zacząć”. Poświaty brak.

### Stany puste i błędy (M7.4)
Jeden widżet (`ApollonEmptyState`) w stylu pustej biblioteki: ikona w kole, tytuł, jedno
zdanie co zrobić, ewentualnie przycisk. W panelu kolejki wersja `.compact`, bez koła.
Mają go: Albumy, Wykonawcy, Utwory (także filtr bez trafień), Playlisty, pusta playlista,
wyniki wyszukiwania, kolejka („Kolejka jest pusta”; gdy coś gra, a dalej nic nie ma:
„Nic więcej w kolejce”), Statystyki (okres bez słuchania) i brak połączenia z demonem. Widok nie pokazuje
stanu pustego, zanim biblioteka zostanie odczytana.

### Miniodtwarzacz (`mini.png`, M5)
Okno 380×140 px na `surface`: okładka 108 px z cieniem, tytuł, wykonawca, przyciski
poprzedni / play / następny, cienki pasek postępu 3 px z czasem. W prawym górnym rogu
„Otwórz pełne okno”. Mała poświata w akcencie za okładką.

Bez paska tytułu systemu: okno przeciąga się za całą powierzchnię. W prawym górnym
rogu trzy przyciski 28 px — „Zawsze na wierzchu” (przełącznik, włączony w akcencie),
„Otwórz pełne okno”, „Zamknij” — widoczne tylko na najechaniu okna albo z fokusem
klawiatury (krycie 150 ms, bez zmiany układu); na najechaniu dostają tło `surface`,
które zasłania koniec tytułu. Pasek postępu ma tor 3 px, ale obszar kliknięcia ≥ 16 px;
gałka jak na pasku odtwarzania — tylko na najechaniu. Pierwsze otwarcie: prawy dolny
róg obszaru roboczego ekranu (nad paskiem zadań). Na pasku odtwarzania przycisk
„Miniodtwarzacz” (Ctrl+M) przed „Kolejką”.

Od M8.5 rząd przycisków ma pięć pozycji (czego makieta nie pokazuje): losowo, poprzedni,
play, następny, powtarzaj — przełączniki 36 px po bokach, rozmiar okna bez zmian.

Od M12.4 prawy klik albo Shift+F10 otwiera menu: „Wyłącznik czasowy…” i „Zatrzymaj po
bieżącym”. Stan wyłącznika widać w okienku.

### Powiadomienie o zmianie utworu (M5)
Toast systemu: tytuł, w drugiej linii „wykonawca · album” (jak podtytuł paska), okładka
256 px jako logo. Bez dźwięku (gra muzyka). Tylko gdy żadne okno apollona nie ma fokusu
i zmiana nie przyszła z kliknięcia w apollonie: automatyczne przejście, klawisze
multimedialne, apollonctl. Zmiana na pauzie pokazuje się przy wznowieniu. Nowe
powiadomienie zastępuje poprzednie (jeden wpis w centrum powiadomień), wygasa po
długości utworu + 1 min. Kliknięcie przywraca ostatnio używane okno (mini albo główne).
Wyłączenie: `[notifications] enabled=false` w gui.ini (Ustawienia → Powiadomienia).

### Pasek zadań Windows (bez makiety, M12.5)
Wygląd rysuje system, my dajemy treść. Oba okna (główne i mini) mają to samo.

- **Pod miniaturą okna** trzy przyciski: Poprzedni, Odtwórz albo Wstrzymaj, Następny.
  Nieaktywne bez połączenia z apollond i gdy nic nie jest wczytane.
- **Postęp na ikonie:** zielony, gdy muzyka gra, żółty podczas pauzy. Bez postępu, gdy nic
  nie gra albo długość utworu jest nieznana. Do wyłączenia w Ustawienia → Wygląd.
- **Lista skoków** (prawy klik na ikonie): „Ostatnio odtwarzane”, do 8 albumów i playlist
  w kolejności „Wróć do” (§7 „Start”), bez Polubionych; klik otwiera stronę i gra od
  początku. Niżej zadania: Odtwórz/Wstrzymaj, Następny, Poprzedni, Miniodtwarzacz. Trzy
  pierwsze nie wyciągają okna na wierzch; gdy apollon nie działa, uruchamiają go.
  Pozycja usunięta z listy wraca dopiero po ponownym użyciu albumu albo playlisty.

### Ustawienia (bez makiety, M7.6)
`AdwPreferencesDialog` nad głównym oknem (Ctrl+, albo przycisk na dole panelu bocznego),
sześć stron w przełączniku. Każda zmiana działa od razu, bez „Zapisz”. Kolory biorą się
ze zmiennych libadwaita ustawionych na nasze tokeny; tekst wierszy 14 px, opisy 13 px,
nagłówki grup 16/700.

- **Wygląd:** siatka miniatur (`.theme-tile`, węzeł `themepreview`) rysowanych z tokenów
  pliku motywu — sama miniatura niczego nie ładuje. Automatyczny jest dzielony na pół:
  Ciemny i Jasny. Motyw zmienia się po kliknięciu, nigdy na najechaniu; wybrany ma ramkę
  2 px w akcencie. Motyw z błędem ma pod nazwą „Błąd w linii N” i nie daje się wybrać
  (toast, zostaje poprzedni). Pod siatką „Otwórz folder motywów”. Dalej „Kolory z okładki”
  i animacje: jak w systemie („Efekty animacji” Windowsa), ograniczone, pełne. Na końcu
  „Widok startowy”: Start albo ostatnio otwarty, i „Pokazuj postęp na pasku zadań”
  (domyślnie włączone; tylko Windows).
- **Biblioteka:** foldery (ścieżka, liczba utworów, ostatni skan), Dodaj, Usuń
  z potwierdzeniem, „Skanuj teraz” i ta sama karta skanu co w pustej bibliotece.
  Niżej „Odświeżanie biblioteki”: od razu po zmianie plików (domyślnie), co pewien czas
  (wtedy pod spodem odstęp 15–1440 minut) albo tylko ręcznie.
- **Odtwarzanie:** urządzenie wyjściowe, próg „Poprzedni”, grupa „Wyrównywanie
  głośności” (tryb ReplayGain, przedwzmocnienie i pliki bez tagów w dB; oba wiersze dB
  nieaktywne przy „Wyłączone”), pamięć kolejki, grupa „Teksty”:
  „Automatycznie pobieraj brakujące teksty” (domyślnie włączone; opis mówi, co trafia do
  lrclib.net) i „Zapisuj pobrane teksty jako .lrc obok utworu” (domyślnie wyłączone,
  nieaktywne bez pierwszego). Wartości trzyma demon, więc bez połączenia wiersze są nieaktywne, a odrzucona zmiana wraca z toastem.
- **Powiadomienia:** przełącznik i „Pokaż przykładowe”.
- **Skróty:** z tabeli, która je rejestruje; klawisze w `.keycap`. Ta sama lista to ściąga
  pod `?` i F1 (`GtkShortcutsWindow`, także z miniodtwarzacza).
- **O programie:** wersja i `AdwAboutDialog` z licencjami z docs/THIRD_PARTY.md.

Gdy nad oknem stoi dialog, skróty okna (spacja, Ctrl+←→, Ctrl+F, Esc) są wyłączone:
spacja przełącza zaznaczoną opcję, a Esc zamyka dialog.

W polu tekstowym i w otwartym okienku znaki (`M`, `?`, `[`, spacja) i strzałki, także z Ctrl
i Shift, należą do nich; reszta skrótów działa. Alt+← cofa o jeden krok z każdego miejsca:
zamyka „Teraz odtwarzane”, potem wyniki wyszukiwania, potem stronę; w polu tekstowym nic nie robi.
Ctrl+J otwiera playlistę, z której zaczęło się granie w tym oknie, albo album utworu (bez albumu:
Utwory), zaznacza wiersz i przewija do niego. F2 dotyczy playlisty z fokusem (wiersz panelu,
karta), a bez niej otwartej strony; Polubione mają nazwę stałą.

## 8. Poświata z okładki

- Własny widżet tła (`ApollonGlow`, `glow.c`) pod treścią okna: dwie miękkie plamy
  (`radial-gradient` w CSS) w kolorach `accent` i `glow_2` z okładki, w prawym górnym
  rogu, krycie 20–24% (w „Teraz odtwarzane” 30–35%). Bez filtra blur — gradient jest
  tani w każdej klatce.
- Zmiana kolorów (inna okładka): przenikanie starej i nowej poświaty przez 600 ms
  (`AdwTimedAnimation`); warstwa gasnąca zatrzymuje stare kolory. Utwór z tej samej
  płyty (te same kolory) nie animuje nic.
- Brak grającego utworu: brak poświaty. Gdy system ma wyłączone animacje
  (`gtk-enable-animations`), zmiana bez przenikania.
- Rozmyta okładka jest tylko tłem widoku „Teraz odtwarzane” (§7, M7): miniatura
  zmniejszona do 48 px i rozmyta **raz na okładkę** w wątku tła (box blur, CPU),
  jasność dopasowana do tła motywu, rysowana rozciągnięta z filtrem liniowym pod
  `scrim_view`; zmiana okładki — przenikanie 600 ms. Żadnego rozmywania w czasie rysowania.

## 9. Ikony

Liniowe, grubość ok. 1,8 px, zaokrąglone końce, rozmiar 20 px (16–18 w gęstych miejscach,
22–26 w sterowaniu). Najpierw użyj ikon symbolicznych motywu Adwaita (zmieniają kolor razem
z tekstem): `media-playback-start/pause-symbolic`, `media-skip-backward/forward-symbolic`,
`media-playlist-shuffle-symbolic`, `media-playlist-repeat-symbolic`,
`media-playlist-repeat-song-symbolic`,
`audio-volume-high-symbolic`, `system-search-symbolic`, `view-grid-symbolic`,
`folder-music-symbolic`, `view-more-symbolic`, `go-previous-symbolic`. Ikony, których tam
nie ma, jako własne symboliczne SVG w GResource, w tym samym stylu (np. para
`apollon-heart-outline/filled-symbolic`). Żadnych emoji.

Wyjątek: ikony przycisków pod miniaturą na pasku zadań (M12.5) rysuje system na swoim tle,
nie na naszym motywie. Te same symboliczne SVG są tam białe albo czarne, według trybu
paska zadań Windows, i zmieniają się razem z nim.

## 10. Ruch

- Najechanie, zmiana koloru: 150 ms ease-out (pilnuje tego test `gtk-css`). Wyjątek:
  podkreślenie linków pojawia się od razu, bo GTK nie przenika koloru podkreślenia
  (przezroczyste rysuje jako czarne).
- Otwarcie „Teraz odtwarzane”: strony przenikają się 250 ms, a okładka z paska rośnie
  do dużej (`ApollonCoverFlight`: skala i krycie na węźle snapshot, bez układu); zwinięcie
  odwrotnie. Przejście z widoku do albumu, wykonawcy albo wyszukiwania: bez lotu okładki.
- Przejścia między widokami: domyślne `AdwNavigationView`.
- Przełączanie widoków w panelu bocznym (Albumy, Wykonawcy, Utwory): bez
  animacji, od razu (jak w Spotify). Przenikanie rysowało oba pełne widoki
  i klatki przekraczały 22 ms (pomiar gui-frames-perf, M4 „Płynność”).
- Tekst utworu: przewinięcie do bieżącej linii 300 ms ease-out, zmiana koloru linii
  150 ms. Nowy tekst staje na miejscu od razu, bez przewijania od góry.
- Przenikanie poświaty: 600 ms. Tak samo (przejście CSS 600 ms) zmienia się akcent przy
  zmianie płyty na wypełnieniu suwaka postępu, poświacie dużego przycisku Odtwórz
  i napisie „TERAZ ODTWARZANE”; najechanie zostaje 150 ms.
- Słupki „gra teraz”: spokojna animacja ok. 1 s na cykl, zatrzymana na pauzie.
- Halo grającego albumu w siatce: jeden obieg w 8 s, zatrzymane na pauzie.
- Wszystko wyłączone, gdy `gtk-enable-animations` = false. Ustawia je apollon: wg „Efektów
  animacji” Windowsa albo wg wyboru w ustawieniach (`[appearance] animations` =
  `reduced` / `full`, brak = jak w systemie).

## 11. Teksty

Interfejs po polsku albo angielsku. Ustawienia → Wygląd → „Język”: Automatyczny (polski
system → polski, każdy inny → angielski), Polski, English; nazwy języków się nie tłumaczą.
Zmiana pyta „Uruchomić ponownie teraz?” („Później” / „Uruchom ponownie”), ale tylko, gdy
wynikowy język jest inny niż działający; muzyka gra przez restart dalej. Tydzień zaczyna się
w poniedziałek, a zegar jest 24-godzinny w obu językach. Angielskie formaty: `12,345`, `0.5 s`,
„1 hr 12 min”, „Jan 12”, „December 21–27”, „+12%”; powitanie ma trzy pory (po polsku dwie).
Tagi, nazwy plików, teksty piosenek i nazwy własnych motywów zostają bez zmian.
Błędy demona GUI opisuje własnym tekstem według polecenia i kodu, nigdy polem `message`.

Napisy źródłowe są po polsku, przez `_()`. Odmiana liczebników przez `ngettext`
(1 utwór, 2–4 utwory, 5+ utworów; 1 album, 2–4 albumy, 5+ albumów). Czasy: `m:ss`,
powyżej godziny `h:mm:ss`; łączny czas albumu „47 min” albo „1 godz. 12 min”.
Stałe teksty z makiet (zachowaj dokładnie): „Twoja biblioteka jest pusta”,
„Dodaj folder z muzyką”, „Możesz też przeciągnąć folder do tego okna.”, „Skanuję …”,
„Przerwij”, „Nic nie gra — wybierz album, żeby zacząć”, „Teraz gra”, „Teraz odtwarzane”,
„Zwiń”, „Kolejka”, „Tekst”, „Dalej”, „Twoje playlisty”.
