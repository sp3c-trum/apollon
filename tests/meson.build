# Demony uruchamiane przez testy (także przez apollonctl) piszą dziennik i bazę
# biblioteki tutaj, a nie do %LOCALAPPDATA% użytkownika.
add_test_setup(
  'default',
  env: {
    'APOLLON_LOG_DIR': meson.current_build_dir() / 'logs',
    'APOLLON_DB': meson.current_build_dir() / 'data' / 'library.db',
    # Testy dzielą tę bazę: demon jednego testu nie może odtworzyć kolejki
    # innego. Testy pamięci kolejki włączają ją sobie na własnej bazie.
    'APOLLON_QUEUE_MEMORY': 'off',
    # Bez skanów w tle: test, który ich chce, włącza je sobie sam.
    'APOLLON_LIBRARY_WATCH': 'off',
    # Pobrane teksty: osobny katalog, a serwerem jest port, na którym nikt nie
    # słucha — żaden test nie może trafić do prawdziwego lrclib.net.
    'APOLLON_LYRICS_DIR': meson.current_build_dir() / 'lyrics-cache',
    'APOLLON_LRCLIB_URL': 'http://127.0.0.1:9',
    'NO_PROXY': '127.0.0.1',
    # Język niezależny od systemu; testy angielskiego przełączają go same.
    'LANGUAGE': 'pl',
    # Rozpoznawanie: zamknięty port, własny katalog okładek i konfiguracji (keys.ini)
    # oraz inna nazwa wpisu w magazynie poświadczeń niż klucz użytkownika.
    'APOLLON_ACOUSTID_URL': 'http://127.0.0.1:9',
    'APOLLON_MUSICBRAINZ_URL': 'http://127.0.0.1:9',
    'APOLLON_COVERART_URL': 'http://127.0.0.1:9',
    'APOLLON_CONFIG_DIR': meson.current_build_dir() / 'config',
    'APOLLON_TAGGER_DIR': meson.current_build_dir() / 'tagger',
    'APOLLON_ACOUSTID_USER_ENTRY': 'apollon-test/acoustid-user',
  },
  # Pomiary czasu tylko na żądanie (meson test --suite perf): domyślny przebieg
  # ma być deterministyczny, a równolegle ze skanerem czasy skaczą.
  exclude_suites: ['perf'],
  is_default: true,
)

test_version = executable(
  'test_version',
  'test_version.c',
  dependencies: [common_dep, yyjson_dep],
)

test('version', test_version)
test('apollond-version', apollond, args: ['--version'])

# Dziennik demona: format, rotacja, katalog domyślny.
test_logfile = executable(
  'test_logfile',
  'test_logfile.c',
  dependencies: apollond_core_dep,
)
test('logfile', test_logfile)

# Baza biblioteki: migracje, ograniczenia, kaskady, czytelnik obok pisarza.
# Każdy przypadek ma własny plik w katalogu tymczasowym, więc biegnie równolegle.
test_db = executable(
  'test_db',
  'test_db.c',
  dependencies: [apollond_core_dep, sqlite_dep],
)
test('db', test_db)

# Playlisty (M6.1): db_playlist_*, odczyt common/playlist_read, kanoniczne uri.
test_playlists = executable(
  'test_playlists',
  'test_playlists.c',
  dependencies: [apollond_core_dep, sqlite_dep],
)
test('playlists', test_playlists, timeout: 60)

# Playlisty M3U/M3U8 (M6.7): kodowania, #EXTINF, ścieżki, zapis, pętla eksport → import.
test_m3u = executable(
  'test_m3u',
  'test_m3u.c',
  dependencies: [common_dep],
)
test('m3u', test_m3u)

# Pliki otwierane apollonem (M10.4): kolejność nazw, prośba do działającej kopii, dysk.
test_open_files = executable(
  'test_open_files',
  'test_open_files.c',
  dependencies: [apollon_gui_text_dep, apollond_core_dep],
)
test('open-files', test_open_files, depends: po_targets[0])

# Katalogi danych i wersja przenośna (portable.ini), z prawdziwym demonem w kopii.
test_paths = executable(
  'test_paths',
  'test_paths.c',
  dependencies: [common_dep, platform_dep, glib_dep, gio_dep],
)
test('paths', test_paths, args: [apollond], is_parallel: false, timeout: 90)

# Teksty LRC (M8.1): znaczniki, offset, słowa, kodowania, limity. Sam CPU.
test_lrc = executable(
  'test_lrc',
  'test_lrc.c',
  dependencies: [common_dep],
)
test('lrc', test_lrc)

# apollond bez okna konsoli, apollonctl konsolowy (nagłówek PE; poza Windows SKIP).
test_subsystem = executable(
  'test_subsystem',
  'test_subsystem.c',
  dependencies: [platform_dep, glib_dep],
)
test('apollond-bez-konsoli', test_subsystem, args: [apollond, 'gui'])
test('apollonctl-konsolowy', test_subsystem, args: [apollonctl, 'console'])
test('apollonctl-version', apollonctl, args: ['--version'])

# Kodek protokołu IPC: sam CPU, bez zegara i plików, więc może biec równolegle.
test_protocol = executable(
  'test_protocol',
  'test_protocol.c',
  dependencies: [common_dep, glib_dep],
)

test('protocol', test_protocol)

# Reguły zakończenia demona: czysta logika, czas podawany ręcznie.
test_lifecycle = executable(
  'test_lifecycle',
  'test_lifecycle.c',
  dependencies: apollond_core_dep,
)

test('lifecycle', test_lifecycle)

# Nakładka multimediów (SMTC): mapowanie stanu i przycisków, czas podawany ręcznie.
test_media_logic = executable(
  'test_media_logic',
  'test_media_logic.c',
  dependencies: apollond_core_dep,
)

test('media-logic', test_media_logic)

# Wątek nakładki z wstrzykniętym odbiorcą (bez prawdziwego SMTC) i biblioteką w bazie testowej.
test_media_link = executable(
  'test_media_link',
  'test_media_link.c',
  dependencies: apollond_core_dep,
)

test('media-link', test_media_link)

# Kolejka odtwarzania i rampa głośności: czyste funkcje, bez zegara i plików.
test_queue = executable(
  'test_queue',
  'test_queue.c',
  dependencies: apollond_core_dep,
)

test('queue', test_queue)

test_gain = executable(
  'test_gain',
  'test_gain.c',
  dependencies: apollond_core_dep,
)

test('gain', test_gain)

# Wybór wzmocnienia ReplayGain (daemon/replaygain.h), bez I/O.
test_replaygain = executable(
  'test_replaygain',
  'test_replaygain.c',
  dependencies: apollond_core_dep,
)

test('replaygain', test_replaygain)

# Transport IPC (platform/ipc.h) bez demona. Testy IPC mają limity czasu,
# więc nie biegną równolegle z innymi.
test_ipc = executable(
  'test_ipc',
  'test_ipc.c',
  dependencies: [platform_dep, glib_dep],
)

test('ipc-transport', test_ipc, is_parallel: false, timeout: 60)

# Serwer IPC w procesie testu, z własnym handlerem.
test_ipc_server = executable(
  'test_ipc_server',
  'test_ipc_server.c',
  dependencies: apollond_core_dep,
)

test('ipc-server', test_ipc_server, is_parallel: false, timeout: 60)

# Prawdziwy apollond jako proces. GSubprocess (gio) daje czekanie z limitem
# czasu i ubicie zawieszonego demona bez kodu zależnego od systemu.

test_daemon_ipc = executable(
  'test_daemon_ipc',
  'test_daemon_ipc.c',
  'fake_lrclib.c',
  dependencies: [apollond_core_dep, gio_dep],
)

# Sam test('apollond-ipc') jest niżej, za plikami audio, których używa.

test_ringbuf = executable(
  'test_ringbuf',
  'test_ringbuf.c',
  dependencies: apollond_core_dep,
)

test('ringbuf', test_ringbuf)

test_output = executable(
  'test_output',
  'test_output.c',
  dependencies: apollond_core_dep,
)

# Test zależy od zegara, więc nie biegnie równolegle z innymi.
test('output-null', test_output, is_parallel: false)

test_decoder = executable(
  'test_decoder',
  'test_decoder.c',
  dependencies: apollond_core_dep,
)

