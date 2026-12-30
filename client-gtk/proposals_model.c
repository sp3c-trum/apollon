#include "proposals_model.h"

#include <string.h>

#include <glib/gi18n.h>

#include "db_read.h"
#include "gui_settings.h"
#include "search.h"
#include "ui_text.h"

struct _ApollonProposal {
    GObject parent;
    proposal_row_kind kind;
    char *key;          /* grupa */
    GPtrArray *members; /* nagłówek: pliki grupy (referencje) */

    proposal_read_item item; /* z bazy; `fields` po poprawkach */
    char *file_name;
    char *sort; /* wykonawca, album: kolejność grup */
    gboolean selected, edited;
};

enum { ROW_CHANGED, N_ROW_SIGNALS };
static guint row_signals[N_ROW_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonProposal, apollon_proposal, G_TYPE_OBJECT)

struct _ApollonProposals {
    GObject parent;
    char *db_path, *settings_path;
    gui_sender sender, slow;

    GListStore *store;
    GHashTable *files;   /* uri → ApollonProposal (referencja) */
    GHashTable *headers; /* klucz grupy → ApollonProposal (referencja) */
    proposal_read_counts counts;
    gboolean reading, again;
    guint applying;

    gboolean connected;
    gboolean ask, consent;
    gint64 dismissed; /* „Nie teraz” przy tylu plikach */

    gboolean running;
    gint64 done, total;
    guint finished; /* zdarzenia końca: mogą wyprzedzić odpowiedź */
    protocol_tagger_reason reason;
    gboolean show_result; /* pasek z wynikiem ostatniego rozpoznawania */

    gboolean writing, undoing, write_files;
    gint64 write_done, write_total;
    guint written; /* zdarzenia końca zapisu, jak finished */
    gint64 undo_files, undo_at;
};

