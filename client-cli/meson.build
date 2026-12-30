# Logika apollonctl w bibliotece statycznej, żeby testy mogły ją linkować.
apollonctl_core = static_library(
  'apollonctl-core',
  'ctl_format.c',
  c_args: ['-DGETTEXT_PACKAGE="apollon"'],
  dependencies: [ipc_client_dep],
)

apollonctl_core_dep = declare_dependency(
  link_with: apollonctl_core,
  include_directories: include_directories('.'),
  dependencies: [ipc_client_dep],
)

apollonctl = executable(
  'apollonctl',
  'main.c',
  platform_win_resources_cli,
  c_args: ['-DGETTEXT_PACKAGE="apollon"'],
  dependencies: apollonctl_core_dep,
  install: true,
)