# Pliki audio do testów powstają przy budowaniu (ffmpeg -f lavfi) i lądują
# w katalogu build — w repozytorium nie ma żadnych plików dźwiękowych.
# Bez ffmpeg (albo bez enkodera MP3 w nim) projekt nadal się buduje, a test,
# którego plików nie da się wygenerować, jest widoczny jako SKIP.
ffmpeg = find_program('ffmpeg', required: false)

have_flac_files = ffmpeg.found()
lrclib_test_args = [] # utwór z tagami bez tekstu i plik bez tagów; pusto bez ffmpeg
have_mp3_files = false
have_opus_files = false
if ffmpeg.found()
  encoders = run_command(ffmpeg, '-hide_banner', '-encoders', check: false)
  have_mp3_files = encoders.returncode() == 0 and encoders.stdout().contains('libmp3lame')
  have_opus_files = encoders.returncode() == 0 and encoders.stdout().contains('libopus')
endif

if have_flac_files
  ffmpeg_gen = [ffmpeg, '-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi']

  # 1 s, 44,1 kHz, stereo, 16 bit -> 44100 ramek
  sine_16_44_flac = custom_target(
    'sine_16_44.flac',
    output: 'sine_16_44.flac',
    command: ffmpeg_gen + [
      '-i', 'sine=frequency=440:sample_rate=44100:duration=1',
      '-ac', '2', '-c:a', 'flac', '-sample_fmt', 's16',
      '@OUTPUT@',
    ],
  )

  # 0,5 s, 96 kHz, stereo, 24 bit -> 48000 ramek
  sine_24_96_flac = custom_target(
    'sine_24_96.flac',
    output: 'sine_24_96.flac',
    command: ffmpeg_gen + [
      '-i', 'sine=frequency=1000:sample_rate=96000:duration=0.5',
      '-ac', '2', '-c:a', 'flac', '-sample_fmt', 's32', '-bits_per_raw_sample', '24',
      '@OUTPUT@',
    ],
  )

  # 0,25 s, 48 kHz, mono, 16 bit — doklejany do innego pliku w teście błędów
  sine_mono_48_flac = custom_target(
    'sine_mono_48.flac',
    output: 'sine_mono_48.flac',
    command: ffmpeg_gen + [
      '-i', 'sine=frequency=440:sample_rate=48000:duration=0.25',
      '-ac', '1', '-c:a', 'flac', '-sample_fmt', 's16',
      '@OUTPUT@',
    ],
  )

  # 5 s, 44,1 kHz, stereo, 16 bit — do testów, które potrzebują pozycji ponad 3 s
  sine_long_flac = custom_target(
    'sine_long.flac',
    output: 'sine_long.flac',
    command: ffmpeg_gen + [
      '-i', 'sine=frequency=330:sample_rate=44100:duration=5',
      '-ac', '2', '-c:a', 'flac', '-sample_fmt', 's16',
      '@OUTPUT@',
    ],
  )

  # 15 s — historia odsłuchań: next po 10 s, przewinięcie na 12 s
  history_long_flac = custom_target(
    'history_long.flac',
    output: 'history_long.flac',
    command: ffmpeg_gen + [
      '-i', 'sine=frequency=330:sample_rate=44100:duration=15',
      '-ac', '2', '-c:a', 'flac', '-sample_fmt', 's16',
      '@OUTPUT@',
    ],
  )

  # Gapless: jeden ciągły sinus 2 s (88200 ramek) i ten sam pocięty na dwa
  # pliki na ramce 55000 — w szczycie fali, nie w przejściu przez zero.
  gapless_sine = 'sine=frequency=440:sample_rate=44100:duration=2'
  gapless_flac_args = ['-ac', '2', '-c:a', 'flac', '-sample_fmt', 's16', '@OUTPUT@']
  gapless_full_flac = custom_target(
    'gapless_full.flac',
    output: 'gapless_full.flac',
    command: ffmpeg_gen + ['-i', gapless_sine] + gapless_flac_args,
  )
  gapless_a_flac = custom_target(
    'gapless_a.flac',
    output: 'gapless_a.flac',
    command: ffmpeg_gen + ['-i', gapless_sine, '-af', 'atrim=end_sample=55000'] + gapless_flac_args,
  )
  gapless_b_flac = custom_target(
    'gapless_b.flac',
    output: 'gapless_b.flac',
    command: ffmpeg_gen + [
      '-i', gapless_sine, '-af', 'atrim=start_sample=55000,asetpts=PTS-STARTPTS',
    ] + gapless_flac_args,
  )

  test(
    'decoder-flac',
    test_decoder,
    args: ['flac', sine_16_44_flac, sine_24_96_flac, sine_mono_48_flac],
  )
else
  warning('ffmpeg nie znaleziony: test decoder-flac zostanie pominięty (SKIP)')
  test('decoder-flac', test_decoder, args: ['--skip'])
endif

if have_mp3_files
  # 1 s, 44,1 kHz, stereo, MP3 128 kb/s z nagłówkiem LAME (dane gapless) -> 44100 ramek
  sine_44_mp3 = custom_target(
    'sine_44.mp3',
    output: 'sine_44.mp3',
    command: ffmpeg_gen + [
      '-i', 'sine=frequency=440:sample_rate=44100:duration=1',
      '-ac', '2', '-c:a', 'libmp3lame', '-b:a', '128k',
      '@OUTPUT@',
    ],
  )

  # 0,25 s, 48 kHz, mono, MP3 -> 12000 ramek
  sine_mono_48_mp3 = custom_target(
    'sine_mono_48.mp3',
    output: 'sine_mono_48.mp3',
    command: ffmpeg_gen + [
      '-i', 'sine=frequency=440:sample_rate=48000:duration=0.25',
      '-ac', '1', '-c:a', 'libmp3lame', '-b:a', '64k',
      '@OUTPUT@',
    ],
  )

  # Jak sine_44.mp3, ale bez nagłówka Xing/LAME: długość trzeba policzyć z ramek
  sine_44_noxing_mp3 = custom_target(
    'sine_44_noxing.mp3',
    output: 'sine_44_noxing.mp3',
    command: ffmpeg_gen + [
      '-i', 'sine=frequency=440:sample_rate=44100:duration=1',
      '-ac', '2', '-c:a', 'libmp3lame', '-b:a', '128k', '-write_xing', '0',
      '@OUTPUT@',
    ],
  )

  # Połówki gapless w MP3 z nagłówkiem LAME (opóźnienie enkodera i dopełnienie).
  gapless_mp3_args = ['-ac', '2', '-c:a', 'libmp3lame', '-b:a', '192k', '@OUTPUT@']
  gapless_a_mp3 = custom_target(
    'gapless_a.mp3',
    output: 'gapless_a.mp3',
    command: ffmpeg_gen + ['-i', gapless_sine, '-af', 'atrim=end_sample=55000'] + gapless_mp3_args,
  )
  gapless_b_mp3 = custom_target(
    'gapless_b.mp3',
    output: 'gapless_b.mp3',
    command: ffmpeg_gen + [
      '-i', gapless_sine, '-af', 'atrim=start_sample=55000,asetpts=PTS-STARTPTS',
    ] + gapless_mp3_args,
  )

  test(
    'decoder-mp3',
    test_decoder,
    args: ['mp3', sine_44_mp3, sine_mono_48_mp3, sine_44_noxing_mp3],
  )
else
  warning('ffmpeg z enkoderem libmp3lame nie znaleziony: test decoder-mp3 zostanie pominięty (SKIP)')
  test('decoder-mp3', test_decoder, args: ['--skip'])
endif

if have_opus_files
  # Opus zawsze ma 48 kHz: 3 s stereo, 0,25 s mono i sinus 2 s pocięty na ramce 60000.
  opus_sine = 'sine=frequency=440:sample_rate=48000:duration=2'
  opus_files = {}
  foreach name, o : {
    'sine_48': ['sine=frequency=440:sample_rate=48000:duration=3', 'anull', '2'],
    'sine_mono_48': ['sine=frequency=440:sample_rate=48000:duration=0.25', 'anull', '1'],
    'gapless_a': [opus_sine, 'atrim=end_sample=60000', '2'],
    'gapless_b': [opus_sine, 'atrim=start_sample=60000,asetpts=PTS-STARTPTS', '2'],
  }
    opus_files += {name: custom_target(
      name + '.opus',
      output: name + '.opus',
      command: ffmpeg_gen + [
        '-i', o[0], '-af', o[1], '-ac', o[2], '-c:a', 'libopus', '-b:a', '128k', '@OUTPUT@',
      ],
    )}
  endforeach
  test(
    'decoder-opus',
    test_decoder,
    args: ['opus', opus_files['sine_48'], opus_files['sine_mono_48'], opus_files['gapless_a']],
  )
