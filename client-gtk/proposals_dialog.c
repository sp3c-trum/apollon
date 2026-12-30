#include "proposals_dialog.h"

#include <glib/gi18n.h>

#include "cover_image.h"
#include "empty_state.h"
#include "identify_flow.h"
#include "ui_text.h"

struct _ApollonProposalsDialog {
    AdwDialog parent;
    AdwToastOverlay *toasts;
    AdwNavigationView *nav;
    AdwNavigationPage *edit_page;
    GtkStack *stack;
    ApollonEmptyState *empty;
    GtkListView *list;
    GtkBox *progress_box;
    GtkLabel *progress_label, *privacy_label, *write_label;
    GtkProgressBar *progress_bar;
    GtkButton *identify_button, *cancel_button, *apply_button, *save_button;
    AdwPreferencesGroup *track_group, *number_group;
    AdwEntryRow *title_row, *artist_row, *album_row, *album_artist_row;
    AdwSpinRow *year_row, *track_no_row, *track_total_row, *disc_no_row, *disc_total_row;

    ApollonProposals *model;
    cover_cache *covers;
    ApollonProposal *edited; /* strona poprawek */
    char *last_toast;
};

G_DEFINE_FINAL_TYPE(ApollonProposalsDialog, apollon_proposals_dialog, ADW_TYPE_DIALOG)

/* ---- wiersz ---------------------------------------------------------------------- */

#define APOLLON_TYPE_PROPOSAL_ROW (apollon_proposal_row_get_type())
G_DECLARE_FINAL_TYPE(ApollonProposalRow, apollon_proposal_row, APOLLON, PROPOSAL_ROW, GtkBox)

struct _ApollonProposalRow {
    GtkBox parent;
    ApollonProposalsDialog *dialog; /* właściciel listy, żyje dłużej */
    GtkCheckButton *check;
    GtkWidget *cover;
    GtkInscription *file;            /* nazwa pliku; nagłówek: schowana */
    GtkInscription *title, *details; /* propozycja; nagłówek: album i wykonawca */
    GtkWidget *facts;
    GtkLabel *confidence;
    GtkInscription *source;
    GtkButton *edit, *retry;
    ApollonProposal *item;
    guint cover_request;
    gboolean updating;
};

G_DEFINE_FINAL_TYPE(ApollonProposalRow, apollon_proposal_row, GTK_TYPE_BOX)

static const char *const confidence_classes[] = {"unknown", "low", "medium", "high"};

static void set_state_class(GtkWidget *w, const char *name, gboolean on)
{
    if (on)
        gtk_widget_add_css_class(w, name);
    else
        gtk_widget_remove_css_class(w, name);
}

static void on_cover(GdkTexture *texture, gpointer user)
{
    ApollonProposalRow *row = user;
    row->cover_request = 0;
    apollon_cover_image_set_texture(APOLLON_COVER_IMAGE(row->cover), texture);
}

static void drop_cover(ApollonProposalRow *row)
{
    if (row->cover_request != 0)
        cover_cache_cancel(row->dialog->covers, row->cover_request);
    row->cover_request = 0;
    apollon_cover_image_set_texture(APOLLON_COVER_IMAGE(row->cover), NULL);
}

static void load_cover(ApollonProposalRow *row)
{
    drop_cover(row);
    const char *hash = apollon_proposal_get_cover(row->item);
    if (hash == NULL || row->dialog->covers == NULL)
        return;
    const int size = cover_cache_size_for_scale(gtk_widget_get_scale_factor(GTK_WIDGET(row)));
    GdkTexture *t = cover_cache_lookup(row->dialog->covers, hash, size);
    if (t != NULL)
        apollon_cover_image_set_texture(APOLLON_COVER_IMAGE(row->cover), t);
    else
        row->cover_request = cover_cache_request(row->dialog->covers, hash, size, on_cover, row);
    g_clear_object(&t);
}