enum { CHANGED, MESSAGE, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE(ApollonProposals, apollon_proposals, G_TYPE_OBJECT)

static void changed(ApollonProposals *m)
{
    g_signal_emit(m, signals[CHANGED], 0);
}

static void row_changed(ApollonProposal *p)
{
    g_signal_emit(p, row_signals[ROW_CHANGED], 0);
}

/* ---- wiersz ----------------------------------------------------------------- */

static void item_clear(proposal_read_item *it)
{
    g_free(it->uri);
    g_free(it->path);
    g_free(it->cover);
    proposal_fields_clear(&it->fields);
    memset(it, 0, sizeof(*it));
}

static void proposal_finalize(GObject *object)
{
    ApollonProposal *p = APOLLON_PROPOSAL(object);
    g_free(p->key);
    g_free(p->file_name);
    g_free(p->sort);
    g_clear_pointer(&p->members, g_ptr_array_unref);
    item_clear(&p->item);
    G_OBJECT_CLASS(apollon_proposal_parent_class)->finalize(object);
}

static void apollon_proposal_class_init(ApollonProposalClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = proposal_finalize;
    row_signals[ROW_CHANGED] = g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                            0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void apollon_proposal_init(ApollonProposal *p)
{
    (void)p;
}

static gboolean is_header(ApollonProposal *p)
{
    return p->kind != PROPOSAL_ROW_FILE;
}

static ApollonProposal *member(ApollonProposal *header, guint i)
{
    return g_ptr_array_index(header->members, i);
}

/* Dane pliku; nagłówka: pierwszego w grupie. */
static ApollonProposal *source_of(ApollonProposal *p)
{
    return is_header(p) ? member(p, 0) : p;
}

proposal_row_kind apollon_proposal_get_kind(ApollonProposal *p)
{
    return p->kind;
}

const char *apollon_proposal_get_uri(ApollonProposal *p)
{
    return p->item.uri;
}

const char *apollon_proposal_get_file_name(ApollonProposal *p)
{
    return p->file_name;
}

const proposal_fields *apollon_proposal_get_fields(ApollonProposal *p)
{
    return &source_of(p)->item.fields;
}

int apollon_proposal_get_source(ApollonProposal *p)
{
    return p->item.source;
}

int apollon_proposal_get_confidence(ApollonProposal *p)
{
    return p->item.confidence;
}

int apollon_proposal_get_write(ApollonProposal *p, int *reason)
{
    if (reason != NULL)
        *reason = p->item.write_reason;
    return p->item.write_state;
}

gboolean apollon_proposal_get_accepted(ApollonProposal *p)
{
    return p->item.decision == PROPOSAL_ACCEPTED;
}

gboolean apollon_proposal_get_edited(ApollonProposal *p)
{
    return p->edited;
}

const char *apollon_proposal_get_cover(ApollonProposal *p)
{
    if (!is_header(p))
        return p->item.cover;
    for (guint i = 0; i < p->members->len; i++)
        if (member(p, i)->item.cover != NULL)
            return member(p, i)->item.cover;
    return NULL;
}

gboolean apollon_proposal_get_complete(ApollonProposal *p)
{
    if (!is_header(p))
        return p->item.fields.artist != NULL && p->item.fields.title != NULL;
    for (guint i = 0; i < p->members->len; i++)
        if (apollon_proposal_get_complete(member(p, i)))
            return TRUE;
    return FALSE;
}

gboolean apollon_proposal_get_selected(ApollonProposal *p, gboolean *some)
{
    if (some != NULL)
        *some = FALSE;
    if (!is_header(p))
        return p->selected;
    guint on = 0, can = 0;
    for (guint i = 0; i < p->members->len; i++) {
        can += apollon_proposal_get_complete(member(p, i));
        on += member(p, i)->selected;
    }
    if (some != NULL)
        *some = on > 0 && on < can;
    return can > 0 && on == can;
}

guint apollon_proposal_get_n_files(ApollonProposal *p)
{
    return is_header(p) ? p->members->len : 1;
}

/* ---- grupy ------------------------------------------------------------------- */

static int kind_rank(proposal_row_kind kind)
{
    return kind == PROPOSAL_ROW_ALBUM ? 0 : kind == PROPOSAL_ROW_NO_ALBUM ? 1 : 2;
}

/* Grupa pliku z jego bieżących pól: album z wykonawcą albo jedna z dwóch zbiorczych. */
static proposal_row_kind group_of(ApollonProposal *p, char **key)
{
    const proposal_fields *f = &p->item.fields;
    if (!apollon_proposal_get_complete(p)) {
        *key = g_strdup("nierozpoznane");
        return PROPOSAL_ROW_UNRECOGNIZED;
    }
    if (f->album == NULL) {
        *key = g_strdup("bez albumu");
        return PROPOSAL_ROW_NO_ALBUM;
    }
    char *album = search_fold(f->album);
    char *artist = search_fold(f->album_artist != NULL ? f->album_artist : f->artist);
    *key = g_strdup_printf("%s\n%s", artist, album);
    g_free(artist);
    g_free(album);
    return PROPOSAL_ROW_ALBUM;
}

static gint by_group(gconstpointer a, gconstpointer b)
{
    const ApollonProposal *x = *(ApollonProposal *const *)a, *y = *(ApollonProposal *const *)b;
    if (x->kind != y->kind)
        return kind_rank(x->kind) - kind_rank(y->kind);
    return strcmp(x->key, y->key);
}

static gint by_track(gconstpointer a, gconstpointer b)
{
    const ApollonProposal *x = *(ApollonProposal *const *)a, *y = *(ApollonProposal *const *)b;
    if (x->item.fields.disc_no != y->item.fields.disc_no)
        return x->item.fields.disc_no - y->item.fields.disc_no;
    if (x->item.fields.track_no != y->item.fields.track_no)
        return x->item.fields.track_no - y->item.fields.track_no;
    return strcmp(x->item.path, y->item.path);
}

/* Układa listę od nowa; wymienia w niej tylko środek, który się zmienił. */
static void rebuild(ApollonProposals *m)
{
    GHashTable *old = m->headers;
    m->headers = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, g_object_unref);
    GPtrArray *headers = g_ptr_array_new();
    GHashTableIter it;
    gpointer value;
    g_hash_table_iter_init(&it, m->files);
    while (g_hash_table_iter_next(&it, NULL, &value)) {
        ApollonProposal *p = value;
        g_free(p->key);
        const proposal_row_kind kind = group_of(p, &p->key);
        ApollonProposal *h = g_hash_table_lookup(m->headers, p->key);
        if (h == NULL) {
            h = g_hash_table_lookup(old, p->key);
            if (h != NULL) {
                g_object_ref(h);
                g_ptr_array_set_size(h->members, 0);
            } else {
                h = g_object_new(APOLLON_TYPE_PROPOSAL, NULL);
                h->kind = kind;
                h->key = g_strdup(p->key);
                h->members = g_ptr_array_new_with_free_func(g_object_unref);
            }
            g_hash_table_insert(m->headers, h->key, h);
            g_ptr_array_add(headers, h);
        }
        g_ptr_array_add(h->members, g_object_ref(p));
    }
    g_ptr_array_sort(headers, by_group);
    GPtrArray *rows = g_ptr_array_new();
    for (guint i = 0; i < headers->len; i++) {
        ApollonProposal *h = g_ptr_array_index(headers, i);
        g_ptr_array_sort(h->members, by_track);
        g_ptr_array_add(rows, h);
        for (guint k = 0; k < h->members->len; k++)
            g_ptr_array_add(rows, member(h, k));
    }

    GListModel *list = G_LIST_MODEL(m->store);
    const guint before = g_list_model_get_n_items(list);
    guint head = 0, tail = 0;
    while (head < before && head < rows->len) {
        gpointer o = g_list_model_get_item(list, head);
        g_object_unref(o);
        if (o != g_ptr_array_index(rows, head))
            break;
        head++;
    }
    while (tail < before - head && tail < rows->len - head) {
        gpointer o = g_list_model_get_item(list, before - 1 - tail);
        g_object_unref(o);
        if (o != g_ptr_array_index(rows, rows->len - 1 - tail))
            break;
        tail++;
    }
    if (head + tail < before || head + tail < rows->len)
        g_list_store_splice(m->store, head, before - head - tail, rows->pdata + head,
                            rows->len - head - tail);
    for (guint i = 0; i < headers->len; i++)
        row_changed(g_ptr_array_index(headers, i));
    g_ptr_array_unref(rows);
    g_ptr_array_unref(headers);
    g_hash_table_unref(old);
}

/* ---- odczyt ------------------------------------------------------------------- */

typedef struct {
    int rc;
    proposal_read_item *items;
    size_t count;
    proposal_read_counts counts;
} read_result;

static void read_result_free(gpointer data)
{
    read_result *r = data;
    proposal_read_free(r->items, r->count);
    g_free(r);
}

static void read_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    (void)source;
    (void)cancel;
    read_result *r = g_new0(read_result, 1);
    sqlite3 *conn = NULL;
    r->rc = db_read_open(data, &conn);
    if (r->rc == DB_READ_OK)
        r->rc = proposal_read_all(conn, &r->items, &r->count, &r->counts);
    sqlite3_close(conn);
    g_task_return_pointer(task, r, read_result_free);
}

