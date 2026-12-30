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

## To be settled before release (M10)

- **FFmpeg from MSYS2 is GPL-3.0-or-later.** FFmpeg itself is licensed under LGPL-2.1, but the MSYS2
  package enables GPL parts, so an installer with its DLLs would as a whole be subject to GPL-3.0. To
  release apollon under MIT and LGPL alone, the installer has to get an FFmpeg built without
  `--enable-gpl` and `--enable-version3`. apollon uses only libavformat, libavcodec, libavutil and
  libswscale. After changing the package, correct the row in the table.
- The full license texts, including those of the libraries that come with GTK and FFmpeg, are collected
  by `tools/make_dist.py` into `share/licenses` (list: `PACKAGES.txt`). The MSYS2 packages libtheora,
  libvorbis, libvpx and p11-kit don't contain the text of their license (BSD): it has to be added before
  release. All four come in through FFmpeg, so they will disappear once it is replaced with a trimmed one.
- LGPL libraries are linked dynamically (DLLs next to the program), so they can be replaced.
