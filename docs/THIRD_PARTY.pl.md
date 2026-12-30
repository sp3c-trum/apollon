# Licencje zależności

[English](THIRD_PARTY.md) · **Polski**

apollon jest na licencji MIT (`LICENSE`). Korzysta z bibliotek poniżej. Ta tabela jest
też źródłem listy licencji w oknie „O programie”: plik jest wkompilowany w apollon.exe,
a czyta go `client-gtk/legal.c`. Wiersz ma pięć pól w tej kolejności; nowa zależność to
nowy wiersz (test settings-dialog sprawdza, że nic nie zniknęło).

| Biblioteka | Prawa autorskie | Licencja (SPDX) | Strona | Do czego |
| --- | --- | --- | --- | --- |
| GTK 4 | © The GTK Team | LGPL-2.1-or-later | https://www.gtk.org | interfejs |
| libadwaita | © Purism SPC i autorzy libadwaita | LGPL-2.1-or-later | https://gnome.pages.gitlab.gnome.org/libadwaita/ | interfejs |
| GLib | © Autorzy GLib | LGPL-2.1-or-later | https://gitlab.gnome.org/GNOME/glib | baza wszystkich programów |
| miniaudio | © David Reid | Unlicense OR MIT-0 | https://miniaud.io | wyjście dźwięku |
| libFLAC | © Josh Coalson, Xiph.Org Foundation | BSD-3-Clause | https://xiph.org/flac/ | dekoder FLAC |
| mpg123 | © Michael Hipp i autorzy mpg123 | LGPL-2.1-or-later | https://www.mpg123.de | dekoder MP3 |
| FFmpeg | © Autorzy FFmpeg | GPL-3.0-or-later | https://ffmpeg.org | tagi i okładki |
| SQLite | domena publiczna | blessing | https://www.sqlite.org | biblioteka i historia |
| libcurl | © Daniel Stenberg i autorzy curl | curl | https://curl.se | teksty i rozpoznawanie plików (tylko apollond) |
| Chromaprint | © Lukáš Lalinský | LGPL-2.1-or-later | https://acoustid.org/chromaprint | odcisk dźwięku (tylko apollond) |
| TagLib | © Scott Wheeler i autorzy TagLib | LGPL-2.1-only OR MPL-1.1 | https://taglib.org | zapis tagów do plików (tylko apollond) |
| OpenSSL | © The OpenSSL Project Authors | Apache-2.0 | https://www.openssl.org | szyfrowane połączenia libcurl |
| yyjson | © 2020 YaoYuan | MIT | https://github.com/ibireme/yyjson | protokół IPC |
| Inter | © 2016 The Inter Project Authors | OFL-1.1 | https://rsms.me/inter/ | krój pisma |

## Gotowe paczki (instalator i ZIP)

- **Jako całość podlegają GPL-3.0.** Kod apollona jest na MIT, ale FFmpeg z MSYS2 jest zbudowany
  z częściami GPL (m.in. x264, x265, Xvid). MIT jest zgodna z GPL-3.0, więc sam kod apollona możesz
  dalej brać na MIT. Paczka na samym MIT i LGPL wymagałaby własnego FFmpeg bez `--enable-gpl`
  i `--enable-version3`.
- **Teksty licencji** wszystkich bibliotek, także tych z GTK i FFmpeg, są w `share/licenses`
  (spis: `PACKAGES.txt`). Zbiera je `tools/make_dist.py`; czterech, których nie ma w pakietach MSYS2,
  dostarcza `third_party/licenses`. Bez kompletu tekstów paczka nie powstanie.
- **Kod źródłowy**: apollon to to repozytorium z tagiem wydania. Źródła każdej biblioteki, w dokładnie
  tej wersji i z łatkami, wskazuje ostatnia kolumna `PACKAGES.txt` (archiwa MSYS2,
  https://repo.msys2.org/mingw/sources/). Gdy odnośnik przestanie działać, zgłoś to w Issues.
- Biblioteki LGPL są linkowane dynamicznie (DLL obok programu), więc można je podmienić.
