/*
 * ApollonApp — aplikacja GUI: jedna kopia na użytkownika, połączenie
 * z apollond (klient persistent z autostartem demona), okno.
 */
#ifndef APOLLON_GUI_APP_H
#define APOLLON_GUI_APP_H

#include <adwaita.h>

G_BEGIN_DECLS

#define APOLLON_APP_ID "io.github.sp3c_trum.Apollon"

#define APOLLON_TYPE_APP (apollon_app_get_type())
G_DECLARE_FINAL_TYPE(ApollonApp, apollon_app, APOLLON, APP, AdwApplication)

ApollonApp *apollon_app_new(void);

G_END_DECLS

#endif
