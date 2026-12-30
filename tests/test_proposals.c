/*
 * Pliki bez tagów w GUI (M12.7): pasek nad widokami, zgoda, okno przeglądu, poprawki
 * i decyzje. Demona zastępuje nadawca, który odpowiada w idle, a decyzje zapisuje w bazie
 * tymi samymi funkcjami co demon (daemon/db.h).
 * APOLLON_TEST_PROPOSALS_PNG=<katalog>: zamiast testu zrzuty (motyw ciemny i jasny).
 * Ostrzeżenia i critical GTK są fatalne. Bez ekranu: SKIP.
 */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <adwaita.h>
#include <glib/gstdio.h>

#include "db.h"
#include "db_internal.h"
#include "gui_settings.h"
#include "identify_flow.h"
#include "platform/startup.h"
#include "platform/window.h"
#include "proposals_dialog.h"
#include "theme_manager.h"
#include "ui_text.h"
#include "untagged_bar.h"
#include "window.h"

static int failed;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "%s:%d: niespełnione: %s\n", __FILE__, __LINE__, #cond);               \
            failed = 1;                                                                            \
            goto out;                                                                              \
        }                                                                                          \
    } while (0)

typedef struct {
    char *dir, *ini, *db_path;
    db *d;
    ApollonWindow *win;
    ApollonThemeManager *themes;
    ApollonProposals *m;
    ApollonProposalsDialog *dlg;
    guint pending;
    bool user_key, refuse;
    GString *log; /* polecenia zmieniające */
    guint settings_opened;
    protocol_settings settings; /* tylko tagger_write_files */
    int64_t undo_files;
} ctx;

static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    const char *entry;
    while (dir != NULL && (entry = g_dir_read_name(dir)) != NULL) {
        char *child = g_build_filename(path, entry, NULL);
        if (g_file_test(child, G_FILE_TEST_IS_DIR))
            remove_tree(child);
        else
            g_remove(child);
        g_free(child);
    }
    if (dir != NULL)
        g_dir_close(dir);
    g_rmdir(path);
}

static bool spin_until(bool (*cond)(void *), void *data)
{
    const gint64 end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    while (!cond(data)) {
        if (g_get_monotonic_time() > end)
            return false;
        g_main_context_iteration(NULL, FALSE);
        g_usleep(500);
    }
    return true;
}

static bool idle(void *data)
{
    ctx *c = data;
    return c->pending == 0 && !apollon_proposals_is_busy(c->m);
}

/* ---- „demon” ---------------------------------------------------------------------- */

typedef struct {
    ctx *c;
    gui_reply_fn done;
    gpointer user;
    protocol_response resp;
    bool ok;
} reply;

static gboolean deliver(gpointer data)
{
    reply *r = data;
    r->done(r->ok ? &r->resp : NULL, r->ok ? NULL : "Demon odmówił", r->user);
    r->c->pending--;
    g_free(r);
    return G_SOURCE_REMOVE;
}

static void decide(ctx *c, const protocol_command *cmd, protocol_response *resp)
{
    static const char *const names[] = {"none", "accept", "reject"};
    for (size_t i = 0; i < cmd->decision_count; i++) {
        const protocol_tag_decision *it = &cmd->decisions[i];
        const db_proposal_tags tags = {.artist = it->artist,
                                       .title = it->title,
                                       .album = it->album,
                                       .album_artist = it->album_artist,
                                       .track_no = it->track_no,
                                       .track_total = it->track_total,
                                       .disc_no = it->disc_no,
                                       .disc_total = it->disc_total,
                                       .year = it->year};
        char *name = g_path_get_basename(it->uri);
        g_string_append_printf(c->log, "%s:%s%s ", names[it->decision], name,
                               it->has_tags ? "+tagi" : "");
        g_free(name);
        if (db_proposal_decide(c->d, it->uri, (db_proposal_decision)it->decision,
                               it->has_tags ? &tags : NULL) == DB_OK &&
            (it->decision == PROTOCOL_DECISION_ACCEPT ? db_write_request(c->d, it->uri, cmd->batch)
                                                      : db_write_forget(c->d, it->uri)) == DB_OK)
            resp->decided++;
        else
            resp->decide_skipped++;
    }
}

