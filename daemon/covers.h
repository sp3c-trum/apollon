/*
 * covers — okładki: skrót treści, sprawdzenie obrazu i miniatury JPEG.
 *
 * Bez bazy i bez wątków. Dekodowanie, skalowanie i kodowanie robi FFmpeg
 * (libavcodec + libswscale). Miniatury mają COVERS_SIZE_COUNT rozmiarów
 * (dłuższy bok, bez powiększania) i leżą w katalogu okładek jako
 * <skrót>_<rozmiar>.jpg — opis w docs/DATABASE.md.
 */
#ifndef APOLLON_COVERS_H
#define APOLLON_COVERS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    COVERS_OK = 0,
    COVERS_ERR_INVAL = -1,   /* błędny argument */
    COVERS_ERR_NOMEM = -2,   /* brak pamięci */
    COVERS_ERR_IO = -3,      /* nie da się przeczytać obrazu albo zapisać miniatury */
    COVERS_ERR_FORMAT = -4,  /* to nie JPEG ani PNG albo obraz jest uszkodzony */
    COVERS_ERR_TOO_BIG = -5, /* ponad COVERS_MAX_BYTES albo COVERS_MAX_PIXELS */
};

/* SHA-1 szesnastkowo, małymi literami. */
#define COVERS_HASH_LEN 40

#define COVERS_MAX_BYTES ((size_t)32 * 1024 * 1024)
#define COVERS_MAX_PIXELS (64 * 1024 * 1024)

/* Rozmiary miniatur (dłuższy bok w pikselach), rosnąco. */
#define COVERS_SIZE_COUNT 3
extern const int covers_sizes[COVERS_SIZE_COUNT];

typedef struct {
    char hash[COVERS_HASH_LEN + 1];
    const char *mime;  /* "image/jpeg" albo "image/png" (stała, nie zwalniać) */
    int width, height; /* piksele oryginału */
    int generated;     /* ile plików miniatur zapisało to wywołanie */
} covers_info;

/* Skrót treści obrazu. */
void covers_hash(const uint8_t *data, size_t size, char hash[COVERS_HASH_LEN + 1]);

/*
 * Dekoduje obraz (sprawdza, że jest cały, i ustala wymiary), a w katalogu
 * `dir` (tworzonym w razie potrzeby) zapisuje brakujące miniatury.
 * Istniejących nie rusza. `hash` z covers_hash() tych samych bajtów.
 */
int covers_prepare(const uint8_t *data, size_t size, const char *hash, const char *dir,
                   covers_info *out);

/* Wymiary obrazu po zdekodowaniu (do testów i sprawdzania miniatur). */
int covers_image_size(const uint8_t *data, size_t size, int *width, int *height);

/*
 * Okładka zapisana jako plik w katalogu albumu. Bez rozróżniania wielkości
 * liter, w kolejności: cover, folder, front (.jpg, .jpeg, .png), na końcu
 * AlbumArt_*_Large.jpg (Windows Media Player). Pliki ukryte i systemowe się
 * liczą (WMP tak zapisuje Folder.jpg); pomijane są tylko nazwy od kropki.
 * *path (g_free) = NULL, gdy żadnego nie ma.
 */
int covers_find_folder_image(const char *dir, char **path);

/* Czy covers_find_folder_image() bierze pod uwagę plik o tej nazwie (bez katalogu). */
bool covers_is_folder_image(const char *name);

/* Katalog miniatur dla bazy: <katalog bazy>/covers. g_free(). */
char *covers_dir_for_db(const char *db_path);

/* Ścieżka miniatury. g_free(). */
char *covers_thumb_path(const char *dir, const char *hash, int size);

/*
 * Usuwa z katalogu miniatury, dla których keep(user, skrót) zwraca false,
 * i pozostałości po przerwanym zapisie (*.tmp). Innych plików nie rusza.
 * *removed (może być NULL) dostaje liczbę usuniętych plików.
 */
int covers_sweep(const char *dir, bool (*keep)(void *user, const char *hash), void *user,
                 int *removed);

/* Opis kodu błędu po polsku. */
const char *covers_error_text(int rc);

#endif
