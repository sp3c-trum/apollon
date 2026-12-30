# apollon — GUI (GTK4 + libadwaita). Wygląd: docs/DESIGN.md.
# GTK >= 4.16: zmienne CSS var(--…) w style.css; libadwaita >= 1.6: jej
# arkusz też jest na zmiennych, które style.css nadpisuje.
gtk_dep = dependency('gtk4', version: '>=4.16', include_type: 'system')
adw_dep = dependency('libadwaita-1', version: '>=1.6', include_type: 'system')

gnome = import('gnome')
gui_resources = gnome.compile_resources(
  'apollon-resources',
  'data/apollon.gresource.xml',
  source_dir: ['data', '../docs', '../data/icons'],
  c_name: 'apollon',
)

# Wygenerowany plik zasobów to jeden długi literał (ponad limit ISO C), więc
# kompiluje się osobno bez tego ostrzeżenia. link_whole: zasoby rejestruje
# konstruktor, którego linker nie może wyrzucić.
gui_resources_lib = static_library(
  'apollon-resources',
  gui_resources,
  c_args: ['-Wno-overlength-strings'],
  dependencies: [glib_dep, gio_dep],
)
gui_resources_dep = declare_dependency(link_whole: gui_resources_lib)

gui_c_args = ['-DGETTEXT_PACKAGE="apollon"']
# cover_colors.c: cbrtf, powf (na Windowsie w CRT, na Linuksie libm).
m_dep = meson.get_compiler('c').find_library('m', required: false)

# Teksty zależne od liczb, gettext, gui.ini, model biblioteki i granie
# albumu — bez GTK (tylko GIO), żeby testy nie potrzebowały okna.
apollon_gui_text = static_library(
  'apollon-gui-text',
  'album_player.c',
  'bar_logic.c',
  'cover_colors.c',
  'frame_stats.c',
  'gui_send.c',
  'gui_settings.c',
  'home_logic.c',
  'home_model.c',
  'jump_logic.c',
  'jump_model.c',
  'launch_action.c',
  'legal.c',
  'likes_model.c',
  'lyrics_fetch.c',
  'lyrics_logic.c',
  'lyrics_offsets.c',
  'library_model.c',
  'notify_logic.c',
  'sleep_logic.c',
  'now_playing.c',
  'open_files.c',
  'playlist_io.c',
  'playlist_logic.c',
  'playlist_model.c',
  'proposals_model.c',
  'queue_fetch.c',
  'search_model.c',
  'startup_trace.c',
  'stats_logic.c',
  'stats_model.c',
  'scroll_logic.c',
  'taskbar_logic.c',
  'theme_file.c',
  'track_detail.c',
  'track_drag.c',
  'track_logic.c',
  'track_menu_logic.c',
  'queue_logic.c',
  'ui_text.c',
  c_args: gui_c_args,
  dependencies: [common_dep, platform_dep, glib_dep, gio_dep, m_dep],
)

apollon_gui_text_dep = declare_dependency(
  link_with: apollon_gui_text,
  include_directories: include_directories('.'),
  dependencies: [common_dep, platform_dep, glib_dep, gio_dep, m_dep],
)

# Całe GUI poza main(): apollon.exe i test gui-window tworzą z tego okno.
# platform_gui_sources (platform/window.h) używa GTK, więc nie siedzi
# w bibliotece apollon-platform, którą linkuje demon.
apollon_gui_core = static_library(
  'apollon-gui-core',
  'about.c',
  'album_card.c',
  'album_grid.c',
  'album_source.c',
  'album_view.c',
  'albums_view.c',
  'animations.c',
  'app.c',
  'artist_card.c',
  'artist_page.c',
  'artists_view.c',
  'backdrop.c',
  'bar_chart.c',
  'chart_style.c',
  'heatmap.c',
  'card_row.c',
  'context_menu.c',
  'cover_cache.c',
  'cover_flight.c',
  'cover_image.c',
  'cover_theme.c',
  'empty_state.c',
  'eq_bars.c',
  'frame_monitor.c',
  'glow.c',
  'halo.c',
  'heart_button.c',
  'home_tile.c',
  'home_view.c',
  'identify_flow.c',
  'list_drag.c',
  'lyrics_view.c',
  'now_view.c',
  'queue_model.c',
  'proposals_dialog.c',
  'queue_panel.c',
  'page_fade.c',
  'playback_controls.c',
  'player_bar.c',
  'playlist_cover.c',
  'playlist_picker.c',
  'playlist_row.c',
  'playlist_view.c',
  'playlists_view.c',
  'mini_window.c',
  'scan_card.c',
  'search_view.c',
  'sleep_button.c',
  'sleep_model.c',
  'settings_dialog.c',
  'shortcuts.c',
  'shortcuts_window.c',
  'smooth_scroll.c',
  'stats_view.c',
  'taskbar.c',
  'theme.c',
  'theme_manager.c',
  'theme_preview.c',
  'track_actions.c',
  'track_lines.c',
  'track_notify.c',
  'track_row.c',
  'track_thumb.c',
  'tracks_view.c',
  'untagged_bar.c',
  'window.c',
  platform_gui_sources,
  c_args: gui_c_args,
  dependencies: [gtk_dep, adw_dep, ipc_client_dep, apollon_gui_text_dep] + platform_gui_deps,
)

apollon_gui_core_dep = declare_dependency(
  link_with: apollon_gui_core,
  include_directories: include_directories('.'),
  dependencies: [gtk_dep, adw_dep, ipc_client_dep, apollon_gui_text_dep, gui_resources_dep]
  + platform_gui_deps,
)

apollon = executable(
  'apollon',
  'main.c',
  platform_win_resources_app,
  c_args: gui_c_args,
  dependencies: [apollon_gui_core_dep],
  win_subsystem: 'windows',
  install: true,
)

# Ikona dla nagłówka powiadomień (IconUri w rejestracji AppUserModelID,
# platform/notify.h) leży obok apollon.exe — jak w instalacji.
if host_machine.system() == 'windows'
  configure_file(
    input: '../platform/win32/apollon.ico',
    output: 'apollon.ico',
    copy: true,
    install: true,
    install_dir: get_option('bindir'),
  )
endif
