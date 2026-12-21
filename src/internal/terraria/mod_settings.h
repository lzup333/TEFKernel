#ifndef TEFKERNEL_INTERNAL_MOD_SETTINGS_H
#define TEFKERNEL_INTERNAL_MOD_SETTINGS_H

#include "terraria/language_manager.h"
#include "terraria/mod_settings.h"

enum { TERRARIA_MOD_SETTINGS_MAX_PAGES = 16 };
const terraria_mod_settings_t *terraria_mod_settings_page_at(size_t slot);
size_t terraria_mod_settings_revision(void);
const char *terraria_mod_settings_language(language_culture_t culture);
void terraria_mod_settings_menu_install(void);

#endif
