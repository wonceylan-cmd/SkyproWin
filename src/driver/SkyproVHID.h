#pragma once

#include <windows.h>
#include <wdf.h>
#include <vhf.h>

#include "../common/vhid_protocol.h"

EXTERN_C_START

typedef struct _SKYPRO_DEVICE_CONTEXT {
    WDFDEVICE       Device;
    WDFWAITLOCK     StateLock;
    WDFIOTARGET     VhfIoTarget;
    VHFHANDLE       VhfHandle;
    BOOLEAN         VhfStarted;
    uint64_t        ReportsSent;
    uint64_t        ReportsFailed;
    uint8_t         ActiveButtons;
    uint8_t         ActiveModifiers;
    uint8_t         ActiveKeys[6];
} SKYPRO_DEVICE_CONTEXT, *PSKYPRO_DEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(SKYPRO_DEVICE_CONTEXT, SkyproGetDeviceContext)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD SkyproEvtDeviceAdd;
EVT_WDF_OBJECT_CONTEXT_CLEANUP SkyproEvtDeviceCleanup;
EVT_WDF_DEVICE_FILE_CREATE SkyproEvtFileCreate;
EVT_WDF_FILE_CLEANUP SkyproEvtFileCleanup;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL SkyproEvtIoDeviceControl;

EXTERN_C_END