/* Przejmuje `it`. */
static void merge_item(ApollonProposals *m, GHashTable *files, proposal_read_item *it)
{
    ApollonProposal *p = g_hash_table_lookup(m->files, it->uri);
    const gboolean known = p != NULL && p->item.id == it->id;
    if (p != NULL)
        g_object_ref(p);
    else
        p = g_object_new(APOLLON_TYPE_PROPOSAL, NULL);
    const gboolean decided = known && p->item.decision != it->decision;
    const gboolean failed =
        it->write_state == PROPOSAL_WRITE_FAILED && (!known || p->item.write_id != it->write_id ||
                                                     p->item.write_state != PROPOSAL_WRITE_FAILED);
    if (known && p->edited) { /* poprawka jeszcze niewysłana */
        const proposal_fields mine = p->item.fields;
        p->item.fields = it->fields;
        it->fields = mine;
    }
    if (p->item.uri != NULL) { /* napis jest kluczem starej tablicy */
        g_free(it->uri);
        it->uri = g_steal_pointer(&p->item.uri);
    }
    item_clear(&p->item);
    p->item = *it;
    memset(it, 0, sizeof(*it));
    g_free(p->file_name);
    p->file_name = g_path_get_basename(p->item.path);
    if (!known)
        p->edited = FALSE;
    if (!known)
        p->selected = p->item.decision == PROPOSAL_ACCEPTED ||
                      (p->item.decision == PROPOSAL_UNDECIDED &&
                       p->item.confidence == PROPOSAL_HIGH && !failed);
    else if (decided && p->item.decision == PROPOSAL_ACCEPTED)
        p->selected = TRUE;
    else if (failed)
        p->selected = FALSE; /* pominięty: bez próbowania w kółko */
    /* Poza tym zostaje wybór użytkownika: wycofana zgoda nie może się sama zaznaczyć. */
    p->selected = p->selected && apollon_proposal_get_complete(p);
    g_hash_table_insert(files, p->item.uri, p);
}

static void save_settings(ApollonProposals *m)
{
    gui_settings_save_tagger(m->settings_path, m->ask, m->consent,
                             (int)MIN(m->dismissed, G_MAXINT));
}

static void set_dismissed(ApollonProposals *m, gint64 count)
{
    if (m->dismissed == count)
        return;
    m->dismissed = count;
    save_settings(m);
}

static void start_read(ApollonProposals *m);