else
  warning('ffmpeg z enkoderem libopus nie znaleziony: test decoder-opus zostanie pominięty (SKIP)')
  test('decoder-opus', test_decoder, args: ['--skip'])
endif

# Odtwarzacz: dekoder -> ring buffer -> wyjście "null". Zależy od zegara,
# więc nie biegnie równolegle z innymi testami.
test_player = executable(
  'test_player',
  'test_player.c',
  dependencies: apollond_core_dep,
)

if have_flac_files
  player_files = [sine_16_44_flac]
  if have_mp3_files
    player_files += sine_44_mp3
  endif
  test(
    'player',
    test_player,
    args: player_files,
    is_parallel: false,
    timeout: 60,
  )
else
  test('player', test_player, args: ['--skip'])
endif

# Gapless: następny utwór w tym samym buforze i wyjściu. Próbki z wyjścia
# porównywane z ciągłym wzorcem, więc test gra w czasie rzeczywistym.
test_gapless = executable(
  'test_gapless',
  'test_gapless.c',
  dependencies: [apollond_core_dep, miniaudio_dep], # ma_clip_samples_f32: co robi karta z >1
)

if have_flac_files
  gapless_files = [gapless_full_flac, gapless_a_flac, gapless_b_flac, sine_mono_48_flac]
  # Stała amplituda 0,25 (8192 z 32768, dokładnie) i sinus w pełnej skali: ReplayGain
  # widać wprost w wartościach próbek.
  foreach g : [
    ['gain_a.flac', 'aevalsrc=0.25|0.25:s=44100:d=1.2'],
    ['gain_b.flac', 'aevalsrc=0.25|0.25:s=44100:d=0.9'],
    ['gain_full.flac', 'aevalsrc=sin(2*PI*441*t)|sin(2*PI*441*t):s=44100:d=0.7'],
  ]
    gapless_files += custom_target(
      g[0],
      output: g[0],
      command: ffmpeg_gen + ['-i', g[1], '-c:a', 'flac', '-sample_fmt', 's16', '@OUTPUT@'],
    )
  endforeach
  if have_mp3_files
    gapless_files += [gapless_a_mp3, gapless_b_mp3]
    if have_opus_files
      gapless_files += [opus_files['gapless_a'], opus_files['gapless_b']]
    endif
  endif
  test('gapless', test_gapless, args: gapless_files, is_parallel: false, timeout: 90)
else
  test('gapless', test_gapless, args: ['--skip'])
endif

# apollond uruchamiany z wiersza poleceń na ścieżkach z polskimi (i nie tylko)
# znakami. Gra 2 x 1 s w czasie rzeczywistym, więc też nie biegnie równolegle.
test_cli = executable(
  'test_cli',
  'test_cli.c',
  dependencies: [platform_dep, glib_dep],
)

if have_flac_files
  test(
    'apollond-sciezki-utf8',
    test_cli,
    args: [apollond, sine_16_44_flac],
    is_parallel: false,
    timeout: 60,
  )
else
  test('apollond-sciezki-utf8', test_cli, args: ['--skip'])
endif

# Kontroler na wyjściu "null", bez IPC. Gra w czasie rzeczywistym.
test_controller = executable(
  'test_controller',
  'test_controller.c',
  dependencies: apollond_core_dep,
)

if have_flac_files
  test(
    'controller',
    test_controller,
    args: [
      sine_16_44_flac,
      sine_mono_48_flac,
      sine_long_flac,
      gapless_a_flac,
      gapless_b_flac,
      history_long_flac,
    ],
    is_parallel: false,
    timeout: 120,
  )
  # Wyłącznik czasowy (M12.4): osobno, bo cały controller gra kilkadziesiąt sekund.
  test(
    'controller-sleep',
    test_controller,
    args: [
      sine_16_44_flac,
      sine_mono_48_flac,
      sine_long_flac,
      gapless_a_flac,
      gapless_b_flac,
      history_long_flac,
      '--sleep',
    ],
    is_parallel: false,
    timeout: 60,
  )
else
  test('controller', test_controller, args: ['--skip'])
endif

# Historia odsłuchań: kontroler + wątek historii + baza tymczasowa.
test_history = executable(
  'test_history',
  'test_history.c',
  dependencies: apollond_core_dep,
)

if have_flac_files
  test(
    'history',
    test_history,
    args: [sine_long_flac, history_long_flac, gapless_a_flac],
    is_parallel: false,
    timeout: 120,
  )
else
  test('history', test_history, args: ['--skip'])
endif

# Zapamiętana kolejka (daemon/queue_store.h, db_queue_*). queue-store-perf
# (suite „perf”, sam): 10 000 pozycji — zapis < 100 ms, odczyt i odtworzenie
# w kontrolerze do pierwszego statusu (czasy w testlog.txt).
test_queue_store = executable(
  'test_queue_store',
  'test_queue_store.c',
  dependencies: apollond_core_dep,
)
test('queue-store', test_queue_store, timeout: 60)
test('queue-store-perf', test_queue_store,
  args: have_flac_files ? ['--perf', sine_long_flac] : ['--perf'],
  suite: 'perf', timeout: 120, is_parallel: false)

if have_flac_files
  lrclib_flac = custom_target(
    'lrclib.flac',
    input: 'tags/lrclib.ffmeta',
    output: 'lrclib.flac',
    command: ffmpeg_gen + ['-i', 'sine=frequency=440:sample_rate=44100:duration=4', '-i', '@INPUT@',
      '-map', '0:a', '-map_metadata', '1', '-c:a', 'flac', '-sample_fmt', 's16',
      '-fflags', '+bitexact', '@OUTPUT@'],
  )
  lrclib_test_args = [lrclib_flac, sine_mono_48_flac]
endif

# Bez plików audio test demona pomija tylko przypadek z odtwarzaniem.
daemon_ipc_args = [apollond]
if have_flac_files
  daemon_ipc_args += [sine_mono_48_flac, sine_16_44_flac, lrclib_flac]
endif

test('apollond-ipc', test_daemon_ipc, args: daemon_ipc_args, is_parallel: false, timeout: 120)

# Czyste funkcje apollonctl: czas, głośność, tekst, paczki queue_add.
test_ctl_format = executable(
  'test_ctl_format',
  'test_ctl_format.c',
  dependencies: apollonctl_core_dep,
)

test('apollonctl-format', test_ctl_format)

# apollonctl jako program, sterujący prawdziwym apollond z wyjściem "null".
test_apollonctl = executable(
  'test_apollonctl',
  'test_apollonctl.c',
  dependencies: [common_dep, platform_dep, glib_dep, gio_dep],
)

apollonctl_test_args = [apollonctl, apollond]
if have_flac_files
  apollonctl_test_args += [sine_mono_48_flac, sine_16_44_flac, sine_long_flac]
endif

apollonctl_env = environment()
if have_flac_files
  apollonctl_env.set('APOLLON_TEST_TAGGED', lrclib_flac.full_path())
endif
test('apollonctl', test_apollonctl, args: apollonctl_test_args, env: apollonctl_env,
  is_parallel: false, timeout: 90, depends: have_flac_files ? [lrclib_flac] : [])

# Klient IPC (common/ipc_client*.h): wersja blokująca i dla pętli GLib,
# autostart, ponowne połączenie, demon, który nie może wystartować.
test_ipc_client = executable(
  'test_ipc_client',
  'test_ipc_client.c',
  dependencies: [ipc_client_dep, glib_dep, gio_dep],
)

test('ipc-client', test_ipc_client, args: [apollond], is_parallel: false, timeout: 120)

# Jedna kopia GUI na Windowsie (platform/single_instance.h), na trzech procesach.
test_single_instance = executable(
  'test_single_instance',
  'test_single_instance.c',
  dependencies: [platform_dep, common_dep, glib_dep, gio_dep],
)

test('single-instance', test_single_instance, is_parallel: false, timeout: 60)

