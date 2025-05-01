
#ifndef _POWER_H
#define _POWER_H

#include <ntddk.h>
#include <wdf.h>

_No_competing_thread_
EVT_WDF_DEVICE_D0_ENTRY EvtDeviceD0Entry;
_No_competing_thread_
EVT_WDF_DEVICE_D0_EXIT  EvtDeviceD0Exit;
EVT_WDF_DEVICE_ARM_WAKE_FROM_SX     EvtDeviceArmWakeFromSx;
EVT_WDF_DEVICE_DISARM_WAKE_FROM_SX  EvtDeviceDisarmWakeFromSx;

#endif // _POWER_H