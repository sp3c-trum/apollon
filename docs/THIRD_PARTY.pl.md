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

## Do rozstrzygnięcia przed wydaniem (M10)

- **FFmpeg z MSYS2 jest na GPL-3.0-or-later.** Sam FFmpeg ma licencję LGPL-2.1, ale
  paczka MSYS2 włącza części GPL, więc instalator z jej bibliotekami DLL podlegałby jako
  całość GPL-3.0. Żeby wydać apollona na samym MIT i LGPL, instalator musi dostać FFmpeg
  zbudowany bez `--enable-gpl` i `--enable-version3`. apollon używa tylko libavformat,
  libavcodec, libavutil i libswscale. Po zmianie paczki popraw wiersz w tabeli.
- Pełne teksty licencji, także bibliotek z GTK i FFmpeg, zbiera `tools/make_dist.py`
  do `share/licenses` (spis: `PACKAGES.txt`). Pakiety MSYS2 libtheora, libvorbis, libvpx
  i p11-kit nie zawierają tekstu swojej licencji (BSD): trzeba go dołączyć przed wydaniem.
  Wszystkie cztery przychodzą z FFmpeg, więc znikną razem z jego zmianą na okrojony.
- Biblioteki LGPL są linkowane dynamicznie (DLL obok programu), więc można je podmienić.
