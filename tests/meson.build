test_version = executable(
  'test_version',
  'test_version.c',
  dependencies: [common_dep, yyjson_dep],
)

test('version', test_version)
test('apollond-version', apollond, args: ['--version'])
test('apollonctl-version', apollonctl, args: ['--version'])

test_decoder = executable(
  'test_decoder',
  'test_decoder.c',
  dependencies: apollond_core_dep,
)

# Pliki audio do testów powstają przy budowaniu (ffmpeg -f lavfi) i lądują
# w katalogu build — w repozytorium nie ma żadnych plików dźwiękowych.
# Bez ffmpeg projekt nadal się buduje, a test dekodera jest widoczny jako SKIP.
ffmpeg = find_program('ffmpeg', required: false)

if ffmpeg.found()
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

  test(
    'decoder-flac',
    test_decoder,
    args: [sine_16_44_flac, sine_24_96_flac, sine_mono_48_flac],
  )
else
  warning('ffmpeg nie znaleziony: test decoder-flac zostanie pominięty (SKIP)')
  test('decoder-flac', test_decoder, args: ['--skip'])
endif