static void update_header(ApollonProposalRow *row)
{
    ApollonProposal *p = row->item;
    const proposal_fields *f = apollon_proposal_get_fields(p);
    const proposal_row_kind kind = apollon_proposal_get_kind(p);
    char *count = ui_text_files(apollon_proposal_get_n_files(p));
    char *details = NULL;
    const char *title = NULL;
    if (kind == PROPOSAL_ROW_ALBUM) {
        const char *artist = f->album_artist != NULL ? f->album_artist : f->artist;
        title = f->album;
        details = f->year > 0 ? g_strdup_printf("%s · %d · %s", artist, f->year, count)
                              : g_strdup_printf("%s · %s", artist, count);
    } else {
        title = kind == PROPOSAL_ROW_NO_ALBUM ? _("Bez albumu") : _("Nie rozpoznano");
        details = g_strdup(count);
    }
    gtk_inscription_set_text(row->title, title);
    gtk_inscription_set_text(row->details, details);
    char *label = g_strdup_printf(_("Zaznacz całą grupę: %s"), title);
    gtk_accessible_update_property(GTK_ACCESSIBLE(row->check), GTK_ACCESSIBLE_PROPERTY_LABEL, label,
                                   -1);
    g_free(label);
    label = g_strdup_printf(_("Edytuj wspólne pola: %s"), title);
    gtk_accessible_update_property(GTK_ACCESSIBLE(row->edit), GTK_ACCESSIBLE_PROPERTY_LABEL, label,
                                   -1);
    g_free(label);
    g_free(details);
    g_free(count);
}

static void update_file(ApollonProposalRow *row)
{
    ApollonProposal *p = row->item;
    const proposal_fields *f = apollon_proposal_get_fields(p);
    const char *name = apollon_proposal_get_file_name(p);
    const int confidence = apollon_proposal_get_confidence(p);
    const gboolean complete = apollon_proposal_get_complete(p);
    gtk_inscription_set_text(row->file, name);
    gtk_widget_set_tooltip_text(GTK_WIDGET(row->file), name);
    char *title = f->title != NULL && f->track_no > 0
                      ? g_strdup_printf("%d. %s", f->track_no, f->title)
                      : g_strdup(f->title != NULL ? f->title : _("Brak propozycji"));
    gtk_inscription_set_text(row->title, title);
    gtk_inscription_set_text(row->details, f->artist);
    g_free(title);
    for (guint i = 0; i < G_N_ELEMENTS(confidence_classes); i++)
        set_state_class(GTK_WIDGET(row->confidence), confidence_classes[i],
                        (int)i == confidence && complete);
    gtk_label_set_text(row->confidence, complete ? ui_text_confidence(confidence) : "");
    char *source =
        ui_text_proposal_source(apollon_proposal_get_source(p), apollon_proposal_get_edited(p),
                                apollon_proposal_get_accepted(p));
    int reason = 0;
    const int write = apollon_proposal_get_write(p, &reason);
    if (write != PROPOSAL_WRITE_NONE && !apollon_proposal_get_edited(p)) {
        g_free(source);
        source = ui_text_write_state(write, (protocol_write_reason)reason);
    }
    gtk_inscription_set_text(row->source, source);
    gtk_inscription_set_min_lines(row->source, write == PROPOSAL_WRITE_FAILED ? 2 : 1);
    gtk_widget_set_tooltip_text(GTK_WIDGET(row->source), source);
    g_free(source);
    char *label = g_strdup_printf(_("Zaznacz: %s"), name);
    gtk_accessible_update_property(GTK_ACCESSIBLE(row->check), GTK_ACCESSIBLE_PROPERTY_LABEL, label,
                                   -1);
    g_free(label);
    label = g_strdup_printf(_("Edytuj: %s"), name);
    gtk_accessible_update_property(GTK_ACCESSIBLE(row->edit), GTK_ACCESSIBLE_PROPERTY_LABEL, label,
                                   -1);
    g_free(label);
}