static void read_done(GObject *source, GAsyncResult *res, gpointer user)
{
    (void)user;
    ApollonProposals *m = APOLLON_PROPOSALS(source);
    read_result *r = g_task_propagate_pointer(G_TASK(res), NULL);
    m->reading = FALSE;
    if (r != NULL && r->rc == DB_READ_OK) {
        m->counts = r->counts;
        /* Plików ubyło: „Nie teraz” liczy się od nowej, mniejszej liczby. */
        if (m->counts.untagged < m->dismissed)
            set_dismissed(m, m->counts.untagged);
        GHashTable *files = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, g_object_unref);
        for (size_t i = 0; i < r->count; i++)
            merge_item(m, files, &r->items[i]);
        g_hash_table_unref(m->files);
        m->files = files;
        rebuild(m);
        GHashTableIter it;
        gpointer p;
        g_hash_table_iter_init(&it, m->files);
        while (g_hash_table_iter_next(&it, NULL, &p))
            row_changed(p);
    }
    if (r != NULL)
        read_result_free(r);
    if (m->again) {
        m->again = FALSE;
        start_read(m);
    }
    changed(m);
}

static void start_read(ApollonProposals *m)
{
    m->reading = TRUE;
    GTask *task = g_task_new(m, NULL, read_done, NULL);
    g_task_set_task_data(task, g_strdup(m->db_path), g_free);
    g_task_run_in_thread(task, read_thread);
    g_object_unref(task);
}

void apollon_proposals_refresh(ApollonProposals *m)
{
    g_return_if_fail(APOLLON_IS_PROPOSALS(m));
    if (m->db_path == NULL)
        return;
    if (m->reading)
        m->again = TRUE;
    else
        start_read(m);
}

gboolean apollon_proposals_is_busy(ApollonProposals *m)
{
    return m->reading || m->applying > 0;
}

GListModel *apollon_proposals_get_store(ApollonProposals *m)
{
    return G_LIST_MODEL(m->store);
}

const proposal_read_counts *apollon_proposals_get_counts(ApollonProposals *m)
{
    return &m->counts;
}

/* ---- pasek i ustawienia -------------------------------------------------------- */

untagged_bar_state apollon_proposals_get_bar(ApollonProposals *m)
{
    if (!m->ask || !m->connected)
        return UNTAGGED_BAR_NONE;
    if (m->running)
        return UNTAGGED_BAR_RUNNING;
    if (m->show_result && m->reason != PROTOCOL_TAGGER_DONE)
        return UNTAGGED_BAR_FAILED;
    if (m->show_result)
        return UNTAGGED_BAR_READY;
    return m->counts.untagged > m->dismissed ? UNTAGGED_BAR_ASK : UNTAGGED_BAR_NONE;
}

void apollon_proposals_dismiss(ApollonProposals *m)
{
    g_return_if_fail(APOLLON_IS_PROPOSALS(m));
    m->show_result = FALSE;
    set_dismissed(m, m->counts.untagged);
    changed(m);
}

gboolean apollon_proposals_get_ask(ApollonProposals *m)
{
    return m->ask;
}

void apollon_proposals_set_ask(ApollonProposals *m, gboolean ask)
{
    g_return_if_fail(APOLLON_IS_PROPOSALS(m));
    if (m->ask == !!ask)
        return;
    m->ask = !!ask;
    save_settings(m);
    changed(m);
}

gboolean apollon_proposals_get_consent(ApollonProposals *m)
{
    return m->consent;
}

void apollon_proposals_give_consent(ApollonProposals *m)
{
    g_return_if_fail(APOLLON_IS_PROPOSALS(m));
    if (m->consent)
        return;
    m->consent = TRUE;
    save_settings(m);
}

/* ---- rozpoznawanie --------------------------------------------------------------- */

typedef struct {
    ApollonProposals *m;
    guint finished, written;
} call;

static call *call_new(ApollonProposals *m)
{
    call *c = g_new0(call, 1);
    c->m = g_object_ref(m);
    c->finished = m->finished;
    c->written = m->written;
    return c;
}

static void call_free(call *c)
{
    g_object_unref(c->m);
    g_free(c);
}

static void send_cmd(const gui_sender *s, protocol_command *cmd, gui_reply_fn done, gpointer user)
{
    if (s->send != NULL)
        s->send(s->user, cmd, done, user);
    else
        done(NULL, _("Brak połączenia z apollond"), user);
}

static void ignore_reply(const protocol_response *ok, const char *error, gpointer user)
{
    (void)ok;
    (void)error;
    (void)user;
}

