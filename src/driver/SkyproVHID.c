// SkyproVHID.c — UMDF2 Upper Filter over Microsoft VHF (vhfservice)
// Exposes composite virtual Mouse (Abs + Rel) + 104-key Keyboard directly at the HID class layer.

#include "SkyproVHID.h"

#pragma comment(lib, "VhfUm.lib")

static NTSTATUS
SkyproSubmitReportLocked(
    _Inout_ PSKYPRO_DEVICE_CONTEXT ctx,
    _In_ uint8_t reportId,
    _In_reads_bytes_(len) PVOID buffer,
    _In_ ULONG len
)
{
    HID_XFER_PACKET pkt;
    NTSTATUS status;

    if (!ctx->VhfHandle || !ctx->VhfStarted) {
        return STATUS_INVALID_DEVICE_STATE;
    }

    pkt.reportId        = reportId;
    pkt.reportBuffer    = (PUCHAR)buffer;
    pkt.reportBufferLen = len;

    status = VhfReadReportSubmit(ctx->VhfHandle, &pkt);
    if (NT_SUCCESS(status)) {
        ctx->ReportsSent++;
    } else {
        ctx->ReportsFailed++;
    }
    return status;
}

static VOID
SkyproResetAllLocked(
    _Inout_ PSKYPRO_DEVICE_CONTEXT ctx
)
{
    if (!ctx->VhfHandle || !ctx->VhfStarted) {
        return;
    }

    if (ctx->ActiveButtons != 0) {
        SKYPRO_HID_REL_MOUSE_REPORT rel = {0};
        rel.reportId = SKYPRO_REPORT_ID_REL_MOUSE;
        rel.buttons  = 0;
        SkyproSubmitReportLocked(ctx, SKYPRO_REPORT_ID_REL_MOUSE, &rel, sizeof(rel));
        ctx->ActiveButtons = 0;
    }

    BOOL anyKey = (ctx->ActiveModifiers != 0);
    for (int i = 0; i < 6 && !anyKey; i++) {
        if (ctx->ActiveKeys[i] != 0) anyKey = TRUE;
    }
    if (anyKey) {
        SKYPRO_HID_KBD_REPORT kbd = {0};
        kbd.reportId = SKYPRO_REPORT_ID_KEYBOARD;
        SkyproSubmitReportLocked(ctx, SKYPRO_REPORT_ID_KEYBOARD, &kbd, sizeof(kbd));
        ctx->ActiveModifiers = 0;
        RtlZeroMemory(ctx->ActiveKeys, sizeof(ctx->ActiveKeys));
    }
}

static NTSTATUS
SkyproEnsureVhfStarted(
    _Inout_ PSKYPRO_DEVICE_CONTEXT ctx
)
{
    NTSTATUS status = STATUS_SUCCESS;
    WDF_OBJECT_ATTRIBUTES attribs;
    WDF_IO_TARGET_OPEN_PARAMS openParams;
    VHF_CONFIG vhfConfig;

    WdfWaitLockAcquire(ctx->StateLock, NULL);
    if (ctx->VhfStarted) {
        WdfWaitLockRelease(ctx->StateLock);
        return STATUS_SUCCESS;
    }

    if (!ctx->VhfIoTarget) {
        WDF_OBJECT_ATTRIBUTES_INIT(&attribs);
        attribs.ParentObject = ctx->Device;
        status = WdfIoTargetCreate(ctx->Device, &attribs, &ctx->VhfIoTarget);
        if (!NT_SUCCESS(status)) {
            goto Exit;
        }

        WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_FILE(&openParams, NULL);
        status = WdfIoTargetOpen(ctx->VhfIoTarget, &openParams);
        if (!NT_SUCCESS(status)) {
            WdfObjectDelete(ctx->VhfIoTarget);
            ctx->VhfIoTarget = NULL;
            goto Exit;
        }
    }

    if (!ctx->VhfHandle) {
        VHF_CONFIG_INIT(
            &vhfConfig,
            WdfIoTargetWdmGetTargetFileHandle(ctx->VhfIoTarget),
            sizeof(gSkyproCompositeHidDescriptor),
            (PUCHAR)gSkyproCompositeHidDescriptor
        );
        vhfConfig.VendorID         = SKYPRO_DEFAULT_VENDOR_ID;
        vhfConfig.ProductID        = SKYPRO_DEFAULT_PRODUCT_ID;
        vhfConfig.VersionNumber    = SKYPRO_DEFAULT_VERSION;
        vhfConfig.VhfClientContext = ctx;

        status = VhfCreate(&vhfConfig, &ctx->VhfHandle);
        if (!NT_SUCCESS(status)) {
            goto Exit;
        }
    }

    status = VhfStart(ctx->VhfHandle);
    if (NT_SUCCESS(status)) {
        ctx->VhfStarted = TRUE;
    }

Exit:
    WdfWaitLockRelease(ctx->StateLock);
    return status;
}

