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

# Pasek zadań bez demona: ./build-rel/tools/taskbar_smoke.exe [--seconds N]
if host_machine.system() == 'windows'
  taskbar_smoke = executable(
    'taskbar_smoke',
    'taskbar_smoke.c',
    platform_win_resources_app,
    dependencies: [apollon_gui_core_dep, platform_dep],
  )
endif

# Zasoby GTK w paczce wydania: uruchamia go tools/check_dist.ps1 z DLL z paczki.
if host_machine.system() == 'windows'
  dist_probe = executable(
    'dist_probe',
    'dist_probe.c',
    dependencies: [apollon_gui_core_dep, platform_dep],
  )
endif