static void row_update(ApollonProposalRow *row)
{
    const proposal_row_kind kind = apollon_proposal_get_kind(row->item);
    const gboolean file = kind == PROPOSAL_ROW_FILE;
    set_state_class(GTK_WIDGET(row), "header", !file);
    gtk_widget_set_visible(GTK_WIDGET(row->file), file);
    gtk_widget_set_visible(row->facts, file);
    gtk_widget_set_visible(row->cover, kind == PROPOSAL_ROW_ALBUM);
    gtk_widget_set_visible(GTK_WIDGET(row->retry), kind == PROPOSAL_ROW_UNRECOGNIZED);
    gtk_widget_set_visible(GTK_WIDGET(row->edit), file || kind == PROPOSAL_ROW_ALBUM);
    gtk_widget_set_visible(GTK_WIDGET(row->check), kind != PROPOSAL_ROW_UNRECOGNIZED);
    gtk_widget_set_sensitive(GTK_WIDGET(row->check), apollon_proposal_get_complete(row->item));
    gtk_widget_set_sensitive(GTK_WIDGET(row->retry),
                             !apollon_proposals_get_running(row->dialog->model, NULL, NULL));
    row->updating = TRUE;
    gboolean some = FALSE;
    gtk_check_button_set_active(row->check, apollon_proposal_get_selected(row->item, &some));
    gtk_check_button_set_inconsistent(row->check, some);
    row->updating = FALSE;
    if (file)
        update_file(row);
    else
        update_header(row);
    if (kind == PROPOSAL_ROW_ALBUM)
        load_cover(row);
}

static void on_check(ApollonProposalRow *row)
{
    if (row->updating || row->item == NULL)
        return;
    apollon_proposals_select(row->dialog->model, row->item,
                             gtk_check_button_get_active(row->check));
}

static void on_edit(ApollonProposalRow *row)
{
    if (row->item != NULL)
        apollon_proposals_dialog_edit(row->dialog, row->item);
}

static void on_retry(ApollonProposalRow *row)
{
    char **uris = apollon_proposals_get_unrecognized_uris(row->dialog->model);
    apollon_identify_start(GTK_WIDGET(row->dialog), row->dialog->model, uris);
    g_strfreev(uris);
}

static void apollon_proposal_row_class_init(ApollonProposalRowClass *klass)
{
    gtk_widget_class_set_css_name(GTK_WIDGET_CLASS(klass), "proposalrow");
}

static GtkInscription *inscription(GtkWidget *box, const char *style)
{
    GtkWidget *w = gtk_inscription_new(NULL);
    gtk_inscription_set_text_overflow(GTK_INSCRIPTION(w), GTK_INSCRIPTION_OVERFLOW_ELLIPSIZE_END);
    gtk_widget_set_hexpand(w, TRUE);
    gtk_widget_add_css_class(w, style);
    gtk_box_append(GTK_BOX(box), w);
    return GTK_INSCRIPTION(w);
}

