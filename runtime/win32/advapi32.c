/* ADVAPI32: the registry in memory, seeded with what the GOG installer writes (Path
 * is the guest root), and the user name; changes last until the game exits. */
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "patchlist.h"
#include "rt.h"

#define HKEY_CLASSES_ROOT 0x80000000u
#define HKEY_CURRENT_USER 0x80000001u
#define HKEY_LOCAL_MACHINE 0x80000002u
#define HKEY_USERS 0x80000003u

#define REG_SZ 1
#define REG_BINARY 3
#define REG_DWORD 4

#define ERROR_FILE_NOT_FOUND 2
#define ERROR_INVALID_HANDLE 6
#define ERROR_MORE_DATA 234
#define ERROR_NO_MORE_ITEMS 259

typedef struct {
    char *key;                  /* full path, e.g. "HKLM\Software\BlueByte\Settlers4" */
    char *name;                 /* "" for the default value */
    uint32_t type;
    uint8_t *data;
    uint32_t size;
} RegValue;

static RegValue *values;
static size_t nvalues;
static char **keys;             /* keys that exist, values or not */
static size_t nkeys;

static void add_key(const char *key)
{
    for (size_t i = 0; i < nkeys; i++)
        if (!strcasecmp(keys[i], key))
            return;
    keys = realloc(keys, (nkeys + 1) * sizeof *keys);
    keys[nkeys++] = strdup(key);
    /* the parents exist too */
    char *parent = strdup(key), *slash = strrchr(parent, '\\');
    if (slash) {
        *slash = 0;
        add_key(parent);
    }
    free(parent);
}

static bool key_exists(const char *key)
{
    for (size_t i = 0; i < nkeys; i++)
        if (!strcasecmp(keys[i], key))
            return true;
    return false;
}

static RegValue *find_value(const char *key, const char *name)
{
    for (size_t i = 0; i < nvalues; i++)
        if (!strcasecmp(values[i].key, key) && !strcasecmp(values[i].name, name))
            return &values[i];
    return NULL;
}

static void set_value(const char *key, const char *name, uint32_t type, const void *data, uint32_t size)
{
    add_key(key);
    RegValue *v = find_value(key, name);
    if (!v) {
        values = realloc(values, (nvalues + 1) * sizeof *values);
        v = &values[nvalues++];
        v->key = strdup(key);
        v->name = strdup(name);
        v->data = NULL;
    }
    free(v->data);
    v->type = type;
    v->data = malloc(size ? size : 1);
    memcpy(v->data, data, size);
    v->size = size;
}

static void set_dword(const char *key, const char *name, uint32_t d)
{
    uint8_t b[4] = {(uint8_t)d, (uint8_t)(d >> 8), (uint8_t)(d >> 16), (uint8_t)(d >> 24)};
    set_value(key, name, REG_DWORD, b, 4);
}

static void set_string(const char *key, const char *name, const char *s)
{
    set_value(key, name, REG_SZ, s, (uint32_t)strlen(s) + 1);
}

static void reg_load(void)
{
    if (!opt.user_dir)
        return;
    char path[VFS_HOST_MAX];
    snprintf(path, sizeof path, "%s/registry.dat", opt.user_dir);
    FILE *f = fopen(path, "rb");
    if (!f)
        return;
    char magic[4];
    uint32_t count = 0;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "S3RG", 4) || fread(&count, 4, 1, f) != 1 || count > 4096) {
        fclose(f);
        return;
    }
    for (uint32_t i = 0; i < count; i++) {
        uint32_t kl = 0, nl = 0, type = 0, sz = 0;
        if (fread(&kl, 4, 1, f) != 1 || fread(&nl, 4, 1, f) != 1 ||
            fread(&type, 4, 1, f) != 1 || fread(&sz, 4, 1, f) != 1 ||
            kl > 1024 || nl > 1024 || sz > 65536)
            break;
        char *k = malloc(kl + 1), *nm = malloc(nl + 1);
        uint8_t *dat = malloc(sz ? sz : 1);
        bool ok = k && nm && dat && fread(k, 1, kl, f) == kl && fread(nm, 1, nl, f) == nl &&
                  (sz == 0 || fread(dat, 1, sz, f) == sz);
        if (ok) {
            k[kl] = 0;
            nm[nl] = 0;
            set_value(k, nm, type, dat, sz);
        }
        free(k);
        free(nm);
        free(dat);
        if (!ok)
            break;
    }
    fclose(f);
}