static void fake_send(gpointer user, protocol_command *cmd, gui_reply_fn done, gpointer done_user)
{
    ctx *c = user;
    reply *r = g_new0(reply, 1);
    *r = (reply){.c = c, .done = done, .user = done_user, .ok = !c->refuse};
    r->resp.ok = true;
    r->resp.has_app_key = true;
    r->resp.settings = c->settings;
    r->resp.undo_files = c->undo_files;
    r->resp.undo_at = 1798640000;
    r->resp.has_user_key = c->user_key;
    if (cmd->cmd == PROTOCOL_CMD_TAGGER_IDENTIFY) {
        g_string_append_printf(c->log, "identify%s:%d ", cmd->offline ? "-offline" : "",
                               (int)cmd->uri_count);
        r->resp.tagger_total = 3;
    } else if (cmd->cmd == PROTOCOL_CMD_TAGGER_CANCEL) {
        g_string_append(c->log, "cancel ");
    } else if (cmd->cmd == PROTOCOL_CMD_TAGGER_UNDO) {
        g_string_append(c->log, "undo ");
    } else if (cmd->cmd == PROTOCOL_CMD_TAGGER_DECIDE && r->ok) {
        decide(c, cmd, &r->resp);
    }
    c->pending++;
    g_idle_add(deliver, r);
}

static bool put_track(ctx *c, const char *name)
{
    char *path = g_strdup_printf("C:/Muzyka/%s", name), *uri = g_strconcat("local:", path, NULL);
    const db_track t = {.uri = uri, .path = path, .folder_id = 1, .title = name, .untagged = true};
    const int rc = db_track_put(c->d, &t, NULL);
    g_free(uri);
    g_free(path);
    return rc == DB_OK;
}

static bool put_proposal(ctx *c, const char *name, db_proposal_source source, int confidence,
                         const char *artist, const char *title, const char *album, int no)
{
    char *uri = g_strdup_printf("local:C:/Muzyka/%s", name);
    const db_proposal p = {.uri = uri,
                           .source = source,
                           .confidence = confidence,
                           .score = NAN,
                           .tags = {.artist = artist,
                                    .title = title,
                                    .album = album,
                                    .track_no = no,
                                    .year = album != NULL ? 1997 : 0}};
    const int rc = db_proposal_put(c->d, &p);
    g_free(uri);
    return rc == DB_OK;
}

static bool refresh(ctx *c)
{
    apollon_proposals_refresh(c->m);
    return spin_until(idle, c);
}

static void send_event(ctx *c, protocol_event ev)
{
    apollon_proposals_event(c->m, &ev);
}

/* ---- pomocnicze ------------------------------------------------------------------------ */

static ApollonUntaggedBar *bar(ctx *c)
{
    return apollon_window_get_untagged_bar(c->win);
}

static bool bar_is(ctx *c, const char *want)
{
    const char *got = apollon_untagged_bar_get_text(bar(c));
    if (g_strcmp0(got, want) == 0)
        return true;
    fprintf(stderr, "pasek: jest „%s”, ma być „%s”\n", got != NULL ? got : "(schowany)",
            want != NULL ? want : "(schowany)");
    return false;
}

static void click(gpointer button)
{
    g_signal_emit_by_name(button, "clicked");
}

static bool log_is(ctx *c, const char *want)
{
    const bool ok = strcmp(c->log->str, want) == 0;
    if (!ok)
        fprintf(stderr, "polecenia: „%s”, ma być „%s”\n", c->log->str, want);
    g_string_truncate(c->log, 0);
    return ok;
}

static bool question_open(void *data)
{
    (void)data;
    return apollon_identify_get_question() != NULL;
}

static bool question_gone(void *data)
{
    (void)data;
    return apollon_identify_get_question() == NULL;
}

/* Odpowiedź w oknie pytania i jego zamknięcie. */
static bool answer(ctx *c, const char *response)
{
    if (!spin_until(question_open, NULL))
        return false;
    AdwDialog *q = apollon_identify_get_question();
    if (!adw_alert_dialog_has_response(ADW_ALERT_DIALOG(q), response))
        return false;
    g_signal_emit_by_name(q, "response", response);
    adw_dialog_force_close(q);
    return spin_until(question_gone, NULL) && spin_until(idle, c);
}