static void apollon_proposal_row_init(ApollonProposalRow *row)
{
    GtkWidget *box = GTK_WIDGET(row);
    row->check = GTK_CHECK_BUTTON(gtk_check_button_new());
    gtk_widget_set_valign(GTK_WIDGET(row->check), GTK_ALIGN_CENTER);
    g_signal_connect_swapped(row->check, "toggled", G_CALLBACK(on_check), row);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(row->check));

    row->cover = apollon_cover_image_new("folder-music-symbolic");
    gtk_widget_add_css_class(row->cover, "proposal-cover");
    gtk_widget_set_hexpand(row->cover, FALSE); /* wprost: jego dzieci się rozciągają */
    gtk_widget_set_valign(row->cover, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(box), row->cover);

    row->file = inscription(box, "proposal-file");
    GtkWidget *text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(text, TRUE);
    gtk_widget_set_valign(text, GTK_ALIGN_CENTER);
    row->title = inscription(text, "proposal-title");
    row->details = inscription(text, "secondary");
    gtk_box_append(GTK_BOX(box), text);

    row->facts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(row->facts, "proposal-facts");
    gtk_widget_set_valign(row->facts, GTK_ALIGN_CENTER);
    row->confidence = GTK_LABEL(gtk_label_new(NULL));
    gtk_label_set_xalign(row->confidence, 0);
    gtk_widget_add_css_class(GTK_WIDGET(row->confidence), "confidence");
    gtk_box_append(GTK_BOX(row->facts), GTK_WIDGET(row->confidence));
    /* Powód pominięcia bywa długi, a szerokość kolumny ma zostać ta sama w każdym wierszu. */
    row->source = inscription(row->facts, "secondary");
    gtk_widget_set_hexpand(row->facts, FALSE);
    gtk_box_append(GTK_BOX(box), row->facts);

    row->retry = GTK_BUTTON(gtk_button_new_with_label(_("Spróbuj ponownie")));
    gtk_widget_add_css_class(GTK_WIDGET(row->retry), "pill");
    gtk_widget_add_css_class(GTK_WIDGET(row->retry), "secondary");
    gtk_widget_set_valign(GTK_WIDGET(row->retry), GTK_ALIGN_CENTER);
    g_signal_connect_swapped(row->retry, "clicked", G_CALLBACK(on_retry), row);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(row->retry));

    row->edit = GTK_BUTTON(gtk_button_new_from_icon_name("document-edit-symbolic"));
    gtk_widget_add_css_class(GTK_WIDGET(row->edit), "flat");
    gtk_widget_set_tooltip_text(GTK_WIDGET(row->edit), _("Edytuj"));
    gtk_widget_set_valign(GTK_WIDGET(row->edit), GTK_ALIGN_CENTER);
    g_signal_connect_swapped(row->edit, "clicked", G_CALLBACK(on_edit), row);
    gtk_box_append(GTK_BOX(box), GTK_WIDGET(row->edit));
}

static void row_setup(GtkSignalListItemFactory *f, GtkListItem *li, gpointer user)
{
    (void)f;
    ApollonProposalRow *row = g_object_new(APOLLON_TYPE_PROPOSAL_ROW, NULL);
    row->dialog = user;
    gtk_list_item_set_child(li, GTK_WIDGET(row));
}

static void row_bind(GtkSignalListItemFactory *f, GtkListItem *li, gpointer user)
{
    (void)f;
    (void)user;
    ApollonProposalRow *row = APOLLON_PROPOSAL_ROW(gtk_list_item_get_child(li));
    row->item = gtk_list_item_get_item(li);
    g_signal_connect_swapped(row->item, "changed", G_CALLBACK(row_update), row);
    row_update(row);
    const char *name = apollon_proposal_get_file_name(row->item);
    const proposal_fields *fields = apollon_proposal_get_fields(row->item);
    gtk_list_item_set_accessible_label(li, name != NULL            ? name
                                           : fields->album != NULL ? fields->album
                                                                   : "");
}

static void row_unbind(GtkSignalListItemFactory *f, GtkListItem *li, gpointer user)
{
    (void)f;
    (void)user;
    ApollonProposalRow *row = APOLLON_PROPOSAL_ROW(gtk_list_item_get_child(li));
    g_signal_handlers_disconnect_by_data(row->item, row);
    drop_cover(row);
    row->item = NULL;
}

/* Enter albo dwuklik na wierszu przełącza zaznaczenie. */
static void on_row_activate(ApollonProposalsDialog *d, guint position)
{
    ApollonProposal *p = g_list_model_get_item(apollon_proposals_get_store(d->model), position);
    if (p != NULL && apollon_proposal_get_complete(p))
        apollon_proposals_select(d->model, p, !apollon_proposal_get_selected(p, NULL));
    g_clear_object(&p);
}

/* ---- strona listy ----------------------------------------------------------------- */

