#include "empty_state.h"

/* Dłuższy opis łamie się w kolumnie jak na makiecie, zamiast rozciągać na całe okno. */
enum { DESCRIPTION_CHARS = 56 };

struct _ApollonEmptyState {
    GtkBox parent;
    GtkImage *icon;
    GtkLabel *title, *description;
};

enum { PROP_0, PROP_ICON_NAME, PROP_TITLE, PROP_DESCRIPTION, N_PROPS };
static GParamSpec *props[N_PROPS];

G_DEFINE_FINAL_TYPE(ApollonEmptyState, apollon_empty_state, GTK_TYPE_BOX)

void apollon_empty_state_set_title(ApollonEmptyState *e, const char *title)
{
    g_return_if_fail(APOLLON_IS_EMPTY_STATE(e));
    gtk_label_set_text(e->title, title != NULL ? title : "");
}

void apollon_empty_state_set_description(ApollonEmptyState *e, const char *description)
{
    g_return_if_fail(APOLLON_IS_EMPTY_STATE(e));
    gtk_label_set_text(e->description, description != NULL ? description : "");
    gtk_widget_set_visible(GTK_WIDGET(e->description),
                           description != NULL && description[0] != '\0');
}

const char *apollon_empty_state_get_title(ApollonEmptyState *e)
{
    g_return_val_if_fail(APOLLON_IS_EMPTY_STATE(e), NULL);
    return gtk_label_get_text(e->title);
}

const char *apollon_empty_state_get_description(ApollonEmptyState *e)
{
    g_return_val_if_fail(APOLLON_IS_EMPTY_STATE(e), NULL);
    return gtk_label_get_text(e->description);
}

static void state_get_property(GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
    ApollonEmptyState *e = APOLLON_EMPTY_STATE(object);
    switch (id) {
    case PROP_ICON_NAME:
        g_value_set_string(value, gtk_image_get_icon_name(e->icon));
        break;
    case PROP_TITLE:
        g_value_set_string(value, gtk_label_get_text(e->title));
        break;
    case PROP_DESCRIPTION:
        g_value_set_string(value, gtk_label_get_text(e->description));
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void state_set_property(GObject *object, guint id, const GValue *value, GParamSpec *pspec)
{
    ApollonEmptyState *e = APOLLON_EMPTY_STATE(object);
    switch (id) {
    case PROP_ICON_NAME:
        gtk_image_set_from_icon_name(e->icon, g_value_get_string(value));
        break;
    case PROP_TITLE:
        apollon_empty_state_set_title(e, g_value_get_string(value));
        break;
    case PROP_DESCRIPTION:
        apollon_empty_state_set_description(e, g_value_get_string(value));
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void apollon_empty_state_class_init(ApollonEmptyStateClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->get_property = state_get_property;
    oc->set_property = state_set_property;
    props[PROP_ICON_NAME] = g_param_spec_string("icon-name", NULL, NULL, NULL,
                                                G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);
    props[PROP_TITLE] =
        g_param_spec_string("title", NULL, NULL, NULL, G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);
    props[PROP_DESCRIPTION] = g_param_spec_string("description", NULL, NULL, NULL,
                                                  G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);
    g_object_class_install_properties(oc, N_PROPS, props);
}

static GtkLabel *add_label(ApollonEmptyState *e, const char *const *classes)
{
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR); /* ścieżki i długie frazy */
    gtk_widget_set_css_classes(label, (const char **)(guintptr)classes);
    gtk_box_append(GTK_BOX(e), label);
    return GTK_LABEL(label);
}

static void apollon_empty_state_init(ApollonEmptyState *e)
{
    GtkWidget *self = GTK_WIDGET(e);
    gtk_orientable_set_orientation(GTK_ORIENTABLE(e), GTK_ORIENTATION_VERTICAL);
    gtk_widget_set_halign(self, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(self, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(self, "empty-state");

    /* Własne dzieci już tu, więc te z pliku .ui trafiają pod nie. */
    GtkWidget *circle = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_halign(circle, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class(circle, "empty-icon");
    e->icon =
        g_object_new(GTK_TYPE_IMAGE, "accessible-role", GTK_ACCESSIBLE_ROLE_PRESENTATION, "hexpand",
                     TRUE, "halign", GTK_ALIGN_CENTER, "valign", GTK_ALIGN_CENTER, NULL);
    gtk_box_append(GTK_BOX(circle), GTK_WIDGET(e->icon));
    gtk_box_append(GTK_BOX(e), circle);

    static const char *const title_classes[] = {"heading", "large", "empty-title", NULL};
    static const char *const description_classes[] = {"body", "empty-description", NULL};
    e->title = add_label(e, title_classes);
    e->description = add_label(e, description_classes);
    gtk_label_set_max_width_chars(e->description, DESCRIPTION_CHARS);
    gtk_widget_set_visible(GTK_WIDGET(e->description), FALSE);
}
