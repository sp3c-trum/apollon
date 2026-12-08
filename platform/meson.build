# Jedyne miejsce na kod zależny od systemu: jedna implementacja na platformę.
if host_machine.system() == 'windows'
  platform_sources = files('win32/file.c', 'win32/startup.c')
  # CommandLineToArgvW (argumenty programu w UTF-16) mieszka w shell32.
  platform_system_deps = [meson.get_compiler('c').find_library('shell32')]
else
  platform_sources = files('posix/file.c', 'posix/startup.c')
  platform_system_deps = []
endif

# Nagłówki dołącza się jako "platform/<nazwa>.h".
platform_inc = include_directories('..')

platform_lib = static_library(
  'apollon-platform',
  platform_sources,
  include_directories: platform_inc,
  dependencies: [glib_dep] + platform_system_deps,
)

platform_dep = declare_dependency(
  link_with: platform_lib,
  include_directories: platform_inc,
  dependencies: [glib_dep] + platform_system_deps,
)
