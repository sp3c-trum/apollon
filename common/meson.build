version_conf = configuration_data()
version_conf.set_quoted('APOLLON_VERSION', meson.project_version())

version_h = configure_file(
  input: 'version.h.in',
  output: 'version.h',
  configuration: version_conf,
)

# yyjson zawsze z subprojektu (subprojects/yyjson.wrap), nigdy z systemu.
subproject('yyjson', default_options: ['default_library=static'])
yyjson_dep = dependency('yyjson')

# Kod wspólny demona i klientów (protokół IPC). yyjson jest szczegółem
# implementacji: nagłówki z common/ nie pokazują jego typów.
apollon_common = static_library(
  'apollon-common',
  'db_read.c',
  'error_text.c',
  'home_query.c',
  'identity.c',
  'language.c',
  'library_query.c',
  'lrc.c',
  'm3u.c',
  'paths.c',
  'protocol.c',
  'playlist_read.c',
  'proposal_read.c',
  'search.c',
  'stats.c',
  'text_encoding.c',
  'uri.c',
  c_args: ['-DGETTEXT_PACKAGE="apollon"'],
  dependencies: [glib_dep, yyjson_dep, sqlite_dep, platform_dep],
)

common_dep = declare_dependency(
  sources: version_h,
  include_directories: include_directories('.'),
  link_with: apollon_common,
  dependencies: [glib_dep, sqlite_dep, platform_dep],
)

# Klient IPC (apollonctl, GUI): wersja blokująca i dla pętli GLib. Osobna
# biblioteka, bo demon jej nie potrzebuje, a ona potrzebuje platform/.
apollon_ipc_client = static_library(
  'apollon-ipc-client',
  'ipc_client.c',
  'ipc_client_async.c',
  c_args: ['-DGETTEXT_PACKAGE="apollon"'],
  dependencies: [common_dep, platform_dep, gio_dep],
)

ipc_client_dep = declare_dependency(
  link_with: apollon_ipc_client,
  dependencies: [common_dep, platform_dep, gio_dep],
)