# GUI: napisy z odmianą liczebników (pl.mo z build/po, jak w apollon.exe).
test_ui_text = executable(
  'test_ui_text',
  'test_ui_text.c',
  dependencies: [apollon_gui_text_dep],
)

test('ui-text', test_ui_text, depends: po_targets[0])

# Polska wersja bez zmian: wzorzec zapisany z kodu sprzed wersji angielskiej (M12.8).
test_strings = executable(
  'test_strings',
  'test_strings.c',
  dependencies: [apollon_gui_text_dep],
)
test('strings-pl', test_strings, args: [files('strings/pl_formats.txt')], depends: po_targets[0])
# Angielskie formaty: liczby, czasy, daty i liczebniki, wzorzec przejrzany ręcznie.
test('strings-en', test_strings, args: [files('strings/en_formats.txt')], depends: po_targets[0],
  env: {'LANGUAGE': 'en'})

# Wybór języka i napisy błędów demona, osobno w każdym języku.
test_language = executable(
  'test_language',
  'test_language.c',
  c_args: ['-DGETTEXT_PACKAGE="apollon"'],
  dependencies: [common_dep],
)
foreach l : ['pl', 'en']
  test('language-' + l, test_language, args: [l], depends: po_targets[0])
endforeach

# Katalogi: komplet tłumaczeń, zgodne %s, napisy poza gettextem, polskie teksty bez zmian.
test('po-check', find_program('python3', 'python'),
  args: [files('check_po.py'), meson.project_source_root()], env: {'PYTHONUTF8': '1'})

# Instalator: źródła tylko z paczki, stały AppId, nazwy zgodne z kodem (całość: test_installer.ps1).
test('installer-check', find_program('python3', 'python'),
  args: [files('../tools/check_installer.py')], env: {'PYTHONUTF8': '1'})

# Statystyki bez GTK: słupki, podziałka osi, okresy i napisy z pl.mo.
test_stats_logic = executable(
  'test_stats_logic',
  'test_stats_logic.c',
  dependencies: [apollon_gui_text_dep],
)
test('stats-logic', test_stats_logic, depends: po_targets[0])

# Wyłącznik czasowy bez GTK: odliczanie i napisy z pl.mo.
test_sleep_logic = executable(
  'test_sleep_logic',
  'test_sleep_logic.c',
  dependencies: [apollon_gui_text_dep],
)
test('sleep-logic', test_sleep_logic, depends: po_targets[0])

# Pasek zadań (M12.5) bez Windows: przyciski, postęp i --action.
test_taskbar_logic = executable(
  'test_taskbar_logic',
  'test_taskbar_logic.c',
  dependencies: [apollon_gui_text_dep],
)
test('taskbar-logic', test_taskbar_logic, depends: po_targets[0])

# Lista skoków: ostatnie albumy i playlisty z bazy, usunięte pozycje, odstępy.
test_jump_list = executable(
  'test_jump_list',
  'test_jump_list.c',
  dependencies: [apollond_core_dep, apollon_gui_text_dep, sqlite_dep],
)
test('jump-list', test_jump_list, depends: po_targets[0])

# „Start” (M12.3) bez okna: sekcje z bazy przy podanym dniu (granice 90 dni
# i 10 odsłuchań), powitanie, pamięć playlist i kolejność „Wróć do”.
test_home_query = executable(
  'test_home_query',
  'test_home_query.c',
  dependencies: [apollond_core_dep, sqlite_dep],
)
test('home-query', test_home_query)
test_home_logic = executable(
  'test_home_logic',
  'test_home_logic.c',
  dependencies: [apollon_gui_text_dep],
)
test('home-logic', test_home_logic, depends: po_targets[0])

# GUI: krzywa wygładzonego przewijania kółkiem (bez okna).
test_scroll_logic = executable(
  'test_scroll_logic',
  'test_scroll_logic.c',
  dependencies: [apollon_gui_text_dep],
)

test('scroll-logic', test_scroll_logic)

# GUI: style.css z zasobów parsuje się w GTK z MSYS2, a var(--…) działa.
test_gtk_css = executable(
  'test_gtk_css',
  'test_gtk_css.c',
  dependencies: [apollon_gui_core_dep, platform_dep],
)

# APOLLON_NOTIFICATIONS=off: testy GUI nie pokazują toastów i nie rejestrują
# AppUserModelID w HKCU (client-gtk/app.c, platform/notify.h). APOLLON_TASKBAR=off:
# bez przycisków, postępu i listy skoków na prawdziwym pasku zadań.
gui_test_env = {
  'ASAN_OPTIONS': 'halt_on_error=1:abort_on_error=1:malloc_context_size=0',
  'APOLLON_NOTIFICATIONS': 'off',
  'APOLLON_TASKBAR': 'off',
}
test('gtk-css', test_gtk_css, env: gui_test_env, timeout: 120)

# gui.ini: zapis, odczyt, uszkodzony plik, katalog z polskimi znakami.
test_gui_settings = executable(
  'test_gui_settings',
  'test_gui_settings.c',
  dependencies: [apollon_gui_text_dep],
)

test('gui-settings', test_gui_settings)

# Model biblioteki GUI (scalanie po id, sortowanie) i granie albumu
# (album_player) na bazie z daemon/db.h — pętla GLib, bez okna.
test_library_model = executable(
  'test_library_model',
  'test_library_model.c',
  dependencies: [apollond_core_dep, apollon_gui_text_dep, gtk_dep, sqlite_dep],
)
test('library-model', test_library_model, timeout: 120)

# Logika list utworów bez widżetów: płyty, kolejka, losowo, plakietka, filtr.
test_track_logic = executable(
  'test_track_logic',
  'test_track_logic.c',
  dependencies: [apollon_gui_text_dep],
)
test('track-logic', test_track_logic)

# Strona playlisty bez widżetów: nazwa nowej, mozaika, granie, przestawianie.
test_playlist_logic = executable(
  'test_playlist_logic',
  'test_playlist_logic.c',
  dependencies: [apollon_gui_text_dep],
)
test('playlist-logic', test_playlist_logic)

# Długie listy URI w częściach (playlist_add, queue_replace/insert/add, błąd w środku).
test_gui_send = executable(
  'test_gui_send',
  'test_gui_send.c',
  dependencies: [apollon_gui_text_dep],
)
test('gui-send', test_gui_send)

# Menu kontekstowe bez widżetów: pozycje, kolejność playlist, duplikaty.
test_track_menu_logic = executable(
  'test_track_menu_logic',
  'test_track_menu_logic.c',
  dependencies: [apollon_gui_text_dep],
)
test('track-menu-logic', test_track_menu_logic)

# Rachunki panelu kolejki (M6.5): przestawienie po zmianie utworu, wyczyść, cofnij.
test_queue_logic = executable(
  'test_queue_logic',
  'test_queue_logic.c',
  dependencies: [apollon_gui_text_dep],
)
test('queue-logic', test_queue_logic)

# Model playlist GUI (scalanie po id, odczyt w tle) na bazie z daemon/db.h.
test_playlist_model = executable(
  'test_playlist_model',
  'test_playlist_model.c',
  dependencies: [apollond_core_dep, apollon_gui_text_dep, sqlite_dep],
)
test('playlist-model', test_playlist_model, timeout: 60)

# Polubione bez widżetów: zmiana od razu, wycofanie, wyścigi odpowiedzi z odczytem.
test_likes_model = executable(
  'test_likes_model',
  'test_likes_model.c',
  dependencies: [apollond_core_dep, apollon_gui_text_dep, sqlite_dep],
)
test('likes-model', test_likes_model, timeout: 60)

# Pasek odtwarzania bez widżetów: suwak pozycji, ogranicznik, wyciszenie.
test_bar_logic = executable(
  'test_bar_logic',
  'test_bar_logic.c',
  dependencies: [apollon_gui_text_dep],
)
test('bar-logic', test_bar_logic)

# Kolory z okładki (akcent, glow_2, kontrast, rozmyte tło, LRU) bez GTK (M7).
test_cover_colors = executable(
  'test_cover_colors',
  'test_cover_colors.c',
  dependencies: [apollon_gui_text_dep],
)
test('cover-colors', test_cover_colors)
test('cover-colors-perf', test_cover_colors, args: ['--perf'], suite: 'perf', is_parallel: false)