/* Wiersze listy jako tekst: „#” nagłówek, „x” zaznaczony. */
static bool rows_are(ctx *c, const char *want)
{
    GListModel *l = apollon_proposals_get_store(c->m);
    GString *out = g_string_new(NULL);
    for (guint i = 0; i < g_list_model_get_n_items(l); i++) {
        ApollonProposal *p = g_list_model_get_item(l, i);
        const proposal_row_kind kind = apollon_proposal_get_kind(p);
        gboolean some = FALSE;
        const gboolean on = apollon_proposal_get_selected(p, &some);
        const char *name = kind == PROPOSAL_ROW_FILE       ? apollon_proposal_get_file_name(p)
                           : kind == PROPOSAL_ROW_ALBUM    ? apollon_proposal_get_fields(p)->album
                           : kind == PROPOSAL_ROW_NO_ALBUM ? "bez albumu"
                                                           : "nierozpoznane";
        g_string_append_printf(out, "%s%s%s|", kind == PROPOSAL_ROW_FILE ? "" : "#", name,
                               on     ? " x"
                               : some ? " ~"
                                      : "");
        g_object_unref(p);
    }
    const bool ok = strcmp(out->str, want) == 0;
    if (!ok)
        fprintf(stderr, "lista: %s\nma być: %s\n", out->str, want);
    g_string_free(out, TRUE);
    return ok;
}

/* Wiersz o nazwie pliku albo albumu (referencja należy do modelu). */
static ApollonProposal *row(ctx *c, const char *name)
{
    GListModel *l = apollon_proposals_get_store(c->m);
    for (guint i = 0; i < g_list_model_get_n_items(l); i++) {
        ApollonProposal *p = g_list_model_get_item(l, i);
        g_object_unref(p);
        const char *own = apollon_proposal_get_kind(p) == PROPOSAL_ROW_FILE
                              ? apollon_proposal_get_file_name(p)
                              : apollon_proposal_get_fields(p)->album;
        if (g_strcmp0(own, name) == 0)
            return p;
    }
    return NULL;
}

static gpointer child(ctx *c, const char *name)
{
    return gtk_widget_get_template_child(GTK_WIDGET(c->dlg), APOLLON_TYPE_PROPOSALS_DIALOG, name);
}

static bool toast_is(ctx *c, const char *want)
{
    const char *got = apollon_proposals_dialog_get_last_toast(c->dlg);
    if (g_strcmp0(got, want) == 0)
        return true;
    fprintf(stderr, "komunikat: „%s”, ma być „%s”\n", got != NULL ? got : "", want);
    return false;
}

static void open_dialog(ctx *c)
{
    c->dlg = apollon_proposals_dialog_new(c->m, NULL);
    g_object_add_weak_pointer(G_OBJECT(c->dlg), (gpointer *)&c->dlg);
    adw_dialog_present(ADW_DIALOG(c->dlg), GTK_WIDGET(c->win));
}

static bool dialog_gone(void *data)
{
    return ((ctx *)data)->dlg == NULL;
}

/* ---- pasek i zgoda ------------------------------------------------------------------------ */