static void on_status(const protocol_response *ok, const char *error, gpointer user)
{
    (void)error;
    call *c = user;
    if (ok != NULL && c->finished == c->m->finished && ok->tagger_running) {
        c->m->running = TRUE;
        c->m->done = ok->tagger_done;
        c->m->total = ok->tagger_total;
    }
    /* Koniec zapisu mógł wyprzedzić odpowiedź; po nim i tak idzie następne pytanie. */
    if (ok != NULL && c->written == c->m->written) {
        c->m->undo_files = ok->undo_files;
        c->m->undo_at = ok->undo_at;
    }
    if (ok != NULL)
        changed(c->m);
    call_free(c);
}

static void ask_status(ApollonProposals *m)
{
    protocol_command cmd = {.cmd = PROTOCOL_CMD_TAGGER_STATUS};
    send_cmd(&m->sender, &cmd, on_status, call_new(m));
}

static void on_settings(const protocol_response *ok, const char *error, gpointer user)
{
    (void)error;
    ApollonProposals *m = user;
    if (ok != NULL) {
        m->write_files = ok->settings.tagger_write_files;
        changed(m);
    }
    g_object_unref(m);
}

void apollon_proposals_set_connected(ApollonProposals *m, gboolean connected)
{
    g_return_if_fail(APOLLON_IS_PROPOSALS(m));
    m->connected = !!connected;
    m->running = m->writing = m->undoing = FALSE;
    if (!connected)
        m->undo_files = 0;
    if (connected) {
        ask_status(m);
        protocol_command cmd = {.cmd = PROTOCOL_CMD_SETTINGS_GET};
        send_cmd(&m->sender, &cmd, on_settings, g_object_ref(m));
        apollon_proposals_refresh(m);
    }
    changed(m);
}

void apollon_proposals_event(ApollonProposals *m, const protocol_event *ev)
{
    g_return_if_fail(APOLLON_IS_PROPOSALS(m));
    switch (ev->type) {
    case PROTOCOL_EVENT_TAGGER_PROGRESS:
        m->running = TRUE;
        m->show_result = FALSE;
        m->done = ev->tagger_done;
        m->total = ev->tagger_total;
        changed(m);
        break;
    case PROTOCOL_EVENT_TAGGER_FINISHED:
        m->finished++;
        m->running = FALSE;
        m->reason = ev->tagger_reason;
        m->show_result = ev->tagger_reason != PROTOCOL_TAGGER_CANCELLED;
        apollon_proposals_refresh(m);
        changed(m);
        break;
    case PROTOCOL_EVENT_TAGGER_WRITE_PROGRESS:
        m->writing = TRUE;
        m->write_done = ev->tagger_done;
        m->write_total = ev->tagger_total;
        changed(m);
        break;
    case PROTOCOL_EVENT_TAGGER_WRITE_FINISHED: {
        m->written++;
        m->writing = FALSE;
        if (ev->write_undo)
            m->undoing = FALSE;
        ask_status(m);
        apollon_proposals_refresh(m);
        changed(m);
        char *text = ui_text_write_result(ev);
        g_signal_emit(m, signals[MESSAGE], 0, text);
        g_free(text);
        break;
    }
    case PROTOCOL_EVENT_SETTINGS_CHANGED:
        m->write_files = ev->settings.tagger_write_files;
        changed(m);
        break;
    case PROTOCOL_EVENT_UNTAGGED_FOUND:
    case PROTOCOL_EVENT_PROPOSALS_CHANGED:
    case PROTOCOL_EVENT_LIBRARY_SCAN_FINISHED:
        apollon_proposals_refresh(m);
        break;
    default:
        break;
    }
}

gboolean apollon_proposals_get_running(ApollonProposals *m, gint64 *done, gint64 *total)
{
    if (done != NULL)
        *done = m->done;
    if (total != NULL)
        *total = m->total;
    return m->running;
}

gboolean apollon_proposals_get_writing(ApollonProposals *m, gint64 *done, gint64 *total)
{
    if (done != NULL)
        *done = m->write_done;
    if (total != NULL)
        *total = m->write_total;
    return m->writing;
}

gboolean apollon_proposals_get_undoing(ApollonProposals *m)
{
    return m->undoing;
}

gboolean apollon_proposals_get_write_files(ApollonProposals *m)
{
    return m->write_files;
}

gint64 apollon_proposals_get_undo(ApollonProposals *m, gint64 *at)
{
    if (at != NULL)
        *at = m->undo_at;
    return m->undo_files;
}

static void on_undo(const protocol_response *ok, const char *error, gpointer user)
{
    ApollonProposals *m = user;
    if (ok == NULL || ok->tagger_total == 0)
        m->undoing = FALSE; /* końca nie będzie */
    if (ok == NULL)
        g_signal_emit(m, signals[MESSAGE], 0, error);
    else if (ok->tagger_total == 0)
        g_signal_emit(m, signals[MESSAGE], 0, _("Nie ma czego cofnąć"));
    ask_status(m);
    g_object_unref(m);
}