static void reg_save(void)
{
    if (!opt.user_dir)
        return;
    char path[VFS_HOST_MAX], tmp[VFS_HOST_MAX];
    snprintf(path, sizeof path, "%s/registry.dat", opt.user_dir);
    snprintf(tmp, sizeof tmp, "%s/registry.dat.tmp", opt.user_dir);
    FILE *f = fopen(tmp, "wb");
    if (!f)
        return;
    uint32_t count = (uint32_t)nvalues;
    fwrite("S3RG", 1, 4, f);
    fwrite(&count, 4, 1, f);
    for (size_t i = 0; i < nvalues; i++) {
        uint32_t kl = (uint32_t)strlen(values[i].key);
        uint32_t nl = (uint32_t)strlen(values[i].name);
        fwrite(&kl, 4, 1, f);
        fwrite(&nl, 4, 1, f);
        fwrite(&values[i].type, 4, 1, f);
        fwrite(&values[i].size, 4, 1, f);
        fwrite(values[i].key, 1, kl, f);
        fwrite(values[i].name, 1, nl, f);
        if (values[i].size)
            fwrite(values[i].data, 1, values[i].size, f);
    }
    fclose(f);
    rename(tmp, path);
}

static int lang_id_from_name(const char *s)
{
    if (!s) return 0;
    if (strstr(s, "German") || strstr(s, "Deutsch") || strstr(s, "de-DE")) return 7;
    if (strstr(s, "French") || strstr(s, "Francais") || strstr(s, "fr-FR")) return 12;
    if (strstr(s, "Spanish") || strstr(s, "Espanol") || strstr(s, "es-ES")) return 10;
    if (strstr(s, "Italian") || strstr(s, "Italiano") || strstr(s, "it-IT")) return 16;
    if (strstr(s, "Polish") || strstr(s, "Polski") || strstr(s, "pl-PL")) return 21;
    if (strstr(s, "Korean") || strstr(s, "ko-KR")) return 18;
    if (strstr(s, "Japanese") || strstr(s, "ja-JP")) return 17;
    if (strstr(s, "English") || strstr(s, "en-US") || strstr(s, "en-GB")) return 9;
    return 0;
}

static const char *lang_name_for_id(int id)
{
    switch (id) {
    case 7:  return "Deutsch";
    case 9:  return "English";
    case 10: return "Espanol";
    case 12: return "Francais";
    case 16: return "Italiano";
    case 17: return "Japanese";
    case 18: return "Korean";
    case 21: return "Polski";
    default: return "Custom";
    }
}

/* Auto-detect Settlers III language from settings.ini override, GOG regs.cmd, or goggame-*.info */
int advapi32_detect_language(void)
{
    int cfg = settings_get(SET_LANGUAGE, 0);
    if (cfg > 0)
        return cfg;
    if (!opt.game_dir || !opt.game_dir[0])
        return 9;

    /* 1. Parse GOG regs.cmd if present: /v "Language" /t REG_DWORD /d <N> */
    char path[VFS_HOST_MAX];
    snprintf(path, sizeof path, "%s/regs.cmd", opt.game_dir);
    FILE *f = fopen(path, "rb");
    if (f) {
        char line[512];
        while (fgets(line, sizeof line, f)) {
            if (strstr(line, "\"Language\"") && strstr(line, "REG_DWORD")) {
                const char *d = strstr(line, "/d ");
                if (d) {
                    int v = atoi(d + 3);
                    if (v > 0 && v < 64) {
                        fclose(f);
                        return v;
                    }
                }
            }
        }
        fclose(f);
    }

    /* 2. Inspect goggame-*.info ("language": "German" / "Polish" / etc.) */
    DIR *dir = opendir(opt.game_dir);
    if (dir) {
        for (struct dirent *e; (e = readdir(dir));) {
            size_t len = strlen(e->d_name);
            if (strncasecmp(e->d_name, "goggame-", 8) == 0 && len > 5 &&
                strcasecmp(e->d_name + len - 5, ".info") == 0) {
                snprintf(path, sizeof path, "%s/%s", opt.game_dir, e->d_name);
                FILE *gf = fopen(path, "rb");
                if (gf) {
                    char buf[2048];
                    size_t n = fread(buf, 1, sizeof buf - 1, gf);
                    buf[n] = 0;
                    fclose(gf);
                    const char *lp = strstr(buf, "\"language\"");
                    if (lp) {
                        int v = lang_id_from_name(lp);
                        if (v > 0) {
                            closedir(dir);
                            return v;
                        }
                    }
                }
            }
        }
        closedir(dir);
    }
    return 9;
}