VOID
SkyproEvtFileCreate(
    _In_ WDFDEVICE Device,
    _In_ WDFREQUEST Request,
    _In_ WDFFILEOBJECT FileObject
)
{
    UNREFERENCED_PARAMETER(FileObject);
    PSKYPRO_DEVICE_CONTEXT ctx = SkyproGetDeviceContext(Device);
    NTSTATUS status = SkyproEnsureVhfStarted(ctx);
    WdfRequestComplete(Request, status);
}

VOID
SkyproEvtFileCleanup(
    _In_ WDFFILEOBJECT FileObject
)
{
    WDFDEVICE device = WdfFileObjectGetDevice(FileObject);
    PSKYPRO_DEVICE_CONTEXT ctx = SkyproGetDeviceContext(device);

    // Safety guarantee: release any held keys/buttons when user-mode controller exits or crashes
    WdfWaitLockAcquire(ctx->StateLock, NULL);
    SkyproResetAllLocked(ctx);
    WdfWaitLockRelease(ctx->StateLock);
}

VOID
SkyproEvtIoDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode
)
{
    WDFDEVICE device = WdfIoQueueGetDevice(Queue);
    PSKYPRO_DEVICE_CONTEXT ctx = SkyproGetDeviceContext(device);
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    size_t bytesReturned = 0;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    switch (IoControlCode)
    {
    case IOCTL_SKYPRO_VHID_GET_STATUS:
    {
        SKYPRO_VHID_STATUS *out = NULL;
        status = WdfRequestRetrieveOutputBuffer(Request, sizeof(*out), (PVOID *)&out, NULL);
        if (!NT_SUCCESS(status)) {
            break;
        }
        WdfWaitLockAcquire(ctx->StateLock, NULL);
        out->protoVersion    = SKYPRO_VHID_PROTO_VERSION;
        out->vhfReady        = ctx->VhfStarted ? 1u : 0u;
        out->reportsSent     = ctx->ReportsSent;
        out->reportsFailed   = ctx->ReportsFailed;
        out->activeButtons   = ctx->ActiveButtons;
        out->activeModifiers = ctx->ActiveModifiers;
        RtlCopyMemory(out->activeKeys, ctx->ActiveKeys, sizeof(out->activeKeys));
        WdfWaitLockRelease(ctx->StateLock);
        bytesReturned = sizeof(*out);
        status = STATUS_SUCCESS;
        break;
    }

    case IOCTL_SKYPRO_VHID_SUBMIT_ABS_MOUSE:
    {
        SKYPRO_HID_ABS_MOUSE_REPORT *in = NULL;
        status = WdfRequestRetrieveInputBuffer(Request, sizeof(*in), (PVOID *)&in, NULL);
        if (!NT_SUCCESS(status)) {
            break;
        }
        SKYPRO_HID_ABS_MOUSE_REPORT report = *in;
        report.reportId = SKYPRO_REPORT_ID_ABS_MOUSE;
        WdfWaitLockAcquire(ctx->StateLock, NULL);
        status = SkyproSubmitReportLocked(ctx, SKYPRO_REPORT_ID_ABS_MOUSE, &report, sizeof(report));
        if (NT_SUCCESS(status)) {
            ctx->ActiveButtons = report.buttons;
        }
        WdfWaitLockRelease(ctx->StateLock);
        break;
    }

    case IOCTL_SKYPRO_VHID_SUBMIT_REL_MOUSE:
    {
        SKYPRO_HID_REL_MOUSE_REPORT *in = NULL;
        status = WdfRequestRetrieveInputBuffer(Request, sizeof(*in), (PVOID *)&in, NULL);
        if (!NT_SUCCESS(status)) {
            break;
        }
        SKYPRO_HID_REL_MOUSE_REPORT report = *in;
        report.reportId = SKYPRO_REPORT_ID_REL_MOUSE;
        WdfWaitLockAcquire(ctx->StateLock, NULL);
        status = SkyproSubmitReportLocked(ctx, SKYPRO_REPORT_ID_REL_MOUSE, &report, sizeof(report));
        if (NT_SUCCESS(status)) {
            ctx->ActiveButtons = report.buttons;
        }
        WdfWaitLockRelease(ctx->StateLock);
        break;
    }

    case IOCTL_SKYPRO_VHID_SUBMIT_KEYBOARD:
    {
        SKYPRO_HID_KBD_REPORT *in = NULL;
        status = WdfRequestRetrieveInputBuffer(Request, sizeof(*in), (PVOID *)&in, NULL);
        if (!NT_SUCCESS(status)) {
            break;
        }
        SKYPRO_HID_KBD_REPORT report = *in;
        report.reportId = SKYPRO_REPORT_ID_KEYBOARD;
        report.reserved = 0;
        WdfWaitLockAcquire(ctx->StateLock, NULL);
        status = SkyproSubmitReportLocked(ctx, SKYPRO_REPORT_ID_KEYBOARD, &report, sizeof(report));
        if (NT_SUCCESS(status)) {
            ctx->ActiveModifiers = report.modifiers;
            RtlCopyMemory(ctx->ActiveKeys, report.keys, sizeof(ctx->ActiveKeys));
        }
        WdfWaitLockRelease(ctx->StateLock);
        break;
    }

    case IOCTL_SKYPRO_VHID_RESET_ALL:
    {
        WdfWaitLockAcquire(ctx->StateLock, NULL);
        SkyproResetAllLocked(ctx);
        WdfWaitLockRelease(ctx->StateLock);
        status = STATUS_SUCCESS;
        break;
    }

    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    WdfRequestCompleteWithInformation(Request, status, bytesReturned);
}

VOID
SkyproEvtDeviceCleanup(
    _In_ WDFOBJECT DeviceObject
)
{
    PSKYPRO_DEVICE_CONTEXT ctx = SkyproGetDeviceContext((WDFDEVICE)DeviceObject);

    if (ctx->VhfHandle) {
        VhfDelete(ctx->VhfHandle, TRUE);
        ctx->VhfHandle = NULL;
        ctx->VhfStarted = FALSE;
    }
    if (ctx->VhfIoTarget) {
        WdfObjectDelete(ctx->VhfIoTarget);
        ctx->VhfIoTarget = NULL;
    }
}

NTSTATUS
SkyproEvtDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit
)
{
    WDF_OBJECT_ATTRIBUTES attribs;
    WDF_FILEOBJECT_CONFIG fileConfig;
    WDF_IO_QUEUE_CONFIG queueConfig;
    WDFDEVICE device = NULL;
    WDFQUEUE queue = NULL;
    PSKYPRO_DEVICE_CONTEXT ctx = NULL;
    NTSTATUS status;
    DECLARE_CONST_UNICODE_STRING(ntDevicePath, SKYPRO_VHID_NT_PATH);

    UNREFERENCED_PARAMETER(Driver);

    WdfFdoInitSetFilter(DeviceInit);

    WDF_FILEOBJECT_CONFIG_INIT(&fileConfig, SkyproEvtFileCreate, WDF_NO_EVENT_CALLBACK, SkyproEvtFileCleanup);
    WdfDeviceInitSetFileObjectConfig(DeviceInit, &fileConfig, WDF_NO_OBJECT_ATTRIBUTES);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attribs, SKYPRO_DEVICE_CONTEXT);
    attribs.EvtCleanupCallback = SkyproEvtDeviceCleanup;
    status = WdfDeviceCreate(&DeviceInit, &attribs, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ctx = SkyproGetDeviceContext(device);
    RtlZeroMemory(ctx, sizeof(*ctx));
    ctx->Device = device;

    WDF_OBJECT_ATTRIBUTES_INIT(&attribs);
    attribs.ParentObject = device;
    status = WdfWaitLockCreate(&attribs, &ctx->StateLock);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchParallel);
    queueConfig.PowerManaged = WdfFalse;
    queueConfig.EvtIoDeviceControl = SkyproEvtIoDeviceControl;
    status = WdfIoQueueCreate(device, &queueConfig, WDF_NO_OBJECT_ATTRIBUTES, &queue);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    return WdfDeviceCreateSymbolicLink(device, &ntDevicePath);
}

NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT  DriverObject,
    _In_ PUNICODE_STRING RegistryPath
)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, SkyproEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}
