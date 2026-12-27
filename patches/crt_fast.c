/* Native memmove for VC6 CRT memmove (0x0061e860) and memcpy (0x00623470):
 * avoids their unchecked negative-index tail jump tables and speeds up copies. */
#include <string.h>

#include "mod.h"
#include "rt.h"

MOD("crt_fast", NULL)

static void do_memmove(void)
{
    uint32_t dst = ARG(0), src = ARG(1), n = ARG(2);
    if (n)
        memmove(MEM_PTR(dst), MEM_PTR(src), n);
    MOD_RETURN(0, dst);
}

MOD_REPLACE(0061e860) { do_memmove(); }
MOD_REPLACE(00623470) { do_memmove(); }
