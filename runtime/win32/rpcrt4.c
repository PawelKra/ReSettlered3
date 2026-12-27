/* RPCRT4: UUID formatting used by S3.EXE. */
#include <stdio.h>

#include "rt.h"

/* UuidToStringA(const UUID *Uuid, unsigned char **StringUuid) */
static void r_UuidToStringA(void)
{
    uint32_t uuid = ARG(0), out = ARG(1);
    if (!uuid || !out) {
        RET_STD(2, 87); /* ERROR_INVALID_PARAMETER */
        return;
    }
    uint32_t d1 = RD(uuid);
    uint16_t d2 = RW(uuid + 4), d3 = RW(uuid + 6);
    const uint8_t *d4 = MEM_PTR(uuid + 8);
    char buf[40];
    snprintf(buf, sizeof buf, "%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             d1, d2, d3, d4[0], d4[1], d4[2], d4[3], d4[4], d4[5], d4[6], d4[7]);
    uint32_t p = heap_alloc(process_heap(), (uint32_t)strlen(buf) + 1, false);
    gstrcpy(p, buf);
    WD(out, p);
    RET_STD(2, 0); /* RPC_S_OK */
}

/* RpcStringFreeA(unsigned char **String) */
static void r_RpcStringFreeA(void)
{
    uint32_t pstr = ARG(0);
    if (pstr && RD(pstr)) {
        heap_free(process_heap(), RD(pstr));
        WD(pstr, 0);
    }
    RET_STD(1, 0);
}

const NativeExport rpcrt4_exports[] = {
    {"rpcrt4", "UuidToStringA", r_UuidToStringA},
    {"rpcrt4", "RpcStringFreeA", r_RpcStringFreeA},
    {NULL, NULL, NULL},
};