void apollon_proposals_undo(ApollonProposals *m)
{
    g_return_if_fail(APOLLON_IS_PROPOSALS(m));
    m->undoing = TRUE; /* przed odpowiedzią: zdarzenia mogą ją wyprzedzić */
    protocol_command cmd = {.cmd = PROTOCOL_CMD_TAGGER_UNDO};
    send_cmd(&m->sender, &cmd, on_undo, g_object_ref(m));
}

protocol_tagger_reason apollon_proposals_get_reason(ApollonProposals *m)
{
    return m->reason;
}

static void on_identify(const protocol_response *ok, const char *error, gpointer user)
{
    call *c = user;
    ApollonProposals *m = c->m;
    if (ok == NULL) {
        g_signal_emit(m, signals[MESSAGE], 0, error);
    } else if (ok->tagger_total == 0) {
        g_signal_emit(m, signals[MESSAGE], 0, _("Nie ma plików do rozpoznania"));
        apollon_proposals_refresh(m);
    } else if (c->finished == m->finished && !m->running) {
        m->running = TRUE;
        m->show_result = FALSE;
        m->done = 0;
        m->total = ok->tagger_total;
        changed(m);
    }
    call_free(c);
}

void apollon_proposals_identify(ApollonProposals *m, char *const *uris, gboolean offline)
{
    g_return_if_fail(APOLLON_IS_PROPOSALS(m));
    protocol_command cmd = {.cmd = PROTOCOL_CMD_TAGGER_IDENTIFY, .offline = !!offline};
    if (uris != NULL) {
        const size_t count = g_strv_length((char **)uris);
        if (count == 0)
            return;
        cmd.uris = (char **)uris;
        /* Bardzo długa lista: reszta zostaje nierozpoznana do następnej próby. */
        cmd.uri_count = protocol_uri_batch(uris, count, GUI_SEND_URI_BUDGET);
    }
    send_cmd(&m->sender, &cmd, on_identify, call_new(m));
}

void apollon_proposals_cancel(ApollonProposals *m)
{
    g_return_if_fail(APOLLON_IS_PROPOSALS(m));
    protocol_command cmd = {.cmd = PROTOCOL_CMD_TAGGER_CANCEL};
    send_cmd(&m->sender, &cmd, ignore_reply, NULL);
}

void apollon_proposals_ask_keys(ApollonProposals *m, gui_reply_fn done, gpointer user)
{
    g_return_if_fail(APOLLON_IS_PROPOSALS(m));
    protocol_command cmd = {.cmd = PROTOCOL_CMD_TAGGER_STATUS};
    send_cmd(&m->sender, &cmd, done, user);
}

char **apollon_proposals_get_unrecognized_uris(ApollonProposals *m)
{
    g_return_val_if_fail(APOLLON_IS_PROPOSALS(m), NULL);
    GPtrArray *out = g_ptr_array_new();
    GHashTableIter it;
    gpointer value;
    g_hash_table_iter_init(&it, m->files);
    while (g_hash_table_iter_next(&it, NULL, &value)) {
        const ApollonProposal *p = value;
        if (p->item.source == PROPOSAL_SOURCE_NONE && !p->edited &&
            p->item.decision == PROPOSAL_UNDECIDED)
            g_ptr_array_add(out, g_strdup(p->item.uri));
    }
    g_ptr_array_add(out, NULL);
    return (char **)g_ptr_array_free(out, FALSE);
}

/* ---- zaznaczanie i poprawki ---------------------------------------------------------- */

void apollon_proposals_select(ApollonProposals *m, ApollonProposal *p, gboolean selected)
{
    g_return_if_fail(APOLLON_IS_PROPOSALS(m) && APOLLON_IS_PROPOSAL(p));
    const guint n = is_header(p) ? p->members->len : 1;
    for (guint i = 0; i < n; i++) {
        ApollonProposal *f = is_header(p) ? member(p, i) : p;
        f->selected = selected && apollon_proposal_get_complete(f);
        row_changed(f);
    }
    ApollonProposal *header = is_header(p) ? p : g_hash_table_lookup(m->headers, p->key);
    if (header != NULL)
        row_changed(header);
    changed(m);
}

/* Bez spacji na końcach; puste = brak. */
static void set_text(char **field, const char *text)
{
    char *clean = text != NULL ? g_strstrip(g_strdup(text)) : NULL;
    if (clean != NULL && clean[0] == '\0')
        g_clear_pointer(&clean, g_free);
    g_free(*field);
    *field = clean;
}

