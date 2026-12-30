# Historia zmian / Changelog

[English summary](#english-summary)

## 0.9.0

Pierwsze wydanie apollona: odtwarzacz muzyki z Twojego dysku dla Windowsa 10 i 11 (x64).
Instalator albo wersja przenośna w ZIP, bez uprawnień administratora.

### Odtwarzanie

- FLAC (do 24 bit / 192 kHz), MP3 i Opus, bez przerw między utworami.
- Muzykę gra osobny program w tle (`apollond`), więc zajęte okno nie zacina dźwięku.
- Losowo i Powtarzaj (wszystko albo jeden utwór), wyłącznik czasowy, „Zatrzymaj po bieżącym”.
- Wybór urządzenia wyjściowego, także w trakcie grania.

### Biblioteka

- Skanowanie folderów z tagami i okładkami; nowe, zmienione i przeniesione pliki trafiają do niej same.
- Strona startowa, Albumy, Wykonawcy i Utwory z sortowaniem i filtrem.
- Wyszukiwanie na żywo, także bez polskich znaków.
- Polubione utwory.

### Playlisty i kolejka

- Playlisty z mozaiką okładek albo własnym obrazem, przestawianie przeciąganiem.
- Import i eksport M3U i M3U8.
- Kolejka z „Odtwórz następne”, przestawianiem i cofaniem usunięć. Wraca po restarcie razem
  z miejscem w utworze.

### Wygląd i motywy

- Motywy Ciemny, Jasny, Czarny OLED i zgodny z systemem oraz własne pliki CSS.
- Akcent, poświata i tło „Teraz odtwarzane” z kolorów okładki.
- Miniodtwarzacz, który może być zawsze na wierzchu.
- Pełna obsługa z klawiatury i ściąga skrótów (`?`).

### Teksty i ReplayGain

- Teksty z pliku `.lrc`, z tagów albo z LRCLIB, przewijane w rytm utworu. Kliknięcie linii
  przewija utwór.
- ReplayGain utworu, albumu albo automatyczny, z przedwzmocnieniem i ochroną przed przesterowaniem.

### Windows

- Instalator dla jednego użytkownika i wersja przenośna z danymi obok programu.
- „Otwórz za pomocą” dla FLAC, MP3, M3U i M3U8, pliki i foldery z wiersza poleceń, upuszczanie na okno.
- Klawisze multimedialne, nakładka z okładką, powiadomienia o zmianie utworu.
- Przyciski i postęp na pasku zadań, lista skoków.
- `apollonctl`: sterowanie z terminala.

### Statystyki

- Czas słuchania, najczęściej słuchane utwory, albumy i wykonawcy za tydzień, miesiąc, rok i cały czas.
- Mapa dni i godzin, odkrycia i najdłuższa seria dni z muzyką.

### Tagowanie

- Rozpoznawanie plików bez tagów po dźwięku (AcoustID, MusicBrainz, okładki z Cover Art Archive),
  tylko po Twojej zgodzie. Każdą propozycję zatwierdzasz.
- Zapis do FLAC i MP3 na sprawdzonej kopii, z cofaniem. Pliki, które mają już wykonawcę
  albo tytuł, zostają nietknięte.

### Języki

- Polski i angielski, według systemu albo z ustawień.

### Znane ograniczenia

- Programy nie mają podpisu cyfrowego, więc SmartScreen ostrzega przy pierwszym uruchomieniu.
- Nie ma jeszcze serwerów sieciowych (Subsonic, Navidrome).
- Tylko Windows x64; Linux w przyszłości.
- Inne formaty (Vorbis, AAC, ALAC, WAV) nie są obsługiwane.
- W plikach Opus apollon nie zapisuje tagów: rozpoznane trafiają tylko do biblioteki.
- Między utworami o różnej częstotliwości próbkowania albo liczbie kanałów jest krótka przerwa.
- Nie ma automatycznych aktualizacji.
- Gotowe paczki podlegają jako całość GPL-3.0, bo zawierają FFmpeg z częściami GPL. Kod apollona jest na MIT.
- Na później zostają m.in. scrobbling Last.fm, Discord Rich Presence, podsumowanie roku, eksport
  statystyk, automatyczna kopia bazy i zasobnik systemowy. Całość: [plan](docs/ROADMAP.pl.md#po-09).

## English summary

### 0.9.0

The first release of apollon, a player for the music on your own disk, for Windows 10 and 11 (x64).
It comes as an installer or a portable ZIP and needs no administrator rights.

- **Playback:** gapless FLAC, MP3 and Opus, shuffle and repeat, a sleep timer, ReplayGain.
- **Library:** folder watching, a Home page, live search, Liked songs, listening stats.
- **Playlists and queue:** drag and drop, M3U import and export, a queue that survives a restart.
- **Look:** Dark, Light and OLED Black themes, your own CSS, colors from the cover, a mini player.
- **Lyrics:** `.lrc` files, tags or LRCLIB, scrolling in time with the track.
- **Windows:** "Open with", media keys and overlay, notifications, taskbar buttons, `apollonctl`.
- **Tagging:** identifies untagged files by their sound, only with your consent, and can be undone.
- **Languages:** Polish and English.

**Known limitations:** no digital signature (SmartScreen shows a warning), no network servers yet,
Windows only (Linux is planned), no other audio formats, no automatic updates. What comes next is in the
[roadmap](docs/ROADMAP.md#after-09).