static void seed(void)
{
    static bool done;
    if (done)
        return;
    done = true;
    int detected_lang = advapi32_detect_language();
    const char *gen = "HKLM\\Software\\BlueByte\\Siedler3\\1.0\\General";
    set_string(gen, "SingleNumber",
               "0497-2584-2194-4356-23360497-2584-2194-4356-23360497-2584-2194-4356-23360497-2584-2194-4356-2336");
    set_dword(gen, "Resolution", 2); /* 0=640x480, 1=800x600, 2=1024x768 */
    set_dword(gen, "NoAlpha", 0);
    set_dword(gen, "FogSpeed", 1);
    set_dword(gen, "GDIMouse", 1);
    set_dword(gen, "WaitVBlank", 1);
    set_dword(gen, "ScrollMode", 0);
    set_dword(gen, "ScrollSpeed", 5);
    set_dword(gen, "SoundFormat", 1);
    set_dword(gen, "CDAudio", 2);
    set_dword(gen, "VideoFormat", 1);
    set_dword(gen, "MessageLevel", 9);
    set_dword(gen, "Intro", 1);
    set_dword(gen, "Language", (uint32_t)detected_lang);
    set_dword(gen, "Tips&Tricks", 1);
    set_dword(gen, "Plus", 1);
    set_dword(gen, "ClanFlag", 0);
    set_dword(gen, "Mission", 1);
    set_string(gen, "Font", "MS Sans Serif");
    set_dword(gen, "FontSize", 15);
    static const uint8_t campaigns[] = {
        0x20, 0x72, 0xd5, 0x87, 0x23, 0x9c, 0xbf, 0xaa, 0xb1, 0x14, 0x78, 0x5c, 0xd2, 0xf9, 0x5b, 0x63, 0x13,
        0x57, 0x37, 0x5b, 0x7a, 0x65, 0x7b, 0x3d, 0x7b, 0x3b, 0x48, 0x62, 0xfa, 0xa0, 0x77, 0x6c, 0x56, 0x7a,
        0x43, 0x1a, 0x81, 0x91, 0x32, 0xa4, 0xdf, 0xfb, 0x53, 0x70, 0xe2, 0x48, 0x2b, 0xed, 0x1b, 0x87, 0x31,
        0xb1, 0xd1, 0x00,
    };
    static const uint8_t campaigns_plus[] = {
        0xc2, 0x43, 0xd4, 0xd6, 0x2c, 0x17, 0xa2, 0x80, 0xe4, 0xd1, 0x56, 0x8b, 0xa1, 0x94, 0x17, 0x72, 0xd9,
        0x5b, 0x9d, 0x40, 0x04, 0x23, 0xcd, 0x69, 0x74, 0x1a, 0x0b, 0xcc, 0xf4, 0xc5, 0xc6, 0xc6, 0xb8, 0xe1,
        0x60, 0xd8, 0xb5, 0xee, 0x16, 0x73, 0x0c, 0x63, 0x59, 0x75, 0xb3, 0xb7, 0xe5, 0x2c, 0xd2, 0xdb, 0xbd,
        0xb7, 0x20, 0x00,
    };
    set_value(gen, "Campaigns", REG_BINARY, campaigns, sizeof campaigns);
    set_value(gen, "CampaignsPlus", REG_BINARY, campaigns_plus, sizeof campaigns_plus);
    set_dword(gen, "Newbie", 0);
    set_dword(gen, "Gold", 1);
    set_dword(gen, "BuildHelp", 1);
    set_string(gen, "Playername", "Player");
    set_dword(gen, "GameZoneSelection", 511);
    set_dword(gen, "FirstLogon", 1);
    set_dword(gen, "BannerId", 0);
    set_dword(gen, "BannerSubId", 0);

    const char *ap = "HKLM\\Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\s3.exe";
    set_string(ap, "Path", GUEST_ROOT "\\");
    set_string(ap, "", GUEST_ROOT "\\s3.exe");
    set_string("HKLM\\Software\\BlueByte\\Siedler3\\1.0\\Patches", "convert", "0");
    set_dword("HKCR\\CLSID\\{0e9f8400-d9a5-11cf-8f4d00804880b189}", "Seed", 0);
    reg_load();
    int override_lang = settings_get(SET_LANGUAGE, 0);
    if (override_lang > 0) {
        set_dword(gen, "Language", (uint32_t)override_lang);
        rt_log("language: %d (%s, override)", override_lang, lang_name_for_id(override_lang));
    } else {
        RegValue *lv = find_value(gen, "Language");
        int active_lang = (lv && lv->size >= 4) ? (int)lv->data[0] : detected_lang;
        rt_log("language: %d (%s)", active_lang, lang_name_for_id(active_lang));
    }
}

