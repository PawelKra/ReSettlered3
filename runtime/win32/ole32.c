/* OLE32: COM initialization, GUID generation, and CoCreateInstance for DirectDraw/DirectPlay. */
#include <stdio.h>
#include <string.h>

#include "host.h"
#include "rt.h"

#define S_OK 0u
#define E_NOINTERFACE 0x80004002u
#define CLASS_E_CLASSNOTAVAILABLE 0x80040111u

static const uint8_t CLSID_DirectDraw[16] = {
    0xe0, 0x0e, 0xb7, 0xd7, 0x40, 0x43, 0xcf, 0x11,
    0xb0, 0x63, 0x00, 0x20, 0xaf, 0xc2, 0xcd, 0x35,
};
static const uint8_t CLSID_DirectDrawClipper[16] = {
    0xa0, 0x17, 0x38, 0x59, 0xb3, 0x7d, 0xcf, 0x11,
    0xa2, 0xde, 0x00, 0xaa, 0x00, 0xb9, 0x33, 0x56,
};
static const uint8_t CLSID_DirectPlay[16] = {
    0x20, 0x6d, 0xeb, 0xd1, 0x23, 0x89, 0xd0, 0x11,
    0x9d, 0x97, 0x00, 0xa0, 0xc9, 0x0a, 0x43, 0xcb,
};
static const uint8_t CLSID_DirectPlayLobby[16] = {
    0x10, 0xf8, 0xe8, 0x2f, 0xa5, 0xb2, 0xd0, 0x11,
    0xa7, 0x87, 0x00, 0x00, 0xf8, 0x03, 0xab, 0xfc,
};

uint32_t ddraw_create_dd2(uint32_t iid);
uint32_t ddraw_create_clipper_obj(void);

static void o_CoInitialize(void)
{
    TRACE("CoInitialize(0x%08x)", ARG(0));
    RET_STD(1, S_OK);
}

static void o_CoInitializeEx(void)
{
    TRACE("CoInitializeEx(0x%08x, 0x%x)", ARG(0), ARG(1));
    RET_STD(2, S_OK);
}

static void o_CoUninitialize(void)
{
    TRACE("CoUninitialize()");
    RET_STD(0, 0);
}

static void o_CoCreateGuid(void)
{
    static uint64_t seq = 1;
    uint32_t out = ARG(0);
    uint64_t t = host_time_us() ^ (seq++ * 0x9e3779b97f4a7c15ULL);
    uint64_t u = (t * 0xbf58476d1ce4e5b9ULL) ^ (seq * 0x94d049bb133111ebULL);
    uint8_t b[16];
    memcpy(b, &t, 8);
    memcpy(b + 8, &u, 8);
    b[7] = (uint8_t)((b[7] & 0x0f) | 0x40);
    b[8] = (uint8_t)((b[8] & 0x3f) | 0x80);
    memcpy(MEM_PTR(out), b, 16);
    RET_STD(1, S_OK);
}

/* CoCreateInstance(rclsid, pUnkOuter, dwClsContext, riid, ppv) */
static void o_CoCreateInstance(void)
{
    uint32_t clsid = ARG(0), iid = ARG(3), ppv = ARG(4);
    if (guid_is(clsid, CLSID_DirectDraw)) {
        uint32_t obj = ddraw_create_dd2(iid);
        WD(ppv, obj);
        RET_STD(5, obj ? S_OK : E_NOINTERFACE);
        return;
    }
    if (guid_is(clsid, CLSID_DirectDrawClipper)) {
        uint32_t obj = ddraw_create_clipper_obj();
        WD(ppv, obj);
        RET_STD(5, S_OK);
        return;
    }
    if (guid_is(clsid, CLSID_DirectPlay)) {
        uint32_t obj = dplay_create_dp4(iid);
        WD(ppv, obj);
        RET_STD(5, obj ? S_OK : E_NOINTERFACE);
        return;
    }
    if (guid_is(clsid, CLSID_DirectPlayLobby)) {
        uint32_t obj = dplay_create_lobby2(iid);
        WD(ppv, obj);
        RET_STD(5, obj ? S_OK : E_NOINTERFACE);
        return;
    }
    const uint8_t *g = MEM_PTR(clsid);
    fatal("CoCreateInstance: unknown CLSID %02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x, called from 0x%08x",
          g[3], g[2], g[1], g[0], g[5], g[4], g[7], g[6], g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15], RD(ESP));
}

const NativeExport ole32_exports[] = {
    {"ole32", "CoInitialize", o_CoInitialize},
    {"ole32", "CoInitializeEx", o_CoInitializeEx},
    {"ole32", "CoUninitialize", o_CoUninitialize},
    {"ole32", "CoCreateGuid", o_CoCreateGuid},
    {"ole32", "CoCreateInstance", o_CoCreateInstance},
    {NULL, NULL, NULL},
};
