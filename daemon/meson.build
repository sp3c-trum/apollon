glib_dep = dependency('glib-2.0', include_type: 'system')
flac_dep = dependency('flac', include_type: 'system')
mpg123_dep = dependency('libmpg123', version: '>=1.33.0', include_type: 'system')

# Cała logika demona siedzi w bibliotece statycznej, żeby testy mogły ją linkować.
apollond_core = static_library(
  'apollond-core',
  'decoder.c',
  'decoder_flac.c',
  'decoder_mp3.c',
  'ringbuf.c',
  dependencies: [common_dep, platform_dep, glib_dep, flac_dep, mpg123_dep],
)

apollond_core_dep = declare_dependency(
  link_with: apollond_core,
  include_directories: include_directories('.'),
  dependencies: [common_dep, platform_dep, glib_dep],
)

apollond = executable(
  'apollond',
  'main.c',
  dependencies: apollond_core_dep,
  install: true,
)
