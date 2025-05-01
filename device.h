
#pragma once

#include "precomp.h"

#include "adapter.h"

typedef struct _A222_DEVICE
{
    A222_ADAPTER* Adapter;
} A222_DEVICE;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(A222_DEVICE, A222GetDeviceContext);

EVT_WDF_DEVICE_PREPARE_HARDWARE EvtDevicePrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE EvtDeviceReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY EvtDeviceD0Entry;
EVT_WDF_DEVICE_D0_EXIT EvtDeviceD0Exit;

