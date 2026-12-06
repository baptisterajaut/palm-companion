/* Bluetooth serial link to the phone, through the Palm OS RFCOMM virtual serial driver. */
#ifndef LINK_H
#define LINK_H

#include <PalmOS.h>
#include <BtLib.h>

/* Lets the user pick the phone among nearby devices (system dialog). */
Err LinkPickPhone(BtLibDeviceAddressType *addr);
/* Connects to the phone's serial port service. Blocks behind a system progress dialog. */
Err LinkOpen(const BtLibDeviceAddressType *addr);
void LinkClose(void);
Boolean LinkIsOpen(void);
/* Reads what has arrived, without waiting. Returns the byte count, or -1 if the link dropped. */
Int32 LinkRead(void *buf, UInt32 cap);
Boolean LinkSend(const void *buf, UInt32 len);

#endif
