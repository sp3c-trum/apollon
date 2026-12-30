# Licenses of dependencies

**English** · [Polski](THIRD_PARTY.pl.md)

apollon is licensed under MIT (`LICENSE`). It uses the libraries below. The list of licenses in the
"About" window comes from the same table in the Polish copy, `THIRD_PARTY.pl.md`: that file is compiled
into apollon.exe and read by `client-gtk/legal.c` (the program's source strings are in Polish and
translated at run time). A row has five fields in this order; a new dependency means a new row in both
files (the settings-dialog test checks that nothing has gone missing).

| Library | Copyright | License (SPDX) | Website | Used for |
| --- | --- | --- | --- | --- |
| GTK 4 | © The GTK Team | LGPL-2.1-or-later | https://www.gtk.org | user interface |
| libadwaita | © Purism SPC and libadwaita authors | LGPL-2.1-or-later | https://gnome.pages.gitlab.gnome.org/libadwaita/ | user interface |
| GLib | © GLib authors | LGPL-2.1-or-later | https://gitlab.gnome.org/GNOME/glib | foundation of all the programs |
| miniaudio | © David Reid | Unlicense OR MIT-0 | https://miniaud.io | audio output |
| libFLAC | © Josh Coalson, Xiph.Org Foundation | BSD-3-Clause | https://xiph.org/flac/ | FLAC decoder |
| mpg123 | © Michael Hipp and mpg123 authors | LGPL-2.1-or-later | https://www.mpg123.de | MP3 decoder |
| FFmpeg | © FFmpeg authors | GPL-3.0-or-later | https://ffmpeg.org | tags and covers |
| SQLite | public domain | blessing | https://www.sqlite.org | library and history |
| libcurl | © Daniel Stenberg and curl authors | curl | https://curl.se | lyrics and file identification (apollond only) |
| Chromaprint | © Lukáš Lalinský | LGPL-2.1-or-later | https://acoustid.org/chromaprint | audio fingerprint (apollond only) |
| TagLib | © Scott Wheeler and TagLib authors | LGPL-2.1-only OR MPL-1.1 | https://taglib.org | writing tags to files (apollond only) |
| OpenSSL | © The OpenSSL Project Authors | Apache-2.0 | https://www.openssl.org | encrypted connections for libcurl |
| yyjson | © 2020 YaoYuan | MIT | https://github.com/ibireme/yyjson | IPC protocol |
| Inter | © 2016 The Inter Project Authors | OFL-1.1 | https://rsms.me/inter/ | typeface |

## Ready-made packages (installer and ZIP)

- **As a whole they are subject to GPL-3.0.** apollon's code is under MIT, but FFmpeg from MSYS2 is built
  with GPL parts (x264, x265 and Xvid among others). MIT is compatible with GPL-3.0, so you can still take
  apollon's own code under MIT. A package under MIT and LGPL alone would need our own FFmpeg built without
  `--enable-gpl` and `--enable-version3`.
- **License texts** of all the libraries, including those that come with GTK and FFmpeg, are in
  `share/licenses` (list: `PACKAGES.txt`). `tools/make_dist.py` collects them; the four missing from the
  MSYS2 packages come from `third_party/licenses`. Without a complete set the package isn't built.
- **Source code**: for apollon it is this repository at the release tag. The sources of every library, in
  exactly that version and with patches, are listed in the last column of `PACKAGES.txt` (MSYS2 archives,
  https://repo.msys2.org/mingw/sources/). If a link stops working, report it in Issues.
- LGPL libraries are linked dynamically (DLLs next to the program), so they can be replaced.
