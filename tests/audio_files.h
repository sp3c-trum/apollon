/*
 * audio_files — pliki FLAC i MP3 składane w testach bajt po bajcie: dźwięk z wygenerowanej
 * próbki, a przed nim dowolne bloki metadanych i ramki ID3v2, także takie, których ffmpeg
 * nie umie zapisać (APPLICATION, SEEKTABLE, PRIV, RVAD).
 */
#ifndef APOLLON_TESTS_AUDIO_FILES_H
#define APOLLON_TESTS_AUDIO_FILES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <glib.h>

GByteArray *audio_files_load(const char *path); /* NULL = błąd */
bool audio_files_save(const char *path, const GByteArray *bytes);

/* Sam dźwięk próbki; streaminfo (34 bajty) dla FLAC, dla MP3 NULL. */
GByteArray *audio_files_sound(const char *sample, uint8_t streaminfo[34]);

/* Blok metadanych FLAC (bez znacznika ostatniego) i komentarze ("KLUCZ=wartość", NULL). */
void audio_files_block(GByteArray *out, int type, const void *data, size_t len);
void audio_files_comments(GByteArray *out, const char *const *comments);
/* "fLaC", STREAMINFO, `blocks`, wyrównanie 100 bajtów i dźwięk. */
GByteArray *audio_files_flac(const uint8_t streaminfo[34], const GByteArray *blocks,
                             const GByteArray *sound);

/* Ramka ID3v2 (version 3 albo 4). */
void audio_files_frame(GByteArray *out, int version, const char *id, const void *data, size_t len);
/* Ramka tekstowa: UTF-16 z BOM w 2.3, UTF-8 w 2.4. `description` dla TXXX, inaczej NULL. */
void audio_files_text(GByteArray *out, int version, const char *id, const char *description,
                      const char *text);
/* Tag z ramkami (NULL = bez tagu), `padding` zer, dźwięk i `tail`, np. ID3v1 (NULL = nic). */
GByteArray *audio_files_mp3(int version, const GByteArray *frames, size_t padding,
                            const GByteArray *sound, const GByteArray *tail);

#endif
