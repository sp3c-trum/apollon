#include "about.h"

#include <glib/gi18n.h>
#include <string.h>

#include "app.h"
#include "legal.h"
#include "version.h"

#define THIRD_PARTY "/io/github/sp3c_trum/Apollon/THIRD_PARTY.md"
#define WEBSITE "https://github.com/sp3c-trum/apollon"

/* Polskie słowa z kolumny „Prawa autorskie” w THIRD_PARTY.pl.md: dla xgettext. */
G_GNUC_UNUSED static const char *const copyright_texts[] = {
    N_("© Purism SPC i autorzy libadwaita"),
    N_("© Autorzy GLib"),
    N_("© Michael Hipp i autorzy mpg123"),
    N_("© Autorzy FFmpeg"),
    N_("domena publiczna"),
    N_("© Daniel Stenberg i autorzy curl"),
    N_("© Scott Wheeler i autorzy TagLib"),
};

GPtrArray *apollon_about_get_legal(void)
{
    GBytes *bytes = g_resources_lookup_data(THIRD_PARTY, G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
    gsize len = 0;
    const char *text = bytes != NULL ? g_bytes_get_data(bytes, &len) : NULL;
    GPtrArray *list = legal_parse(text, len);
    if (bytes != NULL)
        g_bytes_unref(bytes);
    return list;
}

/* Licencje, które GTK opisuje samo (z odnośnikiem do treści). */
static GtkLicense known_license(const char *spdx)
{
    static const struct {
        const char *spdx;
        GtkLicense type;
    } map[] = {
        {"LGPL-2.1-or-later", GTK_LICENSE_LGPL_2_1},
        {"GPL-3.0-or-later", GTK_LICENSE_GPL_3_0},
        {"BSD-3-Clause", GTK_LICENSE_BSD_3},
        {"MIT", GTK_LICENSE_MIT_X11},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(map); i++) {
        if (strcmp(map[i].spdx, spdx) == 0)
            return map[i].type;
    }
    return GTK_LICENSE_CUSTOM;
}

AdwDialog *apollon_about_dialog_new(void)
{
    AdwDialog *dialog = adw_about_dialog_new();
    AdwAboutDialog *about = ADW_ABOUT_DIALOG(dialog);
    adw_about_dialog_set_application_name(about, "apollon");
    adw_about_dialog_set_application_icon(about, APOLLON_APP_ID);
    adw_about_dialog_set_version(about, APOLLON_VERSION);
    adw_about_dialog_set_developer_name(about, "Mikołaj Koper");
    adw_about_dialog_set_copyright(about, "© 2026 Mikołaj Koper");
    adw_about_dialog_set_license_type(about, GTK_LICENSE_MIT_X11);
    adw_about_dialog_set_comments(about, _("Odtwarzacz muzyki z dysku."));
    adw_about_dialog_set_website(about, WEBSITE);

    GPtrArray *legal = apollon_about_get_legal();
    for (guint i = 0; i < legal->len; i++) {
        const legal_entry *e = g_ptr_array_index(legal, i);
        const GtkLicense type = known_license(e->license);
        /* Pole licencji to znaczniki Pango. */
        char *text =
            type == GTK_LICENSE_CUSTOM
                ? g_markup_printf_escaped("%s\n<a href=\"%s\">%s</a>", e->license, e->url, e->url)
                : NULL;
        adw_about_dialog_add_legal_section(about, e->name, _(e->copyright), type, text);
        g_free(text);
    }
    g_ptr_array_unref(legal);
    return dialog;
}
