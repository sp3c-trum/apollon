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

# Powiadomienie systemowe (toast) bez GUI: ./build-rel/tools/toast_smoke.exe [okładka.jpg]
if host_machine.system() == 'windows'
  toast_smoke = executable(
    'toast_smoke',
    'toast_smoke.c',
    platform_win_resources_app,
    dependencies: [platform_dep, glib_dep],
  )
endif