# Nagłówek pliku motywu (M7.1): pola, BOM, CRLF, śmieci, id bez wielkości liter, kontrast.
test_theme_file = executable(
  'test_theme_file',
  'test_theme_file.c',
  dependencies: [apollon_gui_text_dep],
)
test('theme-file', test_theme_file)

# Kontrasty wbudowanych motywów (M7.5) z wartości w plikach: tekst, akcent, fokus.
test_theme_contrast = executable(
  'test_theme_contrast',
  'test_theme_contrast.c',
  dependencies: [apollon_gui_text_dep],
)
test('theme-contrast', test_theme_contrast,
  args: files('../client-gtk/data/style.css', '../client-gtk/data/themes/ciemny.css',
    '../client-gtk/data/themes/jasny.css', '../client-gtk/data/themes/oled.css'))

# Motywy w oknie (M7.1): kolejność dostawców, libadwaita z tokenów, dynamic_accent,
# błąd CSS, jasne tło i akcent z okładki, ukryte okno, edycja pliku na żywo.
test_themes = executable(
  'test_themes',
  'test_themes.c',
  dependencies: [apollon_gui_core_dep, platform_dep],
)
test('themes', test_themes, args: [files('../client-gtk/data/themes/przyklad.css')],
  env: gui_test_env, timeout: 180, is_parallel: false)

# Kiedy pokazać powiadomienie o zmianie utworu (fokus, źródło zmiany, ustawienie).
test_notify_logic = executable(
  'test_notify_logic',
  'test_notify_logic.c',
  dependencies: [apollon_gui_text_dep],
)
test('notify-logic', test_notify_logic)

# Składanie kolejki z kilku stron queue_list (bez GTK).
test_queue_fetch = executable(
  'test_queue_fetch',
  'test_queue_fetch.c',
  dependencies: [apollon_gui_text_dep],
)
test('queue-fetch', test_queue_fetch)

# Tekst w rytm utworu bez GTK (M8.2): wybór linii, zegar między zdarzeniami, przewinięcie.
test_lyrics_logic = executable(
  'test_lyrics_logic',
  'test_lyrics_logic.c',
  dependencies: [apollon_gui_text_dep],
)
test('lyrics-logic', test_lyrics_logic)

# Pobieranie tekstu (zlecenia, pamięć) i zapamiętane przesunięcia, bez GTK (M8.2).
test_lyrics_fetch = executable(
  'test_lyrics_fetch',
  'test_lyrics_fetch.c',
  dependencies: [apollon_gui_text_dep],
)
test('lyrics-fetch', test_lyrics_fetch)

# Panel tekstu w prawdziwym oknie (M8.2): bieżąca linia, przewijanie, kliknięcia, stany.
test_lyrics_view = executable(
  'test_lyrics_view',
  'test_lyrics_view.c',
  dependencies: [apollon_gui_core_dep, platform_dep],
)
test('lyrics-view', test_lyrics_view, env: gui_test_env, timeout: 120, is_parallel: false,
  depends: po_targets[0])

# Główne okno z szablonu: widoki, pasek, poświata, gui.ini, punkt przełamania.
# Otwiera prawdziwe okno, więc nie równolegle z innymi testami GUI.
test_gui_window = executable(
  'test_gui_window',
  'test_gui_window.c',
  dependencies: [apollon_gui_core_dep, platform_dep],
)

test('gui-window', test_gui_window, env: gui_test_env, timeout: 180, is_parallel: false)