static void test_bar(ctx *c)
{
    CHECK(bar_is(c, NULL)); /* bez połączenia przyciski nic by nie dały */
    apollon_proposals_set_connected(c->m, TRUE);
    CHECK(spin_until(idle, c));
    CHECK(bar_is(c, "Znaleziono 5 plików bez tagów"));

    /* „Nie teraz”: schowany do wzrostu liczby, także po restarcie. */
    click(apollon_untagged_bar_get_secondary(bar(c)));
    CHECK(bar_is(c, NULL));
    CHECK(refresh(c) && bar_is(c, NULL));
    gui_settings s;
    gui_settings_load(c->ini, &s);
    const int dismissed = s.tagger_dismissed;
    gui_settings_clear(&s);
    CHECK(dismissed == 5);
    CHECK(put_track(c, "nowy.mp3"));
    send_event(c, (protocol_event){.type = PROTOCOL_EVENT_UNTAGGED_FOUND, .untagged_count = 6});
    CHECK(spin_until(idle, c) && bar_is(c, "Znaleziono 6 plików bez tagów"));

    /* Ustawienie wyłączone: żadnego paska. */
    apollon_proposals_set_ask(c->m, FALSE);
    CHECK(bar_is(c, NULL));
    apollon_proposals_set_ask(c->m, TRUE);

    /* Bez klucza: ustawienia albo same nazwy; nic nie idzie do sieci. */
    click(apollon_untagged_bar_get_primary(bar(c)));
    CHECK(answer(c, "settings"));
    CHECK(c->settings_opened == 1 && log_is(c, ""));
    click(apollon_untagged_bar_get_primary(bar(c)));
    CHECK(answer(c, "names"));
    CHECK(log_is(c, "identify-offline:0 ") && !apollon_proposals_get_consent(c->m));
    CHECK(bar_is(c, "Rozpoznawanie plików: 0 z 3"));
    send_event(c, (protocol_event){
                      .type = PROTOCOL_EVENT_TAGGER_PROGRESS, .tagger_done = 2, .tagger_total = 3});
    CHECK(bar_is(c, "Rozpoznawanie plików: 2 z 3"));
    click(apollon_untagged_bar_get_secondary(bar(c)));
    CHECK(spin_until(idle, c) && log_is(c, "cancel "));
    send_event(c, (protocol_event){.type = PROTOCOL_EVENT_TAGGER_FINISHED,
                                   .tagger_reason = PROTOCOL_TAGGER_CANCELLED});
    CHECK(spin_until(idle, c) && bar_is(c, "Znaleziono 6 plików bez tagów"));

    /* Z kluczem: najpierw zgoda, potem już bez pytania. */
    c->user_key = true;
    click(apollon_untagged_bar_get_primary(bar(c)));
    CHECK(answer(c, "cancel") && log_is(c, ""));
    click(apollon_untagged_bar_get_primary(bar(c)));
    CHECK(answer(c, "online") && log_is(c, "identify:0 "));
    CHECK(apollon_proposals_get_consent(c->m));
    send_event(c, (protocol_event){.type = PROTOCOL_EVENT_TAGGER_FINISHED,
                                   .tagger_reason = PROTOCOL_TAGGER_NETWORK});
    CHECK(spin_until(idle, c));
    CHECK(bar_is(c, "Brak połączenia z siecią. Gotowe propozycje zostały zachowane."));
    click(apollon_untagged_bar_get_primary(bar(c))); /* „Spróbuj ponownie” */
    CHECK(spin_until(idle, c) && log_is(c, "identify:0 "));

    CHECK(put_proposal(c, "01.mp3", DB_PROPOSAL_SOURCE_ACOUSTID, 3, "Łąki", "Świt", "Pola", 1));
    CHECK(put_proposal(c, "02.mp3", DB_PROPOSAL_SOURCE_ACOUSTID, 2, "Łąki", "Zmierzch", "Pola", 2));
    CHECK(put_proposal(c, "Abc - Def.mp3", DB_PROPOSAL_SOURCE_FILENAME, 1, "Abc", "Def", NULL, 0));
    CHECK(put_proposal(c, "szum.mp3", DB_PROPOSAL_SOURCE_NONE, 0, NULL, NULL, NULL, 0));
    send_event(c, (protocol_event){.type = PROTOCOL_EVENT_TAGGER_FINISHED,
                                   .tagger_reason = PROTOCOL_TAGGER_DONE});
    CHECK(spin_until(idle, c));
    CHECK(bar_is(c, "Propozycje tagów czekają na sprawdzenie: 3 pliki"));
out:;
}

/* ---- okno przeglądu ------------------------------------------------------------------------- */

static bool selected_count_is(ctx *c, gint64 accepted)
{
    return refresh(c) && apollon_proposals_get_counts(c->m)->accepted == accepted;
}

static char *uri_of(const char *name)
{
    return g_strconcat("local:C:/Muzyka/", name, NULL);
}

