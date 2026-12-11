/*
 * uri — postać kanoniczna ścieżek i URI utworów (docs/PROTOCOL.md §3).
 *
 * Jedna reguła dla folderów biblioteki (db_folder_normalize), URI ze skanera,
 * poleceń queue_add / queue_replace / playlist_add i importu M3U: ścieżka
 * bezwzględna w UTF-8, bez "." i "..", z ukośnikami /, bez podwójnych
 * ukośników, bez końcowego / (poza korzeniem "C:/" albo "/"), litera dysku
 * wielka. Wielkość pozostałych liter zostaje — dopasowanie do pisowni
 * biblioteki na systemach bez rozróżniania wielkości liter robi demon
 * (library_canonical_uris), bo potrzebuje bazy.
 *
 * Czyste funkcje bez stanu, bez I/O (pliku nie trzeba mieć na dysku).
 */
#ifndef APOLLON_URI_H
#define APOLLON_URI_H

/* Kody jak PROTOCOL_*: 0 = OK. */
enum {
    URI_OK = 0,
    URI_ERR_INVAL = -1, /* to nie URI albo ścieżka względna / spoza UTF-8 */
    URI_ERR_NOMEM = -2,
};

/*
 * Ścieżka w postaci kanonicznej (wyżej). NULL, gdy ścieżka nie jest
 * bezwzględna (g_path_is_absolute) albo nie jest UTF-8. g_free().
 */
char *uri_path_normalize(const char *path);

/*
 * URI w postaci kanonicznej: "local:<ścieżka>" z uri_path_normalize(); inne
 * schematy bez zmian (tylko sprawdzenie kształtu, protocol_uri_is_valid).
 * *out zwalnia g_free(). URI_ERR_INVAL: zły kształt albo ścieżka local:
 * względna.
 */
int uri_normalize(const char *uri, char **out);

#endif
