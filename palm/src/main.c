/* Phase 1 hello: one PilRC form, one button that checks the Bluetooth Library. */
#include <PalmOS.h>
#include <BtLib.h>

#include "resource.h"

/* Looks up the Bluetooth Library and shows the result. Proves BtLib.h compiles
 * under prc-tools, and tells on the device whether the library is present.
 * SysLibFind only sees an already-loaded library: a miss is not a verdict.
 * CBA: no SysLibLoad/BtLibOpen fallback; phase 4 does the real open. */
static void CheckBluetooth(void)
{
	UInt16 refNum;
	Err err;
	Char msg[48];

	err = SysLibFind(btLibName, &refNum);
	if (err == errNone)
		StrPrintF(msg, "BtLib found, refNum %u", refNum);
	else
		StrPrintF(msg, "BtLib not loaded, err 0x%x", err);
	FrmCustomAlert(InfoAlert, msg, "", "");
}

static Boolean MainFormHandleEvent(EventType *eventP)
{
	switch (eventP->eType) {
	case frmOpenEvent:
		FrmDrawForm(FrmGetActiveForm());
		return true;
	case ctlSelectEvent:
		if (eventP->data.ctlSelect.controlID == MainBtCheckBtn) {
			CheckBluetooth();
			return true;
		}
		break;
	default:
		break;
	}
	return false;
}

static Boolean AppHandleEvent(EventType *eventP)
{
	FormType *formP;

	if (eventP->eType != frmLoadEvent)
		return false;
	formP = FrmInitForm(eventP->data.frmLoad.formID);
	FrmSetActiveForm(formP);
	if (eventP->data.frmLoad.formID == MainForm)
		FrmSetEventHandler(formP, MainFormHandleEvent);
	return true;
}

static void AppEventLoop(void)
{
	EventType event;
	UInt16 error;

	do {
		EvtGetEvent(&event, evtWaitForever);
		if (SysHandleEvent(&event))
			continue;
		if (MenuHandleEvent(NULL, &event, &error))
			continue;
		if (AppHandleEvent(&event))
			continue;
		FrmDispatchEvent(&event);
	} while (event.eType != appStopEvent);
}

UInt32 PilotMain(UInt16 cmd, MemPtr cmdPBP, UInt16 launchFlags)
{
	if (cmd != sysAppLaunchCmdNormalLaunch)
		return 0;
	FrmGotoForm(MainForm);
	AppEventLoop();
	FrmCloseAllForms();
	return 0;
}
