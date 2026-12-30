/*
 * paths — katalogi danych apollon wspólne dla demona i klientów.
 */
#ifndef APOLLON_PATHS_H
#define APOLLON_PATHS_H

/*
 * Wersja przenośna: gdy obok programu leży plik portable.ini (paczka: obok katalogu
 * bin, inaczej w katalogu .exe), wszystko, co apollon zapisuje, trafia do <program>/data
 * zamiast do katalogów użytkownika. Treść pliku nie ma znaczenia. Zmienne APOLLON_*
 * niżej nadal mają pierwszeństwo (testy).
 */
#define PATHS_PORTABLE_MARKER "portable.ini"

/* <program>/data w wersji przenośnej, inaczej NULL. Katalogu nie tworzy. g_free(). */
char *paths_portable_dir(void);

/*
 * Baza biblioteki: %LOCALAPPDATA%\apollon\library.db, gdzie indziej
 * $XDG_STATE_HOME/apollon/library.db. Zmienna: APOLLON_DB. Obok niej są miniatury. g_free().
 */
char *paths_db_path(void);

/*
 * Domyślna nazwa kanału IPC (platform/ipc.h): "apollon-<użytkownik>", a w wersji
 * przenośnej z odciskiem jej katalogu, żeby okno nie trafiło do demona z inną bazą.
 * `part` != NULL dopisuje "-<part>". g_free(); NULL przy błędzie.
 */
char *paths_ipc_name(const char *part);

/*
 * Katalog dzienników demona: na Windowsie %LOCALAPPDATA%\apollon\logs,
 * gdzie indziej $XDG_STATE_HOME/apollon/logs. Zmienna środowiska
 * APOLLON_LOG_DIR ma pierwszeństwo (testy). GUI pokazuje go, gdy demon nie
 * może wystartować. g_free().
 */
char *paths_log_dir(void);

/*
 * Katalog ustawień apollon (np. gui.ini): na Windowsie %APPDATA%\apollon,
 * gdzie indziej $XDG_CONFIG_HOME/apollon. Zmienna APOLLON_CONFIG_DIR ma
 * pierwszeństwo (testy). Katalogu nie tworzy. g_free(); NULL przy błędzie.
 */
char *paths_config_dir(void);

/*
 * Katalog pobranych tekstów utworów: na Windowsie %LOCALAPPDATA%\apollon\lyrics,
 * gdzie indziej $XDG_DATA_HOME/apollon/lyrics. Zmienna APOLLON_LYRICS_DIR ma
 * pierwszeństwo (testy). Katalogu nie tworzy. g_free().
 */
char *paths_lyrics_dir(void);

/*
 * Oryginały okładek z propozycji tagów (daemon/tagger.h): APOLLON_TAGGER_DIR (testy)
 * albo %LOCALAPPDATA%\apollon\tagger. g_free().
 */
char *paths_tagger_dir(void);

/*
 * Pliki dołączone do programu (paczka M10): <katalog .exe>/../share/apollon. Zmienna
 * APOLLON_DATA_DIR ma pierwszeństwo (testy). W buildzie katalogu nie ma. g_free();
 * NULL przy błędzie.
 */
char *paths_program_data_dir(void);

#endif