static gboolean same_fields(const proposal_fields *a, const proposal_fields *b)
{
    return g_strcmp0(a->artist, b->artist) == 0 && g_strcmp0(a->title, b->title) == 0 &&
           g_strcmp0(a->album, b->album) == 0 && g_strcmp0(a->album_artist, b->album_artist) == 0 &&
           a->track_no == b->track_no && a->track_total == b->track_total &&
           a->disc_no == b->disc_no && a->disc_total == b->disc_total && a->year == b->year;
}

void apollon_proposals_edit(ApollonProposals *m, ApollonProposal *p, const proposal_fields *f)
{
    g_return_if_fail(APOLLON_IS_PROPOSALS(m) && APOLLON_IS_PROPOSAL(p) && f != NULL);
    const gboolean group = is_header(p);
    GPtrArray *files = g_ptr_array_new_with_free_func(g_object_unref);
    for (guint i = 0; i < (group ? p->members->len : 1); i++)
        g_ptr_array_add(files, g_object_ref(group ? member(p, i) : p));
    proposal_fields want;
    proposal_fields_copy(&want, f);
    for (guint i = 0; i < files->len; i++) {
        ApollonProposal *file = g_ptr_array_index(files, i);
        proposal_fields old, *now = &file->item.fields;
        proposal_fields_copy(&old, now);
        set_text(&now->album, want.album);
        set_text(&now->album_artist, want.album_artist);
        now->year = want.year;
        if (!group) {
            set_text(&now->artist, want.artist);
            set_text(&now->title, want.title);
            now->track_no = want.track_no;
            now->track_total = want.track_total;
            now->disc_no = want.disc_no;
            now->disc_total = want.disc_total;
        }
        if (!same_fields(&old, now)) {
            file->edited = TRUE;
            if (!group) /* sprawdzony ręcznie */
                file->selected = apollon_proposal_get_complete(file);
        }
        file->selected = file->selected && apollon_proposal_get_complete(file);
        proposal_fields_clear(&old);
        row_changed(file);
    }
    proposal_fields_clear(&want);
    g_ptr_array_unref(files);
    rebuild(m);
    changed(m);
}

/* ---- decyzje ---------------------------------------------------------------------------- */

typedef enum { CHANGE_NONE, CHANGE_ACCEPT, CHANGE_REVOKE, CHANGE_DRAFT } change_kind;

static change_kind change_of(const ApollonProposal *p)
{
    const gboolean accepted = p->item.decision == PROPOSAL_ACCEPTED;
    /* Zgoda sprzed zapisu do plików (bez zlecenia) czeka na „Zastosuj zaznaczone”. */
    const gboolean ordered = accepted && p->item.write_state == PROPOSAL_WRITE_WAITING;
    if (p->selected)
        return !ordered || p->edited ? CHANGE_ACCEPT : CHANGE_NONE;
    return accepted ? CHANGE_REVOKE : p->edited ? CHANGE_DRAFT : CHANGE_NONE;
}

static guint count_changes(ApollonProposals *m, gboolean writes)
{
    guint n = 0;
    GHashTableIter it;
    gpointer value;
    g_hash_table_iter_init(&it, m->files);
    while (g_hash_table_iter_next(&it, NULL, &value)) {
        const change_kind kind = change_of(value);
        n += writes ? kind == CHANGE_ACCEPT : kind != CHANGE_NONE;
    }
    return n;
}

guint apollon_proposals_get_n_changes(ApollonProposals *m)
{
    return count_changes(m, FALSE);
}

guint apollon_proposals_get_n_writes(ApollonProposals *m)
{
    return count_changes(m, TRUE);
}

typedef struct {
    ApollonProposals *m;
    GPtrArray *files[3]; /* CHANGE_ACCEPT, _REVOKE, _DRAFT */
    guint kind, at, sent;
    gint64 count[3], skipped;
    gint64 batch; /* wspólny dla części: razem się cofają */
    proposals_applied_fn done;
    gpointer user;
} apply;

static void apply_next(apply *a);

static void apply_finish(apply *a, const char *error)
{
    a->m->applying--;
    apollon_proposals_refresh(a->m);
    ask_status(a->m);
    if (a->done != NULL)
        a->done(a->count[0], a->count[1], a->skipped, error, a->user);
    changed(a->m);
    for (guint i = 0; i < 3; i++)
        g_ptr_array_unref(a->files[i]);
    g_object_unref(a->m);
    g_free(a);
}