/* Powód czekania zlecenia pliku, jak po nieudanej próbie demona. */
static bool set_write(ctx *c, const char *name, protocol_write_reason reason)
{
    char *uri = uri_of(name);
    char *sql =
        g_strdup_printf("UPDATE tag_writes SET reason = %d WHERE uri = '%s'", (int)reason, uri);
    const bool ok = sqlite3_exec(db_handle(c->d), sql, NULL, NULL, NULL) == SQLITE_OK;
    g_free(sql);
    g_free(uri);
    return ok;
}

static bool fail_write(ctx *c, const char *name, protocol_write_reason reason)
{
    GPtrArray *rows = NULL;
    char *uri = uri_of(name);
    bool ok = db_writes_load(c->d, DB_WRITE_WAITING, &rows) == DB_OK;
    int n = 0;
    for (guint i = 0; ok && i < rows->len; i++) {
        const db_write *w = g_ptr_array_index(rows, i);
        if (strcmp(w->uri, uri) == 0)
            n += db_write_failed(c->d, w, (int)reason) == DB_OK;
    }
    if (rows != NULL)
        db_writes_free(rows);
    g_free(uri);
    return ok && n == 1;
}

static bool write_plan_is(ctx *c, const char *want)
{
    const char *got = gtk_label_get_text(child(c, "write_label"));
    const bool ok = strcmp(got, want) == 0 && gtk_widget_get_visible(child(c, "write_label"));
    if (!ok)
        fprintf(stderr, "plan: „%s”, ma być „%s”\n", got, want);
    return ok;
}

