# Jedyne miejsce na kod zależny od systemu: jedna implementacja na platformę.
if host_machine.system() == 'windows'
  platform_sources = files(
    'win32/dirs.c',
    'win32/file.c',
    'win32/fonts.c',
    'win32/ipc.c',
    'win32/locale.c',
    'win32/process.c',
    'win32/single_instance.c',
    'win32/startup.c',
  )
  # CommandLineToArgvW (argumenty programu w UTF-16) mieszka w shell32;
  # nazwa użytkownika i deskryptor bezpieczeństwa pipe — w advapi32;
  # AddFontResourceExW w gdi32, AllowSetForegroundWindow w user32.
  # Moduły z GTK (platform/window.h) — kompiluje je client-gtk.
  platform_gui_sources = files('win32/window.c')
  platform_gui_deps = []
  # SHGetKnownFolderPath w shell32, CoTaskMemFree w ole32.
  platform_system_deps = [
    meson.get_compiler('c').find_library('ole32'),
    meson.get_compiler('c').find_library('shell32'),
    meson.get_compiler('c').find_library('advapi32'),
    meson.get_compiler('c').find_library('gdi32'),
    meson.get_compiler('c').find_library('user32'),
  ]
else
  platform_sources = files(
    'posix/dirs.c',
    'posix/file.c',
    'posix/fonts.c',
    'posix/ipc.c',
    'posix/locale.c',
    'posix/process.c',
    'posix/single_instance.c',
    'posix/startup.c',
  )
  platform_system_deps = []
  platform_gui_sources = files('posix/window.c')
  platform_gui_deps = []
endif

# Nagłówki dołącza się jako "platform/<nazwa>.h".
platform_inc = include_directories('..')

# gettext (platform/locale.h): na Windowsie libintl z MSYS2, na glibc wbudowany.
intl_dep = dependency('intl')

platform_lib = static_library(
  'apollon-platform',
  platform_sources,
  include_directories: platform_inc,
  dependencies: [glib_dep, intl_dep] + platform_system_deps,
)

platform_dep = declare_dependency(
  link_with: platform_lib,
  include_directories: platform_inc,
  dependencies: [glib_dep, intl_dep] + platform_system_deps,
)
