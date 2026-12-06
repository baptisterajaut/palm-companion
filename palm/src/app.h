/* App-wide constants. */
#ifndef APP_H
#define APP_H

#define appCreator 'PaPa'

/* App preference ids (PrefGet/SetAppPreferences, saved). */
#define prefSession 0  /* pc_saved: action queue and seq counter */
#define prefConfig  1  /* AppConfig */
#define prefUi      2  /* UiPrefs (main.c): navigation mode, current tab, reply drafts */
#define prefVersion 1

#endif
