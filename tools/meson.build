# Narzędzia do prób ręcznych (nie są testami meson).

# Nakładka multimediów Windows bez demona: ./build-rel/tools/smtc_smoke.exe [okładka.jpg]
if host_machine.system() == 'windows'
  smtc_smoke = executable(
    'smtc_smoke',
    'smtc_smoke.c',
    platform_win_resources_daemon,
    dependencies: [platform_dep, glib_dep],
  )
endif
