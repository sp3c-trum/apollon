# Jedyne miejsce na kod zależny od systemu: jedna implementacja na platformę.
if host_machine.system() == 'windows'
  platform_sources = files('win32/file.c')
else
  platform_sources = files('posix/file.c')
endif

# Nagłówki dołącza się jako "platform/<nazwa>.h".
platform_inc = include_directories('..')

platform_lib = static_library(
  'apollon-platform',
  platform_sources,
  include_directories: platform_inc,
)

platform_dep = declare_dependency(
  link_with: platform_lib,
  include_directories: platform_inc,
)
