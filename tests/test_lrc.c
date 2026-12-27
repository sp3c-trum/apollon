/*
 * common/lrc.c (M8.1): znaczniki czasu, powtórzenia i sortowanie, offset,
 * metadane, przerwy, znaczniki słów, kodowania (te same co M3U), tekst
 * niesynchronizowany i limity. Bez plików: bajty składa test.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <glib.h>

#include "lrc.h"

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

/*
 * Parsuje bajty i porównuje wynik z zapisem "czas|tekst\n" na linię, razem z
 * synced i offsetem.
 */
static bool gives_bytes(const char *data, size_t len, bool synced, int64_t offset, const char *want)
{
    lrc_lyrics *l = NULL;
    const int rc = lrc_parse(data, len, &l);
    if (rc != LRC_OK) {
        fprintf(stderr, "lrc_parse: %d\n", rc);
        return false;
    }
    GString *got = g_string_new(NULL);
    for (size_t i = 0; i < l->count; i++)
        g_string_append_printf(got, "%" G_GINT64_FORMAT "|%s\n", (gint64)l->lines[i].time_ms,
                               l->lines[i].text);
    const bool ok = l->synced == synced && l->offset_ms == offset && !l->truncated &&
                    strcmp(got->str, want) == 0;
    if (!ok)
        fprintf(stderr, "synced %d, offset %" G_GINT64_FORMAT ", linie:\n%s--- oczekiwane:\n%s",
                (int)l->synced, (gint64)l->offset_ms, got->str, want);
    g_string_free(got, TRUE);
    lrc_free(l);
    return ok;
}

static bool gives(const char *text, bool synced, int64_t offset, const char *want)
{
    return gives_bytes(text, strlen(text), synced, offset, want);
}

static int test_stamps(void)
{
    /* Każdy zapis ułamka; metadane i linie bez czasu znikają. */
    CHECK(gives("[ar:Pasmo]\n[ti:Żółw]\n[al:Łąka]\n[length:03:20]\nkomentarz\n"
                "[00:01]a\n[00:02.5]b\n[00:03.25]c\n[00:04.125]d\n[1:05:50]e\n[100:00.00]f\n",
                true, 0, "1000|a\n2500|b\n3250|c\n4125|d\n65500|e\n6000000|f\n"));
    /* CRLF, samo CR, brak końca ostatniej linii, spacje wokół. */
    CHECK(gives("[00:01.00] a \r\n\r\n[00:02.00]b\r  [00:03.00]  c", true, 0,
                "1000|a\n2000|b\n3000|c\n"));
    /* Refren: kilka znaczników na linię, nie po kolei. */
    CHECK(gives("[00:30.00][00:10.00] [00:50.00]Refren\n[00:20.00]Zwrotka\n", true, 0,
                "10000|Refren\n20000|Zwrotka\n30000|Refren\n50000|Refren\n"));
    /* Równe czasy zachowują kolejność z pliku. */
    CHECK(gives("[00:05.00]z\n[00:01.00]c\n[00:01.00]a\n[00:01.00]b\n", true, 0,
                "1000|c\n1000|a\n1000|b\n5000|z\n"));
    /* Pusta linia z czasem to przerwa. */
    CHECK(gives("[00:01.00]a\n[00:02.00]\n[00:09.00]b\n", true, 0, "1000|a\n2000|\n9000|b\n"));
    /* To nie są znaczniki. */
    CHECK(gives("[00:61.00]x\n[0a:01]x\n[00:01.1234]x\n[00:01\n[:01]x\n[00:07.00]a [00:08] b\n",
                true, 0, "7000|a [00:08] b\n"));
    return 0;
}

static int test_offset(void)
{
    /* Dodatni: tekst wcześniej, nie przed zerem. Działa też za liniami. */
    CHECK(gives("[offset:+500]\n[00:00.20]a\n[00:02.00]b\n", true, 500, "0|a\n1500|b\n"));
    CHECK(gives("[00:02.00]b\n[OFFSET: 500 ]\n", true, 500, "1500|b\n"));
    CHECK(gives("[offset:-250]\n[00:02.00]b\n", true, -250, "2250|b\n"));
    /* Śmieci w offsecie. */
    CHECK(gives("[offset:abc]\n[00:02.00]b\n", true, 0, "2000|b\n"));
    CHECK(gives("[offset:99999999999999999999]\n[00:02.00]b\n", true, 0, "2000|b\n"));
    return 0;
}

static int test_words(void)
{
    lrc_lyrics *l = NULL;
    const char *text = "[offset:100]\n"
                       "[00:10.00][00:20.00]<00:10.00> Żółw <00:10.50> idzie<00:11.00>\n"
                       "[00:30.00]2 <3 kocham\n";
    CHECK(lrc_parse_text(text, &l) == LRC_OK);
    CHECK(l->synced && l->count == 3);
    CHECK(strcmp(l->lines[0].text, "Żółw idzie") == 0);
    CHECK(strcmp(l->lines[1].text, "Żółw idzie") == 0);
    CHECK(l->lines[0].time_ms == 9900 && l->lines[1].time_ms == 19900);
    CHECK(l->lines[0].word_count == 3 && l->lines[1].word_count == 3);
    const lrc_word *w = l->lines[0].words;
    CHECK(w[0].time_ms == 9900 && w[0].offset == 0);
    CHECK(w[1].time_ms == 10400 && strcmp(l->lines[0].text + w[1].offset, "idzie") == 0);
    CHECK(w[2].time_ms == 10900 && w[2].offset == strlen("Żółw idzie"));
    /* W powtórzeniu słowa przesunięte razem z linią. */
    CHECK(l->lines[1].words[1].time_ms == 20400);
    /* Zwykłe "<" zostaje. */
    CHECK(strcmp(l->lines[2].text, "2 <3 kocham") == 0 && l->lines[2].word_count == 0);
    lrc_free(l);
    return 0;
}

