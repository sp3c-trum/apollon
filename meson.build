project(
  'apollon',
  'c',
  version: '0.1.0',
  license: 'MIT',
  meson_version: '>=1.7.0',
  default_options: [
    'c_std=c17',
    'warning_level=3',
    'werror=true',
    'b_lundef=false',
  ],
)

# GLib (bez GTK) jest biblioteką bazową wszystkich programów.
glib_dep = dependency('glib-2.0', version: '>=2.70', include_type: 'system')
# Skaner biblioteki przegląda katalogi przez GIO (rozmiar i czas pliku bez osobnego stat).
gio_dep = dependency('gio-2.0', version: '>=2.70', include_type: 'system')

# Baza biblioteki (docs/DATABASE.md): pisze demon, czyta też common/search.c.
# 3.35: INSERT ... RETURNING. Pakiet z MSYS2 ma FTS5 (sprawdza tests/test_db.c).
sqlite_dep = dependency('sqlite3', version: '>=3.35', include_type: 'system')
# platform/ potrzebuje tylko GLib; klient IPC z common/ korzysta z platform/.
subdir('platform')
subdir('common')
subdir('daemon')
subdir('client-cli')
subdir('client-gtk')
subdir('po')
subdir('tests')
subdir('tools')
