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
  'protocol.c',
  'search.c',
  dependencies: [glib_dep, yyjson_dep, sqlite_dep],
)

common_dep = declare_dependency(
  sources: version_h,
  include_directories: include_directories('.'),
  link_with: apollon_common,
  dependencies: [glib_dep, sqlite_dep],
)