static void on_decided(const protocol_response *ok, const char *error, gpointer user)
{
    apply *a = user;
    if (ok == NULL) {
        apply_finish(a, error);
        return;
    }
    for (guint i = 0; i < a->sent; i++) {
        ApollonProposal *p = g_ptr_array_index(a->files[a->kind], a->at + i);
        p->edited = FALSE; /* poprawki są już w bazie */
    }
    a->count[a->kind] += ok->decided;
    a->skipped += ok->decide_skipped;
    a->at += a->sent;
    apply_next(a);
}

static void apply_next(apply *a)
{
    while (a->kind < 3 && a->at >= a->files[a->kind]->len) {
        a->kind++;
        a->at = 0;
    }
    if (a->kind == 3) {
        apply_finish(a, NULL);
        return;
    }
    a->sent = MIN(a->files[a->kind]->len - a->at, PROTOCOL_DECIDE_MAX);
    protocol_tag_decision *d = g_new0(protocol_tag_decision, a->sent);
    for (guint i = 0; i < a->sent; i++) {
        const ApollonProposal *p = g_ptr_array_index(a->files[a->kind], a->at + i);
        const proposal_fields *f = &p->item.fields;
        d[i] = (protocol_tag_decision){
            .uri = p->item.uri,
            .decision = a->kind == 0 ? PROTOCOL_DECISION_ACCEPT : PROTOCOL_DECISION_NONE,
            .has_tags = p->edited,
            .artist = f->artist,
            .title = f->title,
            .album = f->album,
            .album_artist = f->album_artist,
            .track_no = f->track_no,
            .track_total = f->track_total,
            .disc_no = f->disc_no,
            .disc_total = f->disc_total,
            .year = f->year,
        };
    }
    protocol_command cmd = {.cmd = PROTOCOL_CMD_TAGGER_DECIDE,
                            .decisions = d,
                            .decision_count = a->sent,
                            .batch = a->batch};
    send_cmd(&a->m->slow, &cmd, on_decided, a);
    g_free(d);
}

void apollon_proposals_apply(ApollonProposals *m, proposals_applied_fn done, gpointer user)
{
    g_return_if_fail(APOLLON_IS_PROPOSALS(m));
    apply *a = g_new0(apply, 1);
    a->m = g_object_ref(m);
    a->batch = g_get_real_time();
    a->done = done;
    a->user = user;
    for (guint i = 0; i < 3; i++)
        a->files[i] = g_ptr_array_new_with_free_func(g_object_unref);
    GHashTableIter it;
    gpointer value;
    g_hash_table_iter_init(&it, m->files);
    while (g_hash_table_iter_next(&it, NULL, &value)) {
        const change_kind kind = change_of(value);
        if (kind != CHANGE_NONE)
            g_ptr_array_add(a->files[kind - CHANGE_ACCEPT], g_object_ref(value));
    }
    m->applying++;
    changed(m);
    apply_next(a);
}

/* ---- obiekt --------------------------------------------------------------------------------- */

static void proposals_finalize(GObject *object)
{
    ApollonProposals *m = APOLLON_PROPOSALS(object);
    g_object_unref(m->store);
    g_hash_table_unref(m->headers);
    g_hash_table_unref(m->files);
    g_free(m->db_path);
    g_free(m->settings_path);
    G_OBJECT_CLASS(apollon_proposals_parent_class)->finalize(object);
}

static void apollon_proposals_class_init(ApollonProposalsClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = proposals_finalize;
    signals[CHANGED] = g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                    NULL, NULL, G_TYPE_NONE, 0);
    signals[MESSAGE] = g_signal_new("message", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                    NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
}

static void apollon_proposals_init(ApollonProposals *m)
{
    m->store = g_list_store_new(APOLLON_TYPE_PROPOSAL);
    m->write_files = TRUE; /* domyślnie, dopóki demon nie odpowie */
    m->files = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, g_object_unref);
    m->headers = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, g_object_unref);
}

ApollonProposals *apollon_proposals_new(const char *db_path, const char *settings_path,
                                        const gui_sender *sender, const gui_sender *slow)
{
    ApollonProposals *m = g_object_new(APOLLON_TYPE_PROPOSALS, NULL);
    m->db_path = g_strdup(db_path);
    m->settings_path = g_strdup(settings_path);
    if (sender != NULL)
        m->sender = *sender;
    if (slow != NULL)
        m->slow = *slow;
    gui_settings s;
    gui_settings_load(settings_path, &s);
    m->ask = !s.tagger_ask_off;
    m->consent = s.tagger_consent;
    m->dismissed = s.tagger_dismissed;
    gui_settings_clear(&s);
    return m;
}
