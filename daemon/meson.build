flac_dep = dependency('flac', include_type: 'system')
mpg123_dep = dependency('libmpg123', version: '>=1.33.0', include_type: 'system')
# Tagi i dane techniczne plików (tags.c). Wersje z FFmpeg 7.0 (ch_layout, const w AVIO).
avformat_dep = dependency('libavformat', version: '>=61', include_type: 'system')
avcodec_dep = dependency('libavcodec', version: '>=61', include_type: 'system')
avutil_dep = dependency('libavutil', version: '>=59', include_type: 'system')
# Miniatury okładek (covers.c): skalowanie. Ten sam pakiet FFmpeg co libavcodec.
swscale_dep = dependency('libswscale', version: '>=8', include_type: 'system')

# Teksty z LRCLIB i rozpoznawanie plików (http.c), w M9 także Subsonic. 7.85: CURLOPT_PROTOCOLS_STR
# i CURLOPT_QUICK_EXIT (7.87). Linkuje ją tylko apollond.
curl_dep = dependency('libcurl', version: '>=7.87', include_type: 'system')

# Odcisk dźwięku dla AcoustID (fingerprint.c). FFmpeg z MSYS2 nie ma muxera chromaprint.
chromaprint_dep = dependency('libchromaprint', version: '>=1.5', include_type: 'system')

# Zapis tagów do plików (tagwrite.c): API C. 2.0: zapis obrazów (complex_property).
taglib_dep = dependency('taglib_c', version: '>=2.0', include_type: 'system')

# miniaudio zawsze z subprojektu (subprojects/miniaudio.wrap), okrojone do samego
# odtwarzania: bez dekoderów, enkoderów, silnika i generatorów.
miniaudio_proj = subproject(
  'miniaudio',
  default_options: [
    'default_library=static',
    'decoding=false',
    'encoding=false',
    'engine=false',
    'generation=false',
    'resource_manager=disabled',
    'node_graph=disabled',
    'dr_wav=false',
    'dr_flac=false',
    'dr_mp3=false',
  ],
)
miniaudio_dep = dependency('miniaudio', include_type: 'system')

# Cała logika demona siedzi w bibliotece statycznej, żeby testy mogły ją linkować.
apollond_core = static_library(
  'apollond-core',
  platform_tag_sources,
  'audio_region.c',
  'controller.c',
  'covers.c',
  'db.c',
  'decoder.c',
  'decoder_flac.c',
  'decoder_mp3.c',
  'decoder_opus.c',
  'fingerprint.c',
  'gain.c',
  'history.c',
  'http.c',
  'ipc_server.c',
  'keys.c',
  'lifecycle.c',
  'logfile.c',
  'media_file.c',
  'lrclib.c',
  'lyrics.c',
  'lyrics_auto.c',
  'media_link.c',
  'media_logic.c',
  'musicmeta.c',
  'output.c',
  'player.c',
  'library.c',
  'library_watch.c',
  'queue.c',
  'queue_store.c',
  'replaygain.c',
  'ringbuf.c',
  'scanner.c',
  'settings_store.c',
  'tagger.c',
  'tagger_logic.c',
  'album_group.c',
  'tags.c',
  'tagwrite.c',
  'tagwriter.c',
  'watch_logic.c',
  dependencies: [
    common_dep,
    platform_dep,
    glib_dep,
    gio_dep,
    flac_dep,
    mpg123_dep,
    miniaudio_dep,
    sqlite_dep,
    avformat_dep,
    avcodec_dep,
    avutil_dep,
    swscale_dep,
    curl_dep,
    chromaprint_dep,
    taglib_dep,
    yyjson_dep,
  ],
)

apollond_core_dep = declare_dependency(
  link_with: apollond_core,
  include_directories: include_directories('.'),
  dependencies: [common_dep, platform_dep, glib_dep, gio_dep, sqlite_dep],
)

# Na Windowsie bez okna konsoli: dziennik idzie do pliku, a --console
# podłącza konsolę na żądanie (logfile.h, platform_console_attach()).
apollond = executable(
  'apollond',
  'main.c',
  platform_win_resources_daemon,
  dependencies: apollond_core_dep,
  win_subsystem: 'windows',
  install: true,
)