static void update(ApollonProposalsDialog *d)
{
    const proposal_read_counts *n = apollon_proposals_get_counts(d->model);
    gint64 done = 0, total = 0;
    const gboolean running = apollon_proposals_get_running(d->model, &done, &total);
    const gboolean writing = !running && apollon_proposals_get_writing(d->model, &done, &total);
    const gboolean undoing = writing && apollon_proposals_get_undoing(d->model);
    gtk_widget_set_visible(GTK_WIDGET(d->progress_box), running || writing);
    gtk_widget_set_visible(GTK_WIDGET(d->cancel_button), !undoing);
    if (running || writing) {
        char *text = writing ? ui_text_write_progress(done, total, undoing)
                             : ui_text_tagger_progress(done, total);
        gtk_label_set_text(d->progress_label, text);
        g_free(text);
        gtk_progress_bar_set_fraction(d->progress_bar,
                                      total > 0 ? CLAMP((double)done / (double)total, 0, 1) : 0);
    }
    gtk_widget_set_visible(GTK_WIDGET(d->identify_button), n->untagged > 0 && !running);
    char *label = ui_text_identify_files(n->untagged);
    gtk_button_set_label(d->identify_button, label);
    g_free(label);
    const guint rows = g_list_model_get_n_items(apollon_proposals_get_store(d->model));
    gtk_stack_set_visible_child_name(d->stack, rows > 0 ? "list" : "empty");
    if (rows == 0 && n->untagged > 0) {
        char *title = ui_text_untagged_found(n->untagged);
        apollon_empty_state_set_title(d->empty, title);
        apollon_empty_state_set_description(
            d->empty, _("Po rozpoznaniu zobaczysz tu propozycje wykonawcy, albumu i tytułu."));
        g_free(title);
    } else if (rows == 0) {
        apollon_empty_state_set_title(d->empty, _("Nie ma plików bez tagów"));
        apollon_empty_state_set_description(d->empty,
                                            _("Każdy plik w bibliotece ma tytuł albo wykonawcę."));
    }
    gtk_widget_set_sensitive(GTK_WIDGET(d->apply_button),
                             apollon_proposals_get_n_changes(d->model) > 0 &&
                                 !apollon_proposals_is_busy(d->model));
    const guint writes = apollon_proposals_get_n_writes(d->model);
    gtk_widget_set_visible(GTK_WIDGET(d->write_label), writes > 0);
    char *plan = ui_text_write_plan(writes, apollon_proposals_get_write_files(d->model));
    gtk_label_set_text(d->write_label, plan);
    g_free(plan);
    /* Wynik widać tutaj, więc pasek w głównym oknie nie musi o nim mówić. */
    const untagged_bar_state bar = apollon_proposals_get_bar(d->model);
    if (bar == UNTAGGED_BAR_READY || bar == UNTAGGED_BAR_FAILED) {
        if (bar == UNTAGGED_BAR_FAILED)
            apollon_proposals_dialog_toast(
                d, ui_text_tagger_reason(apollon_proposals_get_reason(d->model)));
        apollon_proposals_dismiss(d->model);
    }
}

static void on_identify(ApollonProposalsDialog *d)
{
    apollon_identify_start(GTK_WIDGET(d), d->model, NULL);
}

static void on_cancel(ApollonProposalsDialog *d)
{
    apollon_proposals_cancel(d->model);
}

static void on_message(ApollonProposalsDialog *d, const char *text)
{
    apollon_proposals_dialog_toast(d, text);
}

static void on_applied(gint64 accepted, gint64 revoked, gint64 skipped, const char *error,
                       gpointer user)
{
    GWeakRef *ref = user;
    ApollonProposalsDialog *d = g_weak_ref_get(ref);
    if (d != NULL) {
        char *text =
            error != NULL ? g_strdup(error) : ui_text_proposals_applied(accepted, revoked, skipped);
        if (text != NULL) /* NULL: resztę powie koniec zapisu */
            apollon_proposals_dialog_toast(d, text);
        g_free(text);
        g_object_unref(d);
    }
    g_weak_ref_clear(ref);
    g_free(ref);
}

static void on_apply(ApollonProposalsDialog *d)
{
    GWeakRef *ref = g_new0(GWeakRef, 1);
    g_weak_ref_init(ref, d);
    apollon_proposals_apply(d->model, on_applied, ref);
}

/* ---- strona poprawek ----------------------------------------------------------------- */

static void set_entry(AdwEntryRow *row, const char *text)
{
    gtk_editable_set_text(GTK_EDITABLE(row), text != NULL ? text : "");
}

