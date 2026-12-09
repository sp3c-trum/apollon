# Logika apollonctl w bibliotece statycznej, żeby testy mogły ją linkować.
apollonctl_core = static_library(
  'apollonctl-core',
  'ctl_client.c',
  'ctl_format.c',
  dependencies: [common_dep, platform_dep],
)

apollonctl_core_dep = declare_dependency(
  link_with: apollonctl_core,
  include_directories: include_directories('.'),
  dependencies: [common_dep, platform_dep],
)

apollonctl = executable(
  'apollonctl',
  'main.c',
  dependencies: apollonctl_core_dep,
  install: true,
)