static void test_dialog(ctx *c)
{
    open_dialog(c);
    CHECK(bar_is(c, NULL)); /* wynik widać w oknie */
    /* Domyślnie zaznaczona tylko wysoka pewność. */
    CHECK(
        rows_are(c, "#Pola ~|01.mp3 x|02.mp3|#bez albumu|Abc - Def.mp3|#nierozpoznane|szum.mp3|"));
    CHECK(gtk_widget_get_visible(child(c, "identify_button"))); /* dwa jeszcze nieruszane */

    /* Nagłówek zaznacza grupę; nierozpoznanego zaznaczyć się nie da. */
    apollon_proposals_select(c->m, row(c, "Pola"), TRUE);
    apollon_proposals_select(c->m, row(c, "szum.mp3"), TRUE);
    CHECK(rows_are(c,
                   "#Pola x|01.mp3 x|02.mp3 x|#bez albumu|Abc - Def.mp3|#nierozpoznane|szum.mp3|"));
    apollon_proposals_select(c->m, row(c, "02.mp3"), FALSE);

    /* Ręczne wpisanie: plik wychodzi z nierozpoznanych i jest zaznaczony. */
    apollon_proposals_dialog_edit(c->dlg, row(c, "szum.mp3"));
    gtk_editable_set_text(child(c, "title_row"), "  Szum  ");
    gtk_editable_set_text(child(c, "artist_row"), "Morze");
    click(child(c, "save_button"));
    CHECK(rows_are(c, "#Pola ~|01.mp3 x|02.mp3|#bez albumu ~|Abc - Def.mp3|szum.mp3 x|"));
    CHECK(strcmp(apollon_proposal_get_fields(row(c, "szum.mp3"))->title, "Szum") == 0);

    /* Wspólne pola grupy; poprawka przeżywa odczyt, numery utworów zostają. */
    apollon_proposals_dialog_edit(c->dlg, row(c, "Pola"));
    gtk_editable_set_text(child(c, "album_row"), "Pola i łąki");
    adw_spin_row_set_value(child(c, "year_row"), 1998);
    click(child(c, "save_button"));
    CHECK(refresh(c));
    CHECK(rows_are(c, "#Pola i łąki ~|01.mp3 x|02.mp3|#bez albumu ~|Abc - Def.mp3|szum.mp3 x|"));
    CHECK(apollon_proposal_get_fields(row(c, "02.mp3"))->track_no == 2);
    CHECK(apollon_proposal_get_fields(row(c, "02.mp3"))->year == 1998);

    /* Odmowa niczego nie gubi. */
    c->refuse = true;
    click(child(c, "apply_button"));
    CHECK(spin_until(idle, c) && toast_is(c, "Demon odmówił"));
    c->refuse = false;
    CHECK(apollon_proposals_get_n_changes(c->m) == 3 && log_is(c, ""));

    click(child(c, "apply_button"));
    CHECK(spin_until(idle, c));
    CHECK(toast_is(c, "Demon odmówił")); /* o wyniku mówi dopiero koniec zapisu */
    CHECK(strstr(c->log->str, "accept:01.mp3+tagi") != NULL);
    CHECK(strstr(c->log->str, "accept:szum.mp3+tagi") != NULL);
    CHECK(strstr(c->log->str, "none:02.mp3+tagi") != NULL); /* sama poprawka */
    CHECK(strstr(c->log->str, "Abc") == NULL);
    g_string_truncate(c->log, 0);
    CHECK(selected_count_is(c, 2) && apollon_proposals_get_n_changes(c->m) == 0);
    CHECK(!gtk_widget_get_sensitive(child(c, "apply_button")));
    CHECK(!gtk_widget_get_visible(child(c, "write_label")));

    /* Postęp i koniec; jeden plik gra, więc czeka, a wycofać można go do końca. */
    int reason = 0;
    CHECK(apollon_proposal_get_write(row(c, "01.mp3"), &reason) == PROPOSAL_WRITE_WAITING);
    send_event(c, (protocol_event){.type = PROTOCOL_EVENT_TAGGER_WRITE_PROGRESS,
                                   .tagger_done = 1,
                                   .tagger_total = 2});
    CHECK(gtk_widget_get_visible(child(c, "progress_box")));
    CHECK(strcmp(gtk_label_get_text(child(c, "progress_label")), "Zapisywanie tagów: 1 z 2") == 0);
    CHECK(set_write(c, "01.mp3", PROTOCOL_WRITE_BUSY));
    c->undo_files = 2;
    send_event(c, (protocol_event){.type = PROTOCOL_EVENT_TAGGER_WRITE_FINISHED,
                                   .write_files = 1,
                                   .write_waiting = 1});
    CHECK(toast_is(c, "Zapisano tagi w 1 pliku. 1 plik jest używany i poczeka, aż się zwolni."));
    CHECK(spin_until(idle, c) && !gtk_widget_get_visible(child(c, "progress_box")));
    CHECK(apollon_proposal_get_write(row(c, "01.mp3"), &reason) == PROPOSAL_WRITE_WAITING &&
          reason == PROTOCOL_WRITE_BUSY);
    CHECK(apollon_proposals_get_undo(c->m, NULL) == 2);
    apollon_proposals_select(c->m, row(c, "01.mp3"), FALSE);
    click(child(c, "apply_button"));
    CHECK(spin_until(idle, c) && log_is(c, "none:01.mp3 "));
    CHECK(toast_is(c, "Cofnięto decyzję dla 1 pliku."));
    /* Wysoka pewność nie zaznacza go z powrotem: następne „Zastosuj” by go zapisało. */
    CHECK(refresh(c) && !apollon_proposal_get_selected(row(c, "01.mp3"), NULL));
    CHECK(selected_count_is(c, 1));

    /* Pominięty przy zapisie: odznaczony, z powodem, można spróbować jeszcze raz. */
    CHECK(fail_write(c, "szum.mp3", PROTOCOL_WRITE_SPACE) && refresh(c));
    CHECK(apollon_proposal_get_write(row(c, "szum.mp3"), &reason) == PROPOSAL_WRITE_FAILED &&
          reason == PROTOCOL_WRITE_SPACE);
    CHECK(!apollon_proposal_get_selected(row(c, "szum.mp3"), NULL));
    CHECK(apollon_proposals_get_n_changes(c->m) == 0);
    apollon_proposals_select(c->m, row(c, "szum.mp3"), TRUE);
    CHECK(write_plan_is(c, "Tagi zostaną zapisane w 1 pliku."));
    c->settings.tagger_write_files = false;
    send_event(c,
               (protocol_event){.type = PROTOCOL_EVENT_SETTINGS_CHANGED, .settings = c->settings});
    CHECK(write_plan_is(c, "Tagi 1 pliku trafią tylko do biblioteki, plik się nie zmieni."));
    click(child(c, "apply_button"));
    CHECK(spin_until(idle, c) && log_is(c, "accept:szum.mp3 "));

    /* Zgoda z wersji, która nie zapisywała plików: zaznaczona, ale sama się nie zapisze. */
    CHECK(sqlite3_exec(db_handle(c->d), "DELETE FROM tag_writes", NULL, NULL, NULL) == SQLITE_OK);
    CHECK(refresh(c) && apollon_proposal_get_selected(row(c, "szum.mp3"), NULL));
    CHECK(apollon_proposals_get_n_writes(c->m) == 1 && log_is(c, ""));

    apollon_proposals_undo(c->m);
    CHECK(spin_until(idle, c) && log_is(c, "undo ") && toast_is(c, "Nie ma czego cofnąć"));

    /* Ponowne rozpoznanie zastępuje propozycję i jej zaznaczenie. */
    CHECK(put_proposal(c, "Abc - Def.mp3", DB_PROPOSAL_SOURCE_NONE, 0, NULL, NULL, NULL, 0));
    CHECK(refresh(c));
    char **uris = apollon_proposals_get_unrecognized_uris(c->m);
    const bool one = g_strv_length(uris) == 1;
    apollon_identify_start(GTK_WIDGET(c->dlg), c->m, uris);
    g_strfreev(uris);
    CHECK(one && spin_until(idle, c) && log_is(c, "identify:1 "));
    CHECK(gtk_widget_get_visible(child(c, "progress_box")));
    send_event(c, (protocol_event){.type = PROTOCOL_EVENT_TAGGER_FINISHED,
                                   .tagger_reason = PROTOCOL_TAGGER_USER_KEY});
    CHECK(spin_until(idle, c));
    CHECK(toast_is(c, "Rozpoznawanie wymaga poprawnego klucza AcoustID."));

    adw_dialog_force_close(ADW_DIALOG(c->dlg));
    CHECK(spin_until(dialog_gone, c));
out:;
}