void apollon_proposals_dialog_edit(ApollonProposalsDialog *d, ApollonProposal *p)
{
    g_return_if_fail(APOLLON_IS_PROPOSALS_DIALOG(d) && APOLLON_IS_PROPOSAL(p));
    const gboolean file = apollon_proposal_get_kind(p) == PROPOSAL_ROW_FILE;
    const proposal_fields *f = apollon_proposal_get_fields(p);
    g_set_object(&d->edited, p);
    gtk_widget_set_visible(GTK_WIDGET(d->track_group), file);
    gtk_widget_set_visible(GTK_WIDGET(d->number_group), file);
    adw_navigation_page_set_title(d->edit_page, file ? apollon_proposal_get_file_name(p)
                                                     : _("Wspólne pola albumu"));
    set_entry(d->title_row, f->title);
    set_entry(d->artist_row, f->artist);
    set_entry(d->album_row, f->album);
    set_entry(d->album_artist_row, f->album_artist);
    adw_spin_row_set_value(d->year_row, f->year);
    adw_spin_row_set_value(d->track_no_row, f->track_no);
    adw_spin_row_set_value(d->track_total_row, f->track_total);
    adw_spin_row_set_value(d->disc_no_row, f->disc_no);
    adw_spin_row_set_value(d->disc_total_row, f->disc_total);
    adw_navigation_view_push(d->nav, d->edit_page);
    gtk_widget_grab_focus(GTK_WIDGET(file ? d->title_row : d->album_row));
}

static int spin_value(AdwSpinRow *row)
{
    adw_spin_row_update(row); /* wpisane, a jeszcze niezatwierdzone */
    return (int)adw_spin_row_get_value(row);
}

static void on_save(ApollonProposalsDialog *d)
{
    if (d->edited == NULL)
        return;
    const proposal_fields f = {
        .artist = (char *)gtk_editable_get_text(GTK_EDITABLE(d->artist_row)),
        .title = (char *)gtk_editable_get_text(GTK_EDITABLE(d->title_row)),
        .album = (char *)gtk_editable_get_text(GTK_EDITABLE(d->album_row)),
        .album_artist = (char *)gtk_editable_get_text(GTK_EDITABLE(d->album_artist_row)),
        .track_no = spin_value(d->track_no_row),
        .track_total = spin_value(d->track_total_row),
        .disc_no = spin_value(d->disc_no_row),
        .disc_total = spin_value(d->disc_total_row),
        .year = spin_value(d->year_row),
    };
    apollon_proposals_edit(d->model, d->edited, &f);
    adw_navigation_view_pop(d->nav);
}

/* ---- okno ------------------------------------------------------------------------------- */

void apollon_proposals_dialog_toast(ApollonProposalsDialog *d, const char *text)
{
    g_return_if_fail(APOLLON_IS_PROPOSALS_DIALOG(d) && text != NULL);
    g_free(d->last_toast);
    d->last_toast = g_strdup(text);
    AdwToast *toast = adw_toast_new(text);
    adw_toast_set_use_markup(toast, FALSE);
    adw_toast_overlay_add_toast(d->toasts, toast);
}

const char *apollon_proposals_dialog_get_last_toast(ApollonProposalsDialog *d)
{
    return d->last_toast;
}

static void dialog_dispose(GObject *object)
{
    ApollonProposalsDialog *d = APOLLON_PROPOSALS_DIALOG(object);
    if (d->model != NULL)
        g_signal_handlers_disconnect_by_data(d->model, d);
    if (d->list != NULL)
        gtk_list_view_set_model(d->list, NULL);
    gtk_widget_dispose_template(GTK_WIDGET(d), APOLLON_TYPE_PROPOSALS_DIALOG);
    g_clear_object(&d->edited);
    g_clear_object(&d->model);
    G_OBJECT_CLASS(apollon_proposals_dialog_parent_class)->dispose(object);
}

static void dialog_finalize(GObject *object)
{
    g_free(APOLLON_PROPOSALS_DIALOG(object)->last_toast);
    G_OBJECT_CLASS(apollon_proposals_dialog_parent_class)->finalize(object);
}