#define KEY_HANDLE_BASE 0x00002000u
#define MAX_KEYS 256
static char *open_keys[MAX_KEYS];

static const char *key_path(uint32_t h)
{
    switch (h) {
    case HKEY_CLASSES_ROOT: return "HKCR";
    case HKEY_CURRENT_USER: return "HKCU";
    case HKEY_LOCAL_MACHINE: return "HKLM";
    case HKEY_USERS: return "HKU";
    }
    uint32_t i = (h - KEY_HANDLE_BASE) / 4;
    if (h < KEY_HANDLE_BASE || (h - KEY_HANDLE_BASE) % 4 || i >= MAX_KEYS)
        return NULL;
    return open_keys[i];
}

/* parent\sub without leading, trailing or doubled backslashes */
static void join(char *out, size_t n, const char *parent, const char *sub)
{
    snprintf(out, n, "%s", parent);
    size_t o = strlen(out);
    bool sep = false;
    for (const char *p = sub ? sub : ""; *p && o + 2 < n; p++) {
        if (*p == '\\') {
            sep = true;
            continue;
        }
        if (sep || p == sub) {
            out[o++] = '\\';
            sep = false;
        }
        out[o++] = *p;
    }
    out[o] = 0;
}

static uint32_t open_key(const char *path)
{
    for (uint32_t i = 0; i < MAX_KEYS; i++)
        if (!open_keys[i]) {
            open_keys[i] = strdup(path);
            return KEY_HANDLE_BASE + 4 * i;
        }
    fatal("more than %d open registry keys", MAX_KEYS);
}

static void a_RegOpenKeyExA(void)
{
    seed();
    uint32_t parent = ARG(0), sub = ARG(1), out = ARG(4);
    const char *pp = key_path(parent);
    if (!pp) {
        RET_STD(5, ERROR_INVALID_HANDLE);
        return;
    }
    char path[512];
    join(path, sizeof path, pp, sub ? gstr(sub) : NULL);
    bool ok = key_exists(path) || !strchr(path, '\\');
    TRACE("RegOpenKeyExA(\"%s\") = %s", path, ok ? "ok" : "not found");
    if (!ok) {
        RET_STD(5, ERROR_FILE_NOT_FOUND);
        return;
    }
    WD(out, open_key(path));
    RET_STD(5, 0);
}

static void a_RegCreateKeyExA(void)
{
    seed();
    uint32_t parent = ARG(0), sub = ARG(1), out = ARG(7), disp = ARG(8);
    const char *pp = key_path(parent);
    if (!pp) {
        RET_STD(9, ERROR_INVALID_HANDLE);
        return;
    }
    char path[512];
    join(path, sizeof path, pp, sub ? gstr(sub) : NULL);
    bool existed = key_exists(path);
    add_key(path);
    TRACE("RegCreateKeyExA(\"%s\") %s", path, existed ? "opened" : "created");
    WD(out, open_key(path));
    if (disp)
        WD(disp, existed ? 2 : 1);  /* REG_OPENED_EXISTING_KEY, REG_CREATED_NEW_KEY */
    RET_STD(9, 0);
}

static void a_RegCloseKey(void)
{
    uint32_t h = ARG(0), i = (h - KEY_HANDLE_BASE) / 4;
    if (h >= KEY_HANDLE_BASE && i < MAX_KEYS && open_keys[i]) {
        free(open_keys[i]);
        open_keys[i] = NULL;
    }
    RET_STD(1, 0);
}

