/* DirectInput (IDirectInputA / IDirectInputDeviceA) for S3.EXE mouse input.
 * S3 uses buffered DirectInput mouse events (DIMOFS_X / DIMOFS_Y + event notification)
 * to pan the camera while the right mouse button is held down. */
#include <string.h>

#include "host.h"
#include "rt.h"

#define DI_OK 0u
#define E_NOINTERFACE 0x80004002u

static const uint8_t IID_IDirectInputA[16] = {
    0x60, 0x13, 0x52, 0x89, 0x8a, 0xaa, 0xcf, 0x11,
    0xbf, 0xc7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00,
};
static const uint8_t IID_IDirectInput2A[16] = {
    0x62, 0xe6, 0x44, 0x59, 0x8a, 0xaa, 0xcf, 0x11,
    0xbf, 0xc7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00,
};

static const char *const di_methods[] = {
    "QueryInterface", "AddRef", "Release", "CreateDevice", "EnumDevices",
    "GetDeviceStatus", "RunControlPanel", "Initialize", NULL,
};

static const char *const did_methods[] = {
    "QueryInterface", "AddRef", "Release", "GetCapabilities", "EnumObjects",
    "GetProperty", "SetProperty", "Acquire", "Unacquire", "GetDeviceState",
    "GetDeviceData", "SetDataFormat", "SetEventNotification", "SetCooperativeLevel",
    "GetObjectInfo", "GetDeviceInfo", "RunControlPanel", "Initialize", NULL,
};

#define DI_QUEUE_MAX 256

typedef struct {
    uint32_t ofs;
    uint32_t data;
    uint32_t time;
    uint32_t seq;
} DiEvent;

static uint32_t di_obj, di_refs;
static uint32_t dev_obj, dev_refs;
static uint32_t di_event;
static bool di_acquired;
static DiEvent di_queue[DI_QUEUE_MAX];
static uint32_t di_qhead, di_qlen, di_seq;
static int32_t di_state_dx, di_state_dy;

static void di_push(uint32_t ofs, int32_t delta)
{
    if (!delta)
        return;
    uint32_t now = (uint32_t)(host_time_us() / 1000);
    if (di_qlen >= DI_QUEUE_MAX) {
        /* Buffer full: coalesce into the most recent matching axis event if any. */
        for (uint32_t i = di_qlen; i > 0; i--) {
            DiEvent *ev = &di_queue[(di_qhead + i - 1) % DI_QUEUE_MAX];
            if (ev->ofs == ofs) {
                ev->data = (uint32_t)((int32_t)ev->data + delta);
                ev->time = now;
                return;
            }
        }
        di_qhead = (di_qhead + 1) % DI_QUEUE_MAX;
        di_qlen--;
    }
    di_queue[(di_qhead + di_qlen++) % DI_QUEUE_MAX] = (DiEvent){ofs, (uint32_t)delta, now, ++di_seq};
}

void dinput_mouse_delta(int dx, int dy)
{
    if (!dev_obj || !di_acquired || (!dx && !dy))
        return;
    di_state_dx += dx;
    di_state_dy += dy;
    di_push(0, dx); /* DIMOFS_X */
    di_push(4, dy); /* DIMOFS_Y */
    if (di_event)
        win_set_event(di_event);
}

static void di_DirectInputCreateA(void)
{
    uint32_t ver = ARG(1), out = ARG(2);
    if (!di_obj)
        di_obj = com_new(com_vtable("dinput", "IDirectInputA", di_methods), 0);
    di_refs++;
    WD(out, di_obj);
    DEBUG("DirectInputCreateA(ver=0x%x) = 0x%08x", ver, di_obj);
    RET_STD(4, DI_OK);
}

static void di_QueryInterface(void)
{
    if (guid_is(ARG(1), IID_IDirectInputA) || guid_is(ARG(1), IID_IDirectInput2A)) {
        di_refs++;
        WD(ARG(2), di_obj);
        RET_STD(3, DI_OK);
        return;
    }
    WD(ARG(2), 0);
    RET_STD(3, E_NOINTERFACE);
}

static void di_AddRef(void) { RET_STD(1, ++di_refs); }
static void di_Release(void) { RET_STD(1, di_refs ? --di_refs : 0); }

static void di_CreateDevice(void)
{
    uint32_t out = ARG(2);
    if (!dev_obj)
        dev_obj = com_new(com_vtable("dinput", "IDirectInputDeviceA", did_methods), 0);
    dev_refs++;
    WD(out, dev_obj);
    DEBUG("IDirectInputA::CreateDevice = 0x%08x", dev_obj);
    RET_STD(4, DI_OK);
}

static void di_GetDeviceStatus(void) { RET_STD(2, DI_OK); }
static void di_Initialize(void) { RET_STD(3, DI_OK); }

static void did_QueryInterface(void)
{
    dev_refs++;
    WD(ARG(2), dev_obj);
    RET_STD(3, DI_OK);
}

static void did_AddRef(void) { RET_STD(1, ++dev_refs); }

static void did_Release(void)
{
    uint32_t r = dev_refs ? --dev_refs : 0;
    if (r == 0) {
        di_acquired = false;
        di_event = 0;
        di_qhead = di_qlen = 0;
        di_state_dx = di_state_dy = 0;
    }
    RET_STD(1, r);
}