# Widok Albumy i pamięć okładek w prawdziwym oknie, na bazie z daemon/db.h.
test_albums_view = executable(
  'test_albums_view',
  'test_albums_view.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('albums-view', test_albums_view, env: gui_test_env, timeout: 180, is_parallel: false)

# Widok albumu, Utwory (także 20 000 utworów) i Wykonawcy w prawdziwym oknie.
test_library_views = executable(
  'test_library_views',
  'test_library_views.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('library-views', test_library_views, env: gui_test_env, timeout: 180, is_parallel: false,
  depends: po_targets[0])
test('library-views-perf', test_library_views, args: ['--perf'], env: gui_test_env, suite: 'perf',
  timeout: 300, is_parallel: false, depends: po_targets[0])

# Playlisty w prawdziwym oknie (M6.3): panel, strona, mozaika, przestawianie
# z odpowiedziami demona podawanymi przez test (wstrzyknięty gui_sender).
test_playlist_view = executable(
  'test_playlist_view',
  'test_playlist_view.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('playlist-view', test_playlist_view, env: gui_test_env, timeout: 180, is_parallel: false,
  depends: po_targets[0])

# Stałe rozmiary okładek w nagłówkach przy każdym rozmiarze okna (DESIGN.md §4).
test_cover_sizes = executable(
  'test_cover_sizes',
  'test_cover_sizes.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('cover-sizes', test_cover_sizes, env: gui_test_env, timeout: 180, is_parallel: false,
  depends: po_targets[0])

# Menu utworu i albumu (M6.4) w prawdziwym oknie: pozycje w każdym miejscu,
# polecenia dla jednego i wielu, duplikaty, toasty, przeciąganie myszą
# (komunikaty systemu, okno na wierzchu), 20 000 utworów w częściach.
test_track_menu = executable(
  'test_track_menu',
  'test_track_menu.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('track-menu', test_track_menu, env: gui_test_env, timeout: 300, is_parallel: false,
  depends: po_targets[0])

# Polubione (M12.1): serce w każdym miejscu, Ctrl+L, menu, strona i upuszczanie.
test_likes_view = executable(
  'test_likes_view',
  'test_likes_view.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('likes-view', test_likes_view, env: gui_test_env, timeout: 180, is_parallel: false,
  depends: po_targets[0])

# Wyłącznik czasowy (M12.4): okienko, odliczanie, wąski pasek, mini i menu utworu.
test_sleep_button = executable(
  'test_sleep_button',
  'test_sleep_button.c',
  dependencies: [apollon_gui_core_dep, platform_dep],
)
test('sleep-button', test_sleep_button, env: gui_test_env, timeout: 120, is_parallel: false,
  depends: po_targets[0])

# Panel kolejki (M6.5): przełączanie, szerokość, edycja z queue_version, Wyczyść + Cofnij.
test_queue_panel = executable(
  'test_queue_panel',
  'test_queue_panel.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('queue-panel', test_queue_panel, env: gui_test_env, timeout: 300, is_parallel: false,
  depends: po_targets[0])

# Import i eksport M3U w oknie (M6.7): toast podsumowania, pozycje spoza biblioteki,
# upuszczanie plików, „Eksportuj…”, pętla eksport → import.
test_playlist_m3u = executable(
  'test_playlist_m3u',
  'test_playlist_m3u.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('playlist-m3u', test_playlist_m3u, env: gui_test_env, timeout: 120, is_parallel: false,
  depends: po_targets[0])

# Okno ustawień (M7.6): każda strona z wstrzykniętym gui_sender, zapis gui.ini,
# miniatury motywów bez wymiany dostawcy CSS, licencje. --perf: czas otwarcia.
test_settings_dialog = executable(
  'test_settings_dialog',
  'test_settings_dialog.c',
  dependencies: [apollon_gui_core_dep, platform_dep],
)
test('settings-dialog', test_settings_dialog, env: gui_test_env, timeout: 180, is_parallel: false,
  depends: po_targets[0])
test('settings-dialog-perf', test_settings_dialog, args: ['--perf'], env: gui_test_env,
  suite: 'perf', timeout: 120, is_parallel: false, depends: po_targets[0])

# Pliki bez tagów (M12.7): pasek, zgoda, okno przeglądu, poprawki, decyzje.
test_proposals = executable(
  'test_proposals',
  'test_proposals.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('proposals', test_proposals, env: gui_test_env, timeout: 180, is_parallel: false,
  depends: po_targets[0])

# Wyszukiwanie globalne (M6.6): „Wyniki”, Esc, szybkie pisanie, Enter od razu,
# klawiatura, menu kontekstowe, brak wyników, „Pokaż wszystkie”, odświeżenie.
test_search_view = executable(
  'test_search_view',
  'test_search_view.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('search-view', test_search_view, env: gui_test_env, timeout: 300, is_parallel: false,
  depends: po_targets[0])

# Statystyki (M11.2): okresy i strzałki, liczniki = wyniki stats, liczba słupków,
# szybkie przełączanie, pozycje spoza biblioteki, stan pusty, odświeżanie.
# stats-view-perf (release): zmiana okresu do namalowanej klatki < 150 ms.
test_stats_view = executable(
  'test_stats_view',
  'test_stats_view.c',
  'library_gen.c',
  'plays_gen.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('stats-view', test_stats_view, env: gui_test_env, timeout: 300, is_parallel: false,
  depends: po_targets[0])
test('stats-view-perf', test_stats_view, args: ['--perf'], env: gui_test_env, suite: 'perf',
  timeout: 300, is_parallel: false, depends: po_targets[0])

# „Start” (M12.3): sekcje, odświeżenie bez podmiany obiektów, wstrzymanie pod
# wskaźnikiem, akcje, pusta biblioteka, widok startowy z gui.ini.
# home-view-perf (release): pierwsze pokazanie do namalowanej klatki < 150 ms.
test_home_view = executable(
  'test_home_view',
  'test_home_view.c',
  'library_gen.c',
  'plays_gen.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('home-view', test_home_view, env: gui_test_env, timeout: 300, is_parallel: false,
  depends: po_targets[0])
test('home-view-perf', test_home_view, args: ['--perf'], env: gui_test_env, suite: 'perf',
  timeout: 300, is_parallel: false, depends: po_targets[0])

# Pasek odtwarzania, skróty okna i przenikanie poświaty w prawdziwym oknie.
test_player_bar = executable(
  'test_player_bar',
  'test_player_bar.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('player-bar', test_player_bar, env: gui_test_env, timeout: 120, is_parallel: false,
  depends: po_targets[0])

# Skróty (M12.6): tabela bez kolizji, każdy wpis działa, pola tekstowe, Ctrl+J.
test_shortcuts = executable(
  'test_shortcuts',
  'test_shortcuts.c',
  'library_gen.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('shortcuts', test_shortcuts, env: gui_test_env, timeout: 120, is_parallel: false,
  depends: po_targets[0])

# Miniodtwarzacz w całej aplikacji z prawdziwym demonem: --mini bez biblioteki,
# stan w mini i pasku, przełączanie, zamknięcie głównego przy mini (IPC zostaje),
# zamknięcie ostatniego okna kończy demona (reguła 2). Prawdziwe okna.
test_mini_window = executable(
  'test_mini_window',
  'test_mini_window.c',
  'fake_lrclib.c',
  dependencies: [apollon_gui_core_dep, platform_dep],
)
if have_flac_files
  mini_env = environment(gui_test_env)
  mini_env.set('APOLLON_TEST_APOLLOND', apollond.full_path())
  mini_env.set('APOLLON_TEST_AUDIO', sine_long_flac.full_path())
  mini_env.set('APOLLON_TEST_TAGGED', lrclib_flac.full_path())
  test('mini-window', test_mini_window, env: mini_env, timeout: 120, is_parallel: false,
    depends: [po_targets[0], apollond, sine_long_flac, lrclib_flac])
  # Wyłącznik czasowy w całej aplikacji (M12.4), z zamknięciem po zadziałaniu.
  mini_sleep_env = environment(gui_test_env)
  mini_sleep_env.set('APOLLON_TEST_APOLLOND', apollond.full_path())
  mini_sleep_env.set('APOLLON_TEST_AUDIO', sine_long_flac.full_path())
  mini_sleep_env.set('APOLLON_TEST_TAGGED', lrclib_flac.full_path())
  mini_sleep_env.set('APOLLON_TEST_SLEEP', '1')
  # Akcje listy skoków (M12.5): przy starcie i od drugiej kopii, na prawdziwym demonie.
  mini_action_env = environment(gui_test_env)
  mini_action_env.set('APOLLON_TEST_APOLLOND', apollond.full_path())
  mini_action_env.set('APOLLON_TEST_AUDIO', sine_long_flac.full_path())
  mini_action_env.set('APOLLON_TEST_TAGGED', lrclib_flac.full_path())
  mini_action_env.set('APOLLON_TEST_ACTION', '1')
  test('mini-window-action', test_mini_window, env: mini_action_env, timeout: 60,
    is_parallel: false, depends: [po_targets[0], apollond, sine_long_flac, lrclib_flac])
  # Otwieranie plików (M10.4): przy starcie i przez prawdziwą drugą kopię apollon.exe.
  mini_open_env = environment(gui_test_env)
  mini_open_env.set('APOLLON_TEST_APOLLOND', apollond.full_path())
  mini_open_env.set('APOLLON_TEST_APOLLON', apollon.full_path())
  mini_open_env.set('APOLLON_TEST_AUDIO', sine_long_flac.full_path())
  mini_open_env.set('APOLLON_TEST_TAGGED', lrclib_flac.full_path())
  mini_open_env.set('APOLLON_TEST_OPEN', '1')
  test('mini-window-open', test_mini_window, env: mini_open_env, timeout: 90, is_parallel: false,
    depends: [po_targets[0], apollon, apollond, sine_long_flac, lrclib_flac])
  # Ponowne uruchomienie (zmiana języka, M12.8): demon czeka na następne okno.
  mini_restart_env = environment(gui_test_env)
  mini_restart_env.set('APOLLON_TEST_APOLLOND', apollond.full_path())
  mini_restart_env.set('APOLLON_TEST_AUDIO', sine_long_flac.full_path())
  mini_restart_env.set('APOLLON_TEST_TAGGED', lrclib_flac.full_path())
  mini_restart_env.set('APOLLON_TEST_RESTART', '1')
  test('mini-window-restart', test_mini_window, env: mini_restart_env, timeout: 60,
    is_parallel: false, depends: [po_targets[0], apollond, sine_long_flac, lrclib_flac])
  test('mini-window-sleep', test_mini_window, env: mini_sleep_env, timeout: 60, is_parallel: false,
    depends: [po_targets[0], apollond, sine_long_flac, lrclib_flac])
else
  test('mini-window', test_mini_window, args: ['--skip'])
endif

# „Teraz odtwarzane”: otwieranie i zwijanie, etykiety, kolejka (wspólny
# początek bez podmiany obiektów, przewinięcie), wąskie okno. Prawdziwe okno.
test_now_view = executable(
  'test_now_view',
  'test_now_view.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('now-view', test_now_view, env: gui_test_env, timeout: 120, is_parallel: false,
  depends: po_targets[0])
test('now-view-perf', test_now_view, args: ['--perf'], env: gui_test_env, suite: 'perf',
  timeout: 120, is_parallel: false, depends: po_targets[0])

# Tab dookoła głównych ekranów i widoczny pierścień fokusu, w jednym motywie
# (inne: argumenty programu).
test_focus = executable(
  'test_focus',
  'test_focus.c',
  'library_gen.c',
  'plays_gen.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('focus', test_focus, env: gui_test_env, timeout: 300, is_parallel: false,
  depends: po_targets[0])

# Start GUI (APOLLON_STARTUP_TRACE): oś czasu, zimny i ciepły demon, mediana
# z 5 przebiegów. Bez progów — do porównań przed/po.
test_gui_startup = executable(
  'test_gui_startup',
  'test_gui_startup.c',
  'library_gen.c',
  dependencies: [apollond_core_dep, platform_dep, gtk_dep],
)
test('gui-startup-perf', test_gui_startup, args: [apollon, apollond], suite: 'perf',
  timeout: 900, is_parallel: false, depends: po_targets[0])

# Płynność GUI (frame_monitor): przewijanie, kółko, słupki, przejścia na
# bibliotece 2000 albumów / 20 000 utworów. Progi 45 fps tylko bez sanitizerów
# (ocena w build-rel); pod ASan sam raport.
test_gui_frames = executable(
  'test_gui_frames',
  'test_gui_frames.c',
  'library_gen.c',
  'plays_gen.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)
test('gui-frames-perf', test_gui_frames, env: gui_test_env, suite: 'perf', timeout: 600,
  is_parallel: false, depends: po_targets[0])

# Narzędzie (nie test): zrzuty okna we wbudowanych motywach i arkusz PNG na
# motyw do przeglądu (M7.5) — build-rel/tests/theme_shots.exe <katalog> [motyw…].
theme_shots = executable(
  'theme_shots',
  'theme_shots.c', 'demo_library.c',
  'library_gen.c',
  'plays_gen.c',
  dependencies: [apollon_gui_core_dep, apollond_core_dep, platform_dep],
)

# Statystyka czasów klatek bez GTK (percentyle, budżet 45 fps).
test_frame_stats = executable(
  'test_frame_stats',
  'test_frame_stats.c',
  dependencies: [apollon_gui_text_dep],
)
test('frame-stats', test_frame_stats)

# Narzędzie (nie test): baza z N albumami i miniaturami do ręcznej próby
# przewijania — build/tests/gen_library.exe <plik bazy> [albumy] [utwory].
gen_library = executable(
  'gen_library',
  'gen_library.c',
  'library_gen.c',
  dependencies: [apollond_core_dep, gtk_dep, platform_dep],
)

# Narzędzie (nie test): wymyślona historia odsłuchań na bazie z gen_library —
# build/tests/gen_plays.exe <plik bazy> [--years N] [--plays N] [--seed N] [--replace].
gen_plays = executable(
  'gen_plays',
  'gen_plays.c',
  'plays_gen.c',
  dependencies: [apollond_core_dep, sqlite_dep, platform_dep],
)

# Test integracyjny M2: apollond z wyjściem "null" sterowany przez apollonctl,
# zdarzenia zbiera osobny klient "persistent". Gra w czasie rzeczywistym.
test_integration = executable(
  'test_integration',
  'test_integration.c',
  dependencies: [common_dep, platform_dep, glib_dep, gio_dep],
)

if have_flac_files
  test(
    'integracja',
    test_integration,
    args: [apollonctl, apollond, sine_long_flac, sine_mono_48_flac],
    is_parallel: false,
    timeout: 90,
  )
else
  test('integracja', test_integration, args: ['--skip'])
endif

# Moduł tagów (daemon/tags.h). Metadane z plików FFMETADATA w UTF-8
# (tests/tags/*.ffmeta): polskie znaki z wiersza poleceń ninja na Windowsie
# mogłyby się przekłamać. -fflags +bitexact: bez tagu "encoder" od FFmpeg.
test_tags = executable(
  'test_tags',
  'test_tags.c',
  dependencies: apollond_core_dep,
)

# Narzędzie do ręcznego sprawdzania tagów prawdziwych plików; nie jest testem.
executable(
  'tags_dump',
  'tags_dump.c',
  dependencies: apollond_core_dep,
)

if have_flac_files
  tags_sine = ['-i', 'sine=frequency=440:sample_rate=44100:duration=0.2']
  tags_flac_args = ['-ac', '2', '-c:a', 'flac', '-sample_fmt', 's16', '-fflags', '+bitexact']

  # Pełne tagi i okładka: PNG 16x16 jako osadzony obrazek (attached_pic).
  # Obrazek z osobnego pliku: strumień wideo prosto z lavfi zostawia FLAC
  # bez liczby próbek w STREAMINFO (długość nieznana).
  tags_cover_png = custom_target(
    'tags_cover.png',
    output: 'tags_cover.png',
    command: ffmpeg_gen + ['-i', 'color=c=red:s=16x16', '-frames:v', '1', '@OUTPUT@'],
  )
  tags_pl_flac = custom_target(
    'tags_pl.flac',
    input: ['tags/pl.ffmeta', tags_cover_png],
    output: 'tags_pl.flac',
    command: ffmpeg_gen + tags_sine + [
      '-i', '@INPUT1@', '-i', '@INPUT0@',
      '-map', '0:a', '-map', '1:v', '-map_metadata', '2',
      '-c:v', 'copy', '-disposition:v', 'attached_pic',
    ] + tags_flac_args + ['@OUTPUT@'],
  )

  tags_flac_files = [tags_pl_flac]
  foreach name : ['split', 'comp']
    tags_flac_files += custom_target(
      'tags_@0@.flac'.format(name),
      input: 'tags/@0@.ffmeta'.format(name),
      output: 'tags_@0@.flac'.format(name),
      command: ffmpeg_gen + tags_sine + ['-i', '@INPUT@', '-map', '0:a', '-map_metadata', '1']
        + tags_flac_args + ['@OUTPUT@'],
    )
  endforeach

  # Okładki (M3.4): JPEG 1200x600, PNG 300x600 cały przezroczysty, PNG 64x64.
  cover_jpg = custom_target(
    'cover_1200x600.jpg',
    output: 'cover_1200x600.jpg',
    command: ffmpeg_gen + ['-i', 'testsrc=s=1200x600', '-frames:v', '1', '@OUTPUT@'],
  )
  cover_alpha_png = custom_target(
    'cover_300x600.png',
    output: 'cover_300x600.png',
    # format=rgba w samym grafie lavfi: dopiero wtedy źródło rysuje z alfą 0.
    command: ffmpeg_gen + ['-i', 'color=c=black@0.0:s=300x600,format=rgba',
      '-frames:v', '1', '@OUTPUT@'],
  )
  cover_small_png = custom_target(
    'cover_64.png',
    output: 'cover_64.png',
    command: ffmpeg_gen + ['-i', 'color=c=blue:s=64x64', '-frames:v', '1', '@OUTPUT@'],
  )
  # Dwa obrazy: najpierw "Cover (back)" PNG, potem "Cover (front)" JPEG —
  # tags_read ma wybrać przód.
  tags_cover_flac = custom_target(
    'tags_cover.flac',
    input: [tags_cover_png, cover_jpg],
    output: 'tags_cover.flac',
    command: ffmpeg_gen + tags_sine + [
      '-i', '@INPUT0@', '-i', '@INPUT1@', '-map', '0:a', '-map', '1:v', '-map', '2:v',
      '-c:v', 'copy', '-disposition:v', 'attached_pic',
      '-metadata:s:v:0', 'comment=Cover (back)', '-metadata:s:v:1', 'comment=Cover (front)',
      '-metadata', 'title=Z okladka', '-metadata', 'album=Album z okladka',
      '-metadata', 'artist=Wykonawca',
    ] + tags_flac_args + ['@OUTPUT@'],
  )

  tags_none_flac = custom_target(
    'tags_none.flac',
    output: 'tags_none.flac',
    command: ffmpeg_gen + tags_sine + ['-map_metadata', '-1'] + tags_flac_args + ['@OUTPUT@'],
  )
  tags_flac_files += tags_none_flac

  tags_test_args = tags_flac_files + [tags_cover_flac, cover_jpg]
  if have_mp3_files
    foreach version : ['4', '3']
      tags_test_args += custom_target(
        'tags_v2@0@.mp3'.format(version),
        input: 'tags/mp3.ffmeta',
        output: 'tags_v2@0@.mp3'.format(version),
        command: ffmpeg_gen + tags_sine + [
          '-i', '@INPUT@', '-map', '0:a', '-map_metadata', '1',
          '-ac', '2', '-c:a', 'libmp3lame', '-b:a', '128k',
          '-id3v2_version', version, '-fflags', '+bitexact',
          '@OUTPUT@',
        ],
      )
    endforeach
    # Bez Xing: długość tylko z oszacowania avformat_find_stream_info
    tags_test_args += sine_44_noxing_mp3
    # Okładka JPEG w ramce APIC.
    tags_test_args += custom_target(
      'tags_apic.mp3',
      input: cover_jpg,
      output: 'tags_apic.mp3',
      command: ffmpeg_gen + tags_sine + [
        '-i', '@INPUT@', '-map', '0:a', '-map', '1:v', '-c:v', 'copy',
        '-disposition:v', 'attached_pic', '-ac', '2', '-c:a', 'libmp3lame', '-b:a', '128k',
        '-id3v2_version', '3', '-fflags', '+bitexact', '@OUTPUT@',
      ],
    )
  endif
  test('tags', test_tags, args: tags_test_args)
  if have_opus_files
    tags_opus = custom_target(
      'tags_pl.opus',
      input: 'tags/opus.ffmeta',
      output: 'tags_pl.opus',
      command: ffmpeg_gen + tags_sine + [
        '-i', '@INPUT@', '-map', '0:a', '-map_metadata', '1',
        '-ac', '2', '-c:a', 'libopus', '-b:a', '128k', '@OUTPUT@',
      ],
    )
    test('tags-opus', test_tags, args: ['--opus', tags_opus])
  endif
else
  test('tags', test_tags, args: ['--skip'])
endif

# Teksty na żądanie (daemon/lyrics.h): .lrc przed tagami, wybór tagu, pamięć.
test_lyrics = executable(
  'test_lyrics',
  'test_lyrics.c',
  dependencies: apollond_core_dep,
)
if have_flac_files
  lyrics_test_args = [
    custom_target(
      'lyrics.flac',
      input: 'tags/lyrics.ffmeta',
      output: 'lyrics.flac',
      command: ffmpeg_gen + tags_sine + ['-i', '@INPUT@', '-map', '0:a', '-map_metadata', '1']
        + tags_flac_args + ['@OUTPUT@'],
    ),
    tags_flac_files[-1], # tags_none.flac
  ]
  if have_mp3_files
    lyrics_test_args += custom_target(
      'lyrics.mp3',
      input: 'tags/lyrics.ffmeta',
      output: 'lyrics.mp3',
      command: ffmpeg_gen + tags_sine + [
        '-i', '@INPUT@', '-map', '0:a', '-map_metadata', '1',
        '-ac', '2', '-c:a', 'libmp3lame', '-b:a', '128k', '-fflags', '+bitexact', '@OUTPUT@',
      ],
    )
  endif
  test('lyrics', test_lyrics, args: lyrics_test_args)
else
  test('lyrics', test_lyrics, args: ['--skip'])
endif

# Teksty z LRCLIB (daemon/lrclib.h) na udawanym serwerze; mierzy czas zapytań.
test_lrclib = executable(
  'test_lrclib',
  'test_lrclib.c',
  'fake_lrclib.c',
  dependencies: [apollond_core_dep, gio_dep],
)
test('lrclib', test_lrclib, args: lrclib_test_args, is_parallel: false, timeout: 60)

# Rozpoznawanie plików bez tagów (M12.7): logika bez I/O, odcisk, magazyn poświadczeń
# (losowa nazwa wpisu) i cała droga na udawanych serwerach.
test_tagger_logic = executable(
  'test_tagger_logic',
  'test_tagger_logic.c',
  dependencies: apollond_core_dep,
)
test('tagger-logic', test_tagger_logic)

# Które utwory bez wykonawcy albumu tworzą jeden album (reguła bez bazy).
test_album_group = executable(
  'test_album_group',
  'test_album_group.c',
  dependencies: [apollond_core_dep],
)
test('album-group', test_album_group)
test_credentials = executable(
  'test_credentials',
  'test_credentials.c',
  dependencies: apollond_core_dep,
)
test('credentials', test_credentials)
if have_flac_files
  test_fingerprint = executable(
    'test_fingerprint',
    'test_fingerprint.c',
    dependencies: apollond_core_dep,
  )
  test('fingerprint', test_fingerprint,
    args: [history_long_flac, sine_long_flac, sine_mono_48_flac])
  # Zapis tagów (M12.7 B): spis budowy pliku i sam zapis; pliki składa test z tych próbek.
  test_audio_region = executable(
    'test_audio_region',
    'test_audio_region.c',
    'audio_files.c',
    dependencies: apollond_core_dep,
  )
  test_tagwrite = executable(
    'test_tagwrite',
    'test_tagwrite.c',
    'audio_files.c',
    dependencies: apollond_core_dep,
  )
  tagwrite_args = [history_long_flac, cover_jpg]
  if have_mp3_files
    tagwrite_args += sine_44_mp3
  endif
  test('audio-region', test_audio_region, args: tagwrite_args)
  test('tagwrite', test_tagwrite, args: tagwrite_args, timeout: 180)
  # Cała droga zapisu: tagger, tagwriter, skaner i baza razem, bez sieci.
  test_tagwriter = executable(
    'test_tagwriter',
    'test_tagwriter.c',
    dependencies: [apollond_core_dep, sqlite_dep],
  )
  tagwriter_args = [tags_none_flac, cover_jpg, tags_pl_flac]
  if have_opus_files
    tagwriter_args += custom_target(
      'tags_none.opus',
      output: 'tags_none.opus',
      command: ffmpeg_gen + tags_sine + ['-map_metadata', '-1', '-c:a', 'libopus', '@OUTPUT@'],
    )
  endif
  test('tagwriter', test_tagwriter, args: tagwriter_args,
    is_parallel: false, timeout: 180)
  test_tagger = executable(
    'test_tagger',
    'test_tagger.c',
    'fake_http.c',
    dependencies: [apollond_core_dep, gio_dep, sqlite_dep],
  )
  test('tagger', test_tagger,
    args: [history_long_flac, sine_long_flac, tags_none_flac, tags_pl_flac, cover_jpg],
    is_parallel: false, timeout: 120)
endif

# Skaner biblioteki (daemon/scanner.h) i blokady daemon/library.h. Kopiuje
# pliki z tagami (także 2000 kopii do pomiaru czasu), więc nie równolegle.
test_scanner = executable(
  'test_scanner',
  'test_scanner.c',
  dependencies: [apollond_core_dep, sqlite_dep],
)
if have_flac_files
  scanner_args = tags_flac_files + [tags_cover_flac, cover_jpg, cover_alpha_png]
  if have_mp3_files
    scanner_args += sine_44_mp3
  endif
  test('scanner', test_scanner, args: scanner_args, is_parallel: false, timeout: 300)
else
  test('scanner', test_scanner, args: ['--skip'])
endif

# Skan w tle (M12.2): terminy z podawanym czasem, obserwowanie na prawdziwym dysku,
# skaner listy katalogów i biblioteka, która odświeża się sama (ok. 45 s czekania).
test_watch_logic = executable(
  'test_watch_logic',
  'test_watch_logic.c',
  dependencies: [apollond_core_dep],
)
test('watch-logic', test_watch_logic)
test_folder_watch = executable(
  'test_folder_watch',
  'test_folder_watch.c',
  dependencies: [platform_dep, glib_dep],
)
test('folder-watch', test_folder_watch, timeout: 120)
test_scan_auto = executable(
  'test_scan_auto',
  'test_scan_auto.c',
  dependencies: [apollond_core_dep, sqlite_dep],
)
if have_flac_files
  test(
    'scan-auto',
    test_scan_auto,
    args: [tags_flac_files[0], tags_flac_files[1], tags_flac_files[3], cover_jpg],
    timeout: 240,
  )
else
  test('scan-auto', test_scan_auto, args: ['--skip'])
endif

# Wyszukiwanie (common/search.h) na bazie pisanej przez daemon/db.h. Wypisuje
# czasy zapytań na 10 000 utworów (testlog.txt).
test_search = executable(
  'test_search',
  'test_search.c',
  dependencies: [apollond_core_dep, sqlite_dep],
)
test('search', test_search, timeout: 120)
# search-perf (suite „perf”, sam): search_all na 20 000 utworów i 50 000
# odsłuchań — mediana każdego zapytania < 50 ms (release; pod ASan 250 ms).
test('search-perf', test_search, args: ['--perf'], suite: 'perf', timeout: 300,
     is_parallel: false)

# Listy biblioteki dla GUI (common/library_query.h) na bazie z daemon/db.h.
# library-query-perf (suite „perf”, sam): czasy list na 2000 albumów /
# 20 000 utworów / 50 000 odsłuchań (testlog.txt), progi 450 ms całość
# i 150 ms wykonawcy (na rażący błąd, z ASan).
test_library_query = executable(
  'test_library_query',
  'test_library_query.c',
  dependencies: [apollond_core_dep, sqlite_dep],
)
test('library-query', test_library_query, timeout: 180)
test('library-query-perf', test_library_query, args: ['--perf'], suite: 'perf', timeout: 180,
  is_parallel: false)

# Statystyki (common/stats.h): ręczna historia i zgodność z SQL. stats-perf
# (suite „perf”, sam): 150 000 wpisów, release: rok < 100 ms, cały czas < 300 ms.
test_stats = executable(
  'test_stats',
  'test_stats.c',
  'plays_gen.c',
  dependencies: [apollond_core_dep, sqlite_dep],
)
test('stats', test_stats, timeout: 120)
test('stats-perf', test_stats, args: ['--perf'], suite: 'perf', timeout: 300,
  is_parallel: false)

# Moduł okładek (daemon/covers.h). Test sam dekoduje miniatury (libavcodec).
test_covers = executable(
  'test_covers',
  'test_covers.c',
  dependencies: [apollond_core_dep, avcodec_dep, avutil_dep],
)
if have_flac_files
  test('covers', test_covers, args: [cover_jpg, cover_alpha_png, cover_small_png])
else
  test('covers', test_covers, args: ['--skip'])
endif