static void a_RegQueryValueExA(void)
{
    uint32_t h = ARG(0), name = ARG(1), type = ARG(3), data = ARG(4), cb = ARG(5);
    const char *path = key_path(h);
    if (!path) {
        RET_STD(6, ERROR_INVALID_HANDLE);
        return;
    }
    const char *n = name ? gstr(name) : "";
    RegValue *v = find_value(path, n);
    TRACE("RegQueryValueExA(\"%s\", \"%s\") = %s", path, n, v ? "found" : "not found");
    if (!v) {
        RET_STD(6, ERROR_FILE_NOT_FOUND);
        return;
    }
    if (type)
        WD(type, v->type);
    uint32_t room = cb ? RD(cb) : 0;
    if (cb)
        WD(cb, v->size);
    if (!data) {
        RET_STD(6, 0);
        return;
    }
    if (room < v->size) {
        RET_STD(6, ERROR_MORE_DATA);
        return;
    }
    memcpy(MEM_PTR(data), v->data, v->size);
    RET_STD(6, 0);
}

static void a_RegSetValueExA(void)
{
    uint32_t h = ARG(0), name = ARG(1), type = ARG(3), data = ARG(4), cb = ARG(5);
    const char *path = key_path(h);
    if (!path) {
        RET_STD(6, ERROR_INVALID_HANDLE);
        return;
    }
    const char *n = name ? gstr(name) : "";
    if (type == REG_DWORD && cb >= 4)
        DEBUG("RegSetValueExA(\"%s\", \"%s\", DWORD=0x%08x)", path, n, RD(data));
    else
        TRACE("RegSetValueExA(\"%s\", \"%s\", type %u, %u bytes)", path, n, type, cb);
    set_value(path, n, type, MEM_PTR(data), cb);
    reg_save();
    RET_STD(6, 0);
}

static void a_GetUserNameA(void)
{
    /* a fixed name: the host's user name is none of the game's business */
    static const char name[] = "Player";
    uint32_t buf = ARG(0), size = ARG(1);
    uint32_t room = RD(size);
    WD(size, sizeof name);
    if (room < sizeof name) {
        win_set_last_error(122);    /* ERROR_INSUFFICIENT_BUFFER */
        RET_STD(2, 0);
        return;
    }
    gstrcpy(buf, name);
    RET_STD(2, 1);
}

/* Direct child subkey name of parent, or NULL if k is not a direct child */
static const char *direct_child(const char *parent, const char *k)
{
    size_t pl = strlen(parent);
    if (strncasecmp(k, parent, pl) || k[pl] != '\\')
        return NULL;
    const char *sub = k + pl + 1;
    return strchr(sub, '\\') ? NULL : sub;
}

/* RegQueryInfoKeyA(hKey, lpClass, lpcchClass, lpReserved, lpcSubKeys, lpcbMaxSubKeyLen,
 * lpcbMaxClassLen, lpcValues, lpcbMaxValueNameLen, lpcbMaxValueLen, lpcbSecurityDescriptor,
 * lpftLastWriteTime) */
static void a_RegQueryInfoKeyA(void)
{
    uint32_t h = ARG(0);
    const char *path = key_path(h);
    if (!path) {
        RET_STD(12, ERROR_INVALID_HANDLE);
        return;
    }
    uint32_t nsub = 0, max_sub = 0, nval = 0, max_vname = 0, max_vdata = 0;
    for (size_t i = 0; i < nkeys; i++) {
        const char *c = direct_child(path, keys[i]);
        if (c) {
            nsub++;
            uint32_t l = (uint32_t)strlen(c);
            if (l > max_sub) max_sub = l;
        }
    }
    for (size_t i = 0; i < nvalues; i++) {
        if (!strcasecmp(values[i].key, path)) {
            nval++;
            uint32_t l = (uint32_t)strlen(values[i].name);
            if (l > max_vname) max_vname = l;
            if (values[i].size > max_vdata) max_vdata = values[i].size;
        }
    }
    if (ARG(2)) WD(ARG(2), 0);
    if (ARG(4)) WD(ARG(4), nsub);
    if (ARG(5)) WD(ARG(5), max_sub);
    if (ARG(6)) WD(ARG(6), 0);
    if (ARG(7)) WD(ARG(7), nval);
    if (ARG(8)) WD(ARG(8), max_vname);
    if (ARG(9)) WD(ARG(9), max_vdata);
    if (ARG(10)) WD(ARG(10), 0);
    if (ARG(11)) memset(MEM_PTR(ARG(11)), 0, 8);
    TRACE("RegQueryInfoKeyA(\"%s\") sub=%u val=%u", path, nsub, nval);
    RET_STD(12, 0);
}