/* ---- zrzuty ------------------------------------------------------------------------------------
 */

static void spin_for(int ms)
{
    const gint64 end = g_get_monotonic_time() + (gint64)ms * 1000;
    while (g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(500);
    }
}

static void shot(ctx *c, const char *dir, const char *theme, const char *name)
{
    spin_for(900);
    GdkTexture *t = platform_native_capture(GTK_NATIVE(c->win), NULL, NULL);
    char *file = g_strdup_printf("%s/%s-%s.png", dir, theme, name);
    if (t != NULL)
        gdk_texture_save_to_png(t, file);
    g_free(file);
    g_clear_object(&t);
}

static void dump(ctx *c, const char *dir)
{
    static const char *const themes[] = {"ciemny", "jasny"};
    platform_window_set_topmost(GTK_WINDOW(c->win), true);
    g_mkdir_with_parents(dir, 0755);
    apollon_proposals_set_connected(c->m, TRUE);
    spin_until(idle, c);
    for (size_t i = 0; i < G_N_ELEMENTS(themes); i++) {
        apollon_theme_manager_apply(c->themes, themes[i], NULL);
        shot(c, dir, themes[i], "pasek");
    }
    put_proposal(c, "01.mp3", DB_PROPOSAL_SOURCE_ACOUSTID, 3, "Łąki", "Świt", "Pola", 1);
    put_proposal(c, "02.mp3", DB_PROPOSAL_SOURCE_ACOUSTID, 2, "Łąki", "Zmierzch", "Pola", 2);
    put_proposal(c, "Abc - Def.mp3", DB_PROPOSAL_SOURCE_FILENAME, 1, "Abc", "Def", NULL, 0);
    put_proposal(c, "szum.mp3", DB_PROPOSAL_SOURCE_NONE, 0, NULL, NULL, NULL, 0);
    /* Jeden czeka na zwolnienie, jeden pominięty z najdłuższym powodem. */
    char *busy = uri_of("02.mp3"), *failed_uri = uri_of("Abc - Def.mp3");
    db_proposal_decide(c->d, busy, DB_PROPOSAL_ACCEPTED, NULL);
    db_proposal_decide(c->d, failed_uri, DB_PROPOSAL_ACCEPTED, NULL);
    db_write_request(c->d, busy, 1);
    db_write_request(c->d, failed_uri, 1);
    set_write(c, "02.mp3", PROTOCOL_WRITE_BUSY);
    fail_write(c, "Abc - Def.mp3", PROTOCOL_WRITE_CHANGED);
    g_free(busy);
    g_free(failed_uri);
    refresh(c);
    open_dialog(c);
    for (size_t i = 0; i < G_N_ELEMENTS(themes); i++) {
        apollon_theme_manager_apply(c->themes, themes[i], NULL);
        shot(c, dir, themes[i], "lista");
    }
    apollon_proposals_dialog_edit(c->dlg, row(c, "01.mp3"));
    shot(c, dir, "jasny", "edycja");
}