static int test_plain(void)
{
    CHECK(gives("\n\n[ar:Pasmo]\n[Refren]\nPierwsza\n\n  Druga  \n[offset:500]\n\n", false, 0,
                "-1|[Refren]\n-1|Pierwsza\n-1|\n-1|Druga\n"));
    CHECK(gives("", false, 0, ""));
    CHECK(gives("[ar:Pasmo]\n[ti:Nic]\n\n", false, 0, ""));

    lrc_lyrics *l = NULL;
    CHECK(lrc_parse_text("[00:01.00]\n[00:02.00]\n", &l) == LRC_OK);
    CHECK(l->count == 2 && lrc_is_empty(l));
    lrc_free(l);
    CHECK(lrc_parse_text("a", &l) == LRC_OK && !lrc_is_empty(l));
    lrc_free(l);
    CHECK(lrc_is_empty(NULL));
    CHECK(lrc_parse(NULL, 1, &l) == LRC_ERR_INVAL && l == NULL);
    CHECK(lrc_parse_text(NULL, &l) == LRC_ERR_INVAL && l == NULL);
    return 0;
}

static int test_encodings(void)
{
    const char *utf8 = "[00:01.00]ąęł żółw\n";
    const char *want = "1000|ąęł żółw\n";
    char *bom = g_strconcat("\xEF\xBB\xBF", utf8, NULL);
    CHECK(gives(utf8, true, 0, want));
    CHECK(gives(bom, true, 0, want));
    g_free(bom);

    static const struct {
        const char *charset;
        const char *bom;
        size_t bom_len;
    } encodings[] = {{"UTF-16LE", "\xFF\xFE", 2}, {"UTF-16BE", "\xFE\xFF", 2}, {"CP1250", "", 0}};
    for (size_t i = 0; i < G_N_ELEMENTS(encodings); i++) {
        gsize len = 0;
        char *body = g_convert(utf8, -1, encodings[i].charset, "UTF-8", NULL, &len, NULL);
        CHECK(body != NULL);
        GString *data = g_string_new_len(encodings[i].bom, (gssize)encodings[i].bom_len);
        g_string_append_len(data, body, (gssize)len);
        const bool ok = gives_bytes(data->str, data->len, true, 0, want);
        g_string_free(data, TRUE);
        g_free(body);
        CHECK(ok);
    }

    /* BOM obiecuje UTF-8, a treść nim nie jest. (CP1250 nie wystarczy: iconv na
     * Windowsie przyjmuje także bajty bez przypisanego znaku.) */
    lrc_lyrics *l = NULL;
    CHECK(lrc_parse("\xEF\xBB\xBF[00:01]\xFF", 11, &l) == LRC_ERR_ENCODING && l == NULL);
    CHECK(lrc_parse_text("\xFF", &l) == LRC_ERR_ENCODING && l == NULL);
    return 0;
}

static int test_limits(void)
{
    lrc_lyrics *l = NULL;
    char *data = g_malloc(LRC_MAX_BYTES + 1);
    memset(data, 'a', LRC_MAX_BYTES + 1);
    CHECK(lrc_parse(data, LRC_MAX_BYTES + 1, &l) == LRC_ERR_TOO_BIG && l == NULL);
    g_free(data);

    /* Za długa linia: cięta na granicy znaku. */
    GString *s = g_string_new("x");
    while (s->len <= LRC_MAX_LINE_BYTES)
        g_string_append(s, "ż");
    CHECK(lrc_parse_text(s->str, &l) == LRC_OK);
    CHECK(l->truncated && l->count == 1);
    CHECK(strlen(l->lines[0].text) == LRC_MAX_LINE_BYTES - 1);
    CHECK(g_utf8_validate(l->lines[0].text, -1, NULL));
    lrc_free(l);

    /* Setki znaczników przed długą linią: suma tekstu ograniczona. */
    g_string_truncate(s, 0);
    for (int i = 0; i < 2000; i++)
        g_string_append(s, "[00:01]");
    const size_t text_at = s->len;
    while (s->len < text_at + 10000)
        g_string_append_c(s, 'b');
    CHECK(lrc_parse_text(s->str, &l) == LRC_OK);
    CHECK(l->truncated && l->count > 0 && l->count * 10000 <= LRC_MAX_TOTAL_BYTES);
    lrc_free(l);

    /* Za dużo linii. */
    g_string_truncate(s, 0);
    for (size_t i = 0; i < LRC_MAX_LINES + 10; i++)
        g_string_append(s, "a\n");
    CHECK(lrc_parse_text(s->str, &l) == LRC_OK);
    CHECK(l->truncated && l->count == LRC_MAX_LINES);
    lrc_free(l);
    g_string_free(s, TRUE);
    return 0;
}

int main(void)
{
    if (test_stamps() != 0 || test_offset() != 0 || test_words() != 0 || test_plain() != 0 ||
        test_encodings() != 0 || test_limits() != 0)
        return 1;
    printf("test_lrc: OK\n");
    return 0;
}