/* RegEnumKeyExA(hKey, dwIndex, lpName, lpcchName, lpReserved, lpClass, lpcchClass, lpftLastWriteTime) */
static void a_RegEnumKeyExA(void)
{
    const char *path = key_path(ARG(0));
    if (!path) {
        RET_STD(8, ERROR_INVALID_HANDLE);
        return;
    }
    uint32_t idx = ARG(1), name_buf = ARG(2), name_len = ARG(3);
    uint32_t seen = 0;
    for (size_t i = 0; i < nkeys; i++) {
        const char *c = direct_child(path, keys[i]);
        if (!c) continue;
        if (seen++ == idx) {
            uint32_t l = (uint32_t)strlen(c);
            uint32_t cap = RD(name_len);
            if (cap <= l) {
                WD(name_len, l);
                RET_STD(8, ERROR_MORE_DATA);
                return;
            }
            memcpy(MEM_PTR(name_buf), c, l + 1);
            WD(name_len, l);
            if (ARG(6)) WD(ARG(6), 0);
            if (ARG(7)) memset(MEM_PTR(ARG(7)), 0, 8);
            RET_STD(8, 0);
            return;
        }
    }
    RET_STD(8, ERROR_NO_MORE_ITEMS);
}

/* RegEnumValueA(hKey, dwIndex, lpValueName, lpcchValueName, lpReserved, lpType, lpData, lpcbData) */
static void a_RegEnumValueA(void)
{
    const char *path = key_path(ARG(0));
    if (!path) {
        RET_STD(8, ERROR_INVALID_HANDLE);
        return;
    }
    uint32_t idx = ARG(1), name_buf = ARG(2), name_len = ARG(3);
    uint32_t type = ARG(5), data = ARG(6), cb = ARG(7);
    uint32_t seen = 0;
    for (size_t i = 0; i < nvalues; i++) {
        if (strcasecmp(values[i].key, path)) continue;
        if (seen++ == idx) {
            uint32_t nl = (uint32_t)strlen(values[i].name);
            if (RD(name_len) <= nl) {
                WD(name_len, nl);
                RET_STD(8, ERROR_MORE_DATA);
                return;
            }
            memcpy(MEM_PTR(name_buf), values[i].name, nl + 1);
            WD(name_len, nl);
            if (type) WD(type, values[i].type);
            if (cb) {
                uint32_t room = RD(cb);
                WD(cb, values[i].size);
                if (data) {
                    if (room < values[i].size) {
                        RET_STD(8, ERROR_MORE_DATA);
                        return;
                    }
                    memcpy(MEM_PTR(data), values[i].data, values[i].size);
                }
            }
            RET_STD(8, 0);
            return;
        }
    }
    RET_STD(8, ERROR_NO_MORE_ITEMS);
}

static void a_RegDeleteKeyA(void)
{
    const char *pp = key_path(ARG(0));
    if (!pp) {
        RET_STD(2, ERROR_INVALID_HANDLE);
        return;
    }
    char path[512];
    join(path, sizeof path, pp, ARG(1) ? gstr(ARG(1)) : NULL);
    TRACE("RegDeleteKeyA(\"%s\")", path);
    RET_STD(2, 0);
}

const NativeExport advapi32_exports[] = {
    {"advapi32", "RegOpenKeyExA", a_RegOpenKeyExA},
    {"advapi32", "RegCreateKeyExA", a_RegCreateKeyExA},
    {"advapi32", "RegCloseKey", a_RegCloseKey},
    {"advapi32", "RegQueryValueExA", a_RegQueryValueExA},
    {"advapi32", "RegSetValueExA", a_RegSetValueExA},
    {"advapi32", "RegQueryInfoKeyA", a_RegQueryInfoKeyA},
    {"advapi32", "RegEnumKeyExA", a_RegEnumKeyExA},
    {"advapi32", "RegEnumValueA", a_RegEnumValueA},
    {"advapi32", "RegDeleteKeyA", a_RegDeleteKeyA},
    {"advapi32", "GetUserNameA", a_GetUserNameA},
    {NULL, NULL, NULL},
};