/* ---- całość
 * --------------------------------------------------------------------------------------- */

static void on_tagger_settings(GSimpleAction *a, GVariant *p, gpointer user)
{
    (void)a;
    (void)p;
    ((ctx *)user)->settings_opened++;
}

static void run(GtkApplication *app, ctx *c)
{
    static const char *const files[] = {"01.mp3", "02.mp3", "Abc - Def.mp3", "szum.mp3",
                                        "inny.mp3"};
    int64_t folder = 0;
    c->log = g_string_new(NULL);
    c->settings = PROTOCOL_SETTINGS_DEFAULT;
    c->dir = g_dir_make_tmp("apollon-propozycje-XXXXXX", NULL);
    CHECK(c->dir != NULL);
    c->ini = g_build_filename(c->dir, "gui.ini", NULL);
    c->db_path = g_build_filename(c->dir, "łąka.db", NULL);
    CHECK(db_open(c->db_path, DB_READ_WRITE, &c->d) == DB_OK);
    CHECK(db_folder_add(c->d, "C:/Muzyka", &folder) == DB_OK && folder == 1);
    for (size_t i = 0; i < G_N_ELEMENTS(files); i++)
        CHECK(put_track(c, files[i]));

    const GActionEntry entry = {.name = "tagger-settings", .activate = on_tagger_settings};
    g_action_map_add_action_entries(G_ACTION_MAP(app), &entry, 1, c);
    c->themes = apollon_theme_manager_new(c->dir, NULL);
    apollon_theme_manager_apply(c->themes, "ciemny", NULL);
    c->win = APOLLON_WINDOW(apollon_window_new(app, c->ini));
    const gui_sender sender = {.send = fake_send, .user = c};
    c->m = apollon_proposals_new(c->db_path, c->ini, &sender, &sender);
    apollon_untagged_bar_set_model(bar(c), c->m);
    gtk_window_present(GTK_WINDOW(c->win));

    if (g_getenv("APOLLON_TEST_PROPOSALS_PNG") != NULL) {
        dump(c, g_getenv("APOLLON_TEST_PROPOSALS_PNG"));
        goto out;
    }
    test_bar(c);
    if (!failed)
        test_dialog(c);
out:
    if (c->win != NULL)
        gtk_window_destroy(GTK_WINDOW(c->win));
    while (g_main_context_iteration(NULL, FALSE)) {
    }
    g_clear_object(&c->m);
    g_clear_object(&c->themes);
    db_close(c->d);
    g_string_free(c->log, TRUE);
    if (c->dir != NULL)
        remove_tree(c->dir);
    g_free(c->dir);
    g_free(c->ini);
    g_free(c->db_path);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    platform_console_init();
    ui_text_init();
    if (!gtk_init_check()) {
        fprintf(stderr, "brak ekranu — SKIP\n");
        return 77;
    }
    g_log_set_always_fatal(G_LOG_FATAL_MASK | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL);
    adw_init();
    AdwApplication *app =
        adw_application_new("io.github.sp3c_trum.Apollon", G_APPLICATION_NON_UNIQUE);
    if (!g_application_register(G_APPLICATION(app), NULL, NULL))
        return 1;
    ctx c = {0};
    run(GTK_APPLICATION(app), &c);
    g_object_unref(app);
    if (failed)
        return 1;
    printf("proposals: OK\n");
    return 0;
}
