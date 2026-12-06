/* Resource IDs shared by companion.rcp (PilRC) and the C sources. */
#ifndef RESOURCE_H
#define RESOURCE_H

#define MainForm         1000
#define MainList         1001
#define MainScroll       1002
#define MainMenu         1000
#define MenuConnect      1010
#define MenuDisconnect   1011
#define MenuPhone        1012
#define MenuClear        1013
#define MenuPrefs        1014
#define MenuTabs         1020
#define MenuNextUnread   1021
#define MenuUnread       1022
#define MenuAllRead      1023
#define MenuDismissList  1024 /* Supprimer le fil */
#define MainTabList      1003

#define DetailForm       1100 /* one conversation thread */
#define DetailMsgs       1101 /* gadget: the messages, drawn by the app */
#define DetailScroll     1102
#define DetailReply      1103
#define DetailReplyBtn   1104
#define DetailBackBtn    1106
#define DetailMenu       1100
#define MenuDismiss      1110 /* Supprimer le fil */

#define PhoneForm        1200
#define PhoneList        1201
#define PhoneOkBtn       1202
#define PhoneCancelBtn   1203

#define PrefsForm        1300
#define PrefNavConv      1301
#define PrefNavTabs      1302
#define PrefsOkBtn       1303
#define PrefsCancelBtn   1304

#define InfoAlert        2000
#define DeleteAlert      2003 /* 0 = Annuler (focused), 1 = Supprimer */
#define ClearAlert       2002 /* 0 = Annuler (the focused one: a 5-way press does not wipe), 1 = Effacer */
#define NotifAlert       2001 /* the popup over other apps: 0 = Voir, 1 = Fermer */

#endif
