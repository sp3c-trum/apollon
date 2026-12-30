#include "identify_flow.h"

#include <glib/gi18n.h>

#include "ui_text.h"

typedef struct {
    GWeakRef parent;
    ApollonProposals *model;
    char **uris;
} flow;

static AdwDialog *question; /* słaby */

AdwDialog *apollon_identify_get_question(void)
{
    return question;
}

static void flow_free(gpointer data)
{
    flow *f = data;
    g_weak_ref_clear(&f->parent);
    g_object_unref(f->model);
    g_strfreev(f->uris);
    g_free(f);
}

static void on_response(AdwAlertDialog *dialog, const char *response, gpointer user)
{
    (void)dialog;
    flow *f = user;
    if (g_strcmp0(response, "online") == 0) {
        apollon_proposals_give_consent(f->model);
        apollon_proposals_identify(f->model, f->uris, FALSE);
    } else if (g_strcmp0(response, "names") == 0) {
        apollon_proposals_identify(f->model, f->uris, TRUE);
    } else if (g_strcmp0(response, "settings") == 0) {
        GtkWidget *parent = g_weak_ref_get(&f->parent);
        if (parent != NULL)
            gtk_widget_activate_action(parent, "app.tagger-settings", NULL);
        g_clear_object(&parent);
    }
}

static void flow_closure_free(gpointer data, GClosure *closure)
{
    (void)closure;
    flow_free(data);
}

/* Przejmuje `f`. main_id NULL = zostają same nazwy plików. */
static void ask(flow *f, GtkWidget *parent, const char *title, const char *body,
                const char *main_id, const char *main_label)
{
    AdwAlertDialog *d = ADW_ALERT_DIALOG(adw_alert_dialog_new(title, body));
    adw_alert_dialog_add_response(d, "cancel", _("Anuluj"));
    adw_alert_dialog_add_response(d, "names", _("Tylko z nazw plików"));
    if (main_id != NULL) {
        adw_alert_dialog_add_response(d, main_id, main_label);
        adw_alert_dialog_set_response_appearance(d, main_id, ADW_RESPONSE_SUGGESTED);
        adw_alert_dialog_set_default_response(d, main_id);
    }
    adw_alert_dialog_set_close_response(d, "cancel");
    g_signal_connect_data(d, "response", G_CALLBACK(on_response), f, flow_closure_free,
                          G_CONNECT_DEFAULT);
    g_set_weak_pointer(&question, ADW_DIALOG(d));
    adw_dialog_present(ADW_DIALOG(d), parent);
}

static void on_keys(const protocol_response *ok, const char *error, gpointer user)
{
    flow *f = user;
    GtkWidget *parent = g_weak_ref_get(&f->parent);
    if (ok == NULL)
        g_signal_emit_by_name(f->model, "message", error);
    if (ok == NULL || parent == NULL || gtk_widget_get_root(parent) == NULL) {
        flow_free(f);
    } else if (!ok->has_app_key) {
        ask(f, parent, _("Brak klucza aplikacji AcoustID"),
            _("Bez niego apollon nie rozpozna plików po dźwięku. Może zaproponować tagi z nazw "
              "plików, bez łączenia się z siecią."),
            NULL, NULL);
    } else if (!ok->has_user_key) {
        ask(f, parent, _("Potrzebny klucz AcoustID"),
            _("Rozpoznawanie po dźwięku wymaga własnego, bezpłatnego klucza AcoustID. Wklejasz go "
              "raz, w ustawieniach. Bez klucza apollon może zaproponować tagi z nazw plików, bez "
              "łączenia się z siecią."),
            "settings", _("Otwórz ustawienia"));
    } else if (!apollon_proposals_get_consent(f->model)) {
        char *body = g_strdup_printf(
            "%s\n\n%s", ui_text_tagger_privacy(),
            _("Wynik to propozycje do sprawdzenia. Bez Twojej zgody nic się nie zapisze."));
        ask(f, parent, _("Rozpoznać pliki przez internet?"), body, "online", _("Rozpoznaj"));
        g_free(body);
    } else {
        apollon_proposals_identify(f->model, f->uris, FALSE);
        flow_free(f);
    }
    g_clear_object(&parent);
}

void apollon_identify_start(GtkWidget *parent, ApollonProposals *model, char *const *uris)
{
    g_return_if_fail(GTK_IS_WIDGET(parent) && APOLLON_IS_PROPOSALS(model));
    flow *f = g_new0(flow, 1);
    g_weak_ref_init(&f->parent, parent);
    f->model = g_object_ref(model);
    f->uris = g_strdupv((char **)uris);
    apollon_proposals_ask_keys(model, on_keys, f);
}