static void did_GetCapabilities(void)
{
    uint32_t p = ARG(1);
    uint32_t sz = RD(p);
    if (sz >= 44) {
        memset(MEM_PTR(p) + 4, 0, sz - 4);
        WD(p + 4, 0x01); /* DIDC_ATTACHED */
        WD(p + 8, 2);    /* DIDEVTYPE_MOUSE */
        WD(p + 12, 3);   /* dwAxes */
        WD(p + 16, 3);   /* dwButtons */
    }
    RET_STD(2, DI_OK);
}

static void did_SetProperty(void) { RET_STD(3, DI_OK); }
static void did_GetProperty(void) { RET_STD(3, DI_OK); }

static void did_Acquire(void)
{
    di_acquired = true;
    di_qhead = di_qlen = 0;
    di_state_dx = di_state_dy = 0;
    RET_STD(1, DI_OK);
}

static void did_Unacquire(void)
{
    di_acquired = false;
    di_qhead = di_qlen = 0;
    di_state_dx = di_state_dy = 0;
    RET_STD(1, DI_OK);
}

static void did_SetDataFormat(void) { RET_STD(2, DI_OK); }

static void did_SetEventNotification(void)
{
    di_event = ARG(1);
    DEBUG("IDirectInputDeviceA::SetEventNotification(0x%08x)", di_event);
    RET_STD(2, DI_OK);
}

static void did_SetCooperativeLevel(void) { RET_STD(3, DI_OK); }

static void did_GetDeviceState(void)
{
    uint32_t cb = ARG(1), data = ARG(2);
    memset(MEM_PTR(data), 0, cb);
    if (cb >= 16) {
        WD(data + 0, (uint32_t)di_state_dx);
        WD(data + 4, (uint32_t)di_state_dy);
        di_state_dx = 0;
        di_state_dy = 0;
        WB(data + 12, window_mouse_down(0) ? 0x80u : 0u);
        WB(data + 13, window_mouse_down(1) ? 0x80u : 0u);
        WB(data + 14, window_mouse_down(2) ? 0x80u : 0u);
    }
    RET_STD(3, DI_OK);
}

static void did_GetDeviceData(void)
{
    uint32_t cb = ARG(1), rgdod = ARG(2), pdw_inout = ARG(3), flags = ARG(4);
    bool peek = (flags & 1u) != 0; /* DIGDD_PEEK */
    if (!pdw_inout) {
        RET_STD(5, DI_OK);
        return;
    }
    uint32_t want = RD(pdw_inout);
    uint32_t n = di_qlen < want ? di_qlen : want;
    if (rgdod && cb >= 16) {
        for (uint32_t i = 0; i < n; i++) {
            const DiEvent *ev = &di_queue[(di_qhead + i) % DI_QUEUE_MAX];
            uint32_t dst = rgdod + i * cb;
            WD(dst + 0, ev->ofs);
            WD(dst + 4, ev->data);
            WD(dst + 8, ev->time);
            WD(dst + 12, ev->seq);
        }
    }
    if (!peek) {
        di_qhead = (di_qhead + n) % DI_QUEUE_MAX;
        di_qlen -= n;
    }
    WD(pdw_inout, n);
    RET_STD(5, DI_OK);
}

const NativeExport dinput_exports[] = {
    {"dinput", "DirectInputCreateA", di_DirectInputCreateA},
    {"dinput", "IDirectInputA::QueryInterface", di_QueryInterface},
    {"dinput", "IDirectInputA::AddRef", di_AddRef},
    {"dinput", "IDirectInputA::Release", di_Release},
    {"dinput", "IDirectInputA::CreateDevice", di_CreateDevice},
    {"dinput", "IDirectInputA::GetDeviceStatus", di_GetDeviceStatus},
    {"dinput", "IDirectInputA::Initialize", di_Initialize},
    {"dinput", "IDirectInputDeviceA::QueryInterface", did_QueryInterface},
    {"dinput", "IDirectInputDeviceA::AddRef", did_AddRef},
    {"dinput", "IDirectInputDeviceA::Release", did_Release},
    {"dinput", "IDirectInputDeviceA::GetCapabilities", did_GetCapabilities},
    {"dinput", "IDirectInputDeviceA::GetProperty", did_GetProperty},
    {"dinput", "IDirectInputDeviceA::SetProperty", did_SetProperty},
    {"dinput", "IDirectInputDeviceA::Acquire", did_Acquire},
    {"dinput", "IDirectInputDeviceA::Unacquire", did_Unacquire},
    {"dinput", "IDirectInputDeviceA::GetDeviceState", did_GetDeviceState},
    {"dinput", "IDirectInputDeviceA::GetDeviceData", did_GetDeviceData},
    {"dinput", "IDirectInputDeviceA::SetDataFormat", did_SetDataFormat},
    {"dinput", "IDirectInputDeviceA::SetEventNotification", did_SetEventNotification},
    {"dinput", "IDirectInputDeviceA::SetCooperativeLevel", did_SetCooperativeLevel},
    {NULL, NULL, NULL},
};
