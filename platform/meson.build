# Jedyne miejsce na kod zależny od systemu: jedna implementacja na platformę.
if host_machine.system() == 'windows'
  platform_sources = files(
    'win32/credentials.c',
    'win32/desktop.c',
    'win32/dirs.c',
    'win32/file.c',
    'win32/folder_watch.c',
    'win32/ipc.c',
    'win32/jump_list.c',
    'win32/locale.c',
    'win32/media_session.c',
    'win32/notify.c',
    'win32/process.c',
    'win32/single_instance.c',
    'win32/startup.c',
  )
  # CommandLineToArgvW (argumenty programu w UTF-16) mieszka w shell32;
  # nazwa użytkownika i deskryptor bezpieczeństwa pipe — w advapi32;
  # AddFontResourceExW w gdi32, AllowSetForegroundWindow i okno SMTC w user32.
  # Moduły z GTK (platform/window.h) — kompiluje je client-gtk.
  platform_gui_sources = files('win32/taskbar.c', 'win32/window.c')
  # TagLib (platform/taglib_open.h) — kompiluje go demon.
  platform_tag_sources = files('win32/taglib_open.c')
  platform_gui_deps = []
  # SHGetKnownFolderPath w shell32, CoTaskMemFree w ole32.
  platform_system_deps = [
    meson.get_compiler('c').find_library('ole32'),
    meson.get_compiler('c').find_library('shell32'),
    meson.get_compiler('c').find_library('advapi32'),
    meson.get_compiler('c').find_library('gdi32'),
    meson.get_compiler('c').find_library('user32'),
    # Zgoda na wysunięcie dysku (win32/folder_watch.c): CM_Register_Notification.
    meson.get_compiler('c').find_library('cfgmgr32'),
    # SMTC (win32/media_session.c) i toasty (win32/notify.c): RoInitialize,
    # HSTRING — runtimeobject;
    # CreateRandomAccessStreamOverStream — shcore. Obie z toolchainu mingw-w64.
    meson.get_compiler('c').find_library('runtimeobject'),
    meson.get_compiler('c').find_library('shcore'),
  ]
else
  platform_sources = files(
    'posix/credentials.c',
    'posix/desktop.c',
    'posix/dirs.c',
    'posix/file.c',
    'posix/folder_watch.c',
    'posix/ipc.c',
    'posix/jump_list.c',
    'posix/locale.c',
    'posix/media_session.c',
    'posix/notify.c',
    'posix/process.c',
    'posix/single_instance.c',
    'posix/startup.c',
  )
  platform_system_deps = []
  platform_gui_sources = files('posix/taskbar.c', 'posix/window.c')
  platform_tag_sources = files('posix/taglib_open.c')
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
  # Bez katalogu platform/ w ścieżkach: <locale.h> z systemu, nie platform/locale.h.
  implicit_include_directories: false,
)

platform_dep = declare_dependency(
  link_with: platform_lib,
  include_directories: platform_inc,
  dependencies: [glib_dep, intl_dep] + platform_system_deps,
)

# Ikona i VERSIONINFO (platform/win32/apollon.rc.in) dla każdego exe; na innych
# systemach puste. apollond i apollon mają opis „apollon” — tak nazywa je
# nakładka multimediów i Menedżer zadań; apollonctl — „apollon (wiersz poleceń)”.
platform_win_resources_app = []
platform_win_resources_daemon = []
platform_win_resources_cli = []
if host_machine.system() == 'windows'
  win_mod = import('windows')
  version_parts = meson.project_version().split('.')
  win_icon = files('win32/apollon.ico')
  foreach r : [
    ['apollon', 'apollon', 'apollon', 'app'],
    ['apollond', 'apollon', 'apollon', 'daemon'],
    ['apollonctl', 'apollon (wiersz poleceń)', 'apollon (command line)', 'cli'],
  ]
    rc_conf = configuration_data()
    rc_conf.set('EXE', r[0])
    rc_conf.set('DESCRIPTION', r[1])
    rc_conf.set('DESCRIPTION_EN', r[2])
    rc_conf.set('VERSION', meson.project_version())
    rc_conf.set('VERSION_MAJOR', version_parts[0])
    rc_conf.set('VERSION_MINOR', version_parts[1])
    rc_conf.set('VERSION_PATCH', version_parts[2])
    rc_conf.set('ICON', (meson.current_source_dir() / 'win32' / 'apollon.ico').replace('\\', '/'))
    rc_file = configure_file(
      input: 'win32/apollon.rc.in',
      output: r[0] + '.rc',
      configuration: rc_conf,
    )
    # llvm-windres pomija #pragma code_page z pliku: UTF-8 trzeba podać jawnie.
    res = win_mod.compile_resources(
      rc_file,
      args: ['--codepage=65001'],
      depend_files: win_icon,
    )
    if r[3] == 'app'
      platform_win_resources_app = res
    elif r[3] == 'daemon'
      platform_win_resources_daemon = res
    else
      platform_win_resources_cli = res
    endif
  endforeach
endif