static void apollon_proposals_dialog_class_init(ApollonProposalsDialogClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = dialog_dispose;
    G_OBJECT_CLASS(klass)->finalize = dialog_finalize;
    g_type_ensure(APOLLON_TYPE_EMPTY_STATE);
    GtkWidgetClass *wc = GTK_WIDGET_CLASS(klass);
    gtk_widget_class_set_template_from_resource(wc,
                                                "/io/github/sp3c_trum/Apollon/proposals_dialog.ui");
#define BIND(name) gtk_widget_class_bind_template_child(wc, ApollonProposalsDialog, name)
    BIND(toasts);
    BIND(nav);
    BIND(edit_page);
    BIND(stack);
    BIND(empty);
    BIND(list);
    BIND(progress_box);
    BIND(progress_label);
    BIND(privacy_label);
    BIND(write_label);
    BIND(progress_bar);
    BIND(identify_button);
    BIND(cancel_button);
    BIND(apply_button);
    BIND(save_button);
    BIND(track_group);
    BIND(number_group);
    BIND(title_row);
    BIND(artist_row);
    BIND(album_row);
    BIND(album_artist_row);
    BIND(year_row);
    BIND(track_no_row);
    BIND(track_total_row);
    BIND(disc_no_row);
    BIND(disc_total_row);
#undef BIND
}

static void apollon_proposals_dialog_init(ApollonProposalsDialog *d)
{
    gtk_widget_init_template(GTK_WIDGET(d));
    gtk_label_set_text(d->privacy_label, ui_text_tagger_privacy());
    AdwSpinRow *numbers[] = {d->year_row, d->track_no_row, d->track_total_row, d->disc_no_row,
                             d->disc_total_row};
    for (guint i = 0; i < G_N_ELEMENTS(numbers); i++)
        adw_spin_row_set_adjustment(numbers[i],
                                    gtk_adjustment_new(0, 0, PROTOCOL_TAG_NUMBER_MAX, 1, 10, 0));
    g_signal_connect_swapped(d->identify_button, "clicked", G_CALLBACK(on_identify), d);
    g_signal_connect_swapped(d->cancel_button, "clicked", G_CALLBACK(on_cancel), d);
    g_signal_connect_swapped(d->apply_button, "clicked", G_CALLBACK(on_apply), d);
    g_signal_connect_swapped(d->save_button, "clicked", G_CALLBACK(on_save), d);
    AdwEntryRow *entries[] = {d->title_row, d->artist_row, d->album_row, d->album_artist_row};
    for (guint i = 0; i < G_N_ELEMENTS(entries); i++)
        g_signal_connect_swapped(entries[i], "entry-activated", G_CALLBACK(on_save), d);
}

ApollonProposalsDialog *apollon_proposals_dialog_new(ApollonProposals *model, cover_cache *covers)
{
    g_return_val_if_fail(APOLLON_IS_PROPOSALS(model), NULL);
    ApollonProposalsDialog *d = g_object_new(APOLLON_TYPE_PROPOSALS_DIALOG, NULL);
    d->model = g_object_ref(model);
    d->covers = covers;
    GtkListItemFactory *f = gtk_signal_list_item_factory_new();
    g_signal_connect(f, "setup", G_CALLBACK(row_setup), d);
    g_signal_connect(f, "bind", G_CALLBACK(row_bind), d);
    g_signal_connect(f, "unbind", G_CALLBACK(row_unbind), d);
    gtk_list_view_set_factory(d->list, f);
    g_object_unref(f);
    GtkNoSelection *selection =
        gtk_no_selection_new(g_object_ref(apollon_proposals_get_store(model)));
    gtk_list_view_set_model(d->list, GTK_SELECTION_MODEL(selection));
    g_object_unref(selection);
    g_signal_connect_swapped(d->list, "activate", G_CALLBACK(on_row_activate), d);
    g_signal_connect_swapped(model, "changed", G_CALLBACK(update), d);
    g_signal_connect_swapped(model, "message", G_CALLBACK(on_message), d);
    update(d);
    return d;
}
