/* App-wide constants. */
#ifndef APP_H
#define APP_H

#define appCreator 'PaPa'

/* App preference ids (PrefGet/SetAppPreferences, saved). */
#define prefSession 0  /* pc_saved: action queue and seq counter */
#define prefConfig  1  /* AppConfig */
#define prefUi      2  /* UiPrefs (main.c): navigation mode, current tab, reply drafts */
#define prefVersion 1

/* UI text: one PRC per language (Makefile), the French one built with -DLOCALE_FR. TR expands to a single string
 * literal, so it is safe in engine code (no globals, a5check). Accents as cp1252 escapes: these files stay ASCII.
 * CBA: two languages inline at the call site; a third would want string resources (tSTR + TRANSLATION). */
#ifdef LOCALE_FR
#define TR(en, fr) fr
#else
#define TR(en, fr) en
#endif

#endif
