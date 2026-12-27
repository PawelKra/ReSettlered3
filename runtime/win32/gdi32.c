/* GDI32: bitmaps, DCs and the text GuiEngine2 writes into DirectDraw surfaces.
 * Bitmaps keep 0x00RRGGBB, so GetPixel returns exact colours (GfxEngine's masks). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_truetype.h"
#pragma GCC diagnostic pop

#ifdef HAVE_FREETYPE
#include <ft2build.h>
#include FT_FREETYPE_H
#endif

#include "rt.h"

extern const unsigned char font_sans_regular[], font_sans_bold[];
extern const unsigned long font_sans_regular_size, font_sans_bold_size;

enum { G_FREE, G_BITMAP, G_DC, G_FONT, G_PEN, G_BRUSH, G_RGN };
enum { DC_MEMORY, DC_SURFACE, DC_WINDOW };
enum { CP_1252, CP_1250, CP_1251, CP_COUNT };

typedef struct {
    int kind;
    /* G_BITMAP */
    int w, h;
    int dib_bpp;                /* 0 for 32-bit 0x00RRGGBB; 16/24/32 for CreateDIBSection */
    uint32_t dib_stride;
    bool dib_bottom_up;
    uint32_t bits;              /* guest memory */
    /* G_DC */
    int target;
    uint32_t bitmap;            /* DC_MEMORY: selected bitmap, or the 1x1 default */
    uint32_t pixels, pitch;     /* DC_SURFACE: RGB565 pixels of the surface */
    int sw, sh;
    bool keyed;                 /* DC_SURFACE: surface has a source colour key */
    uint32_t hwnd;              /* DC_WINDOW */
    uint32_t font, pen, brush, rgn, text_color, bk_color, bk_mode, text_align;
    bool has_clip;
    int clip_rect[4];
    int cur_x, cur_y;
    /* G_FONT */
    int height, weight, quality;
    int codepage;               /* CP_1252, CP_1250 or CP_1251, from the charset */
    bool italic, underline;
    float scale, em_px;
    int ascent, descent;
    /* G_PEN / G_BRUSH */
    uint32_t color;
    int pen_style, pen_width;
    /* G_RGN */
    int rgn_rect[4];
} GdiObject;

#define MAX_GDI 1024
#define GDI_BASE 0x00300010u
static GdiObject gdi[MAX_GDI];
static uint32_t default_bitmap, system_font, default_pen, default_brush;

static const char *const kind_name[] = {"free", "bitmap", "DC", "font", "pen", "brush", "region"};

static uint32_t gdi_new(int kind)
{
    for (uint32_t i = 0; i < MAX_GDI; i++)
        if (gdi[i].kind == G_FREE) {
            gdi[i] = (GdiObject){.kind = kind};
            return GDI_BASE + 4 * i;
        }
    fatal("more than %d GDI objects", MAX_GDI);
}

static int gdi_kind(uint32_t h)
{
    uint32_t i = (h - GDI_BASE) / 4;
    return h >= GDI_BASE && (h - GDI_BASE) % 4 == 0 && i < MAX_GDI ? gdi[i].kind : G_FREE;
}

static GdiObject *gdi_get(uint32_t h, int kind, const char *fn)
{
    if (gdi_kind(h) != kind)
        fatal("%s: 0x%08x is not a GDI %s, called from 0x%08x", fn, h, kind_name[kind], RD(ESP));
    return &gdi[(h - GDI_BASE) / 4];
}

static uint32_t new_bitmap(int w, int h)
{
    uint32_t hb = gdi_new(G_BITMAP);
    GdiObject *b = gdi_get(hb, G_BITMAP, "bitmap");
    b->w = w;
    b->h = h;
    b->bits = heap_alloc(process_heap(), (uint32_t)(w * h * 4), true);
    if (!b->bits)
        fatal("out of guest memory for a %dx%d bitmap", w, h);
    return hb;
}

/* A DIB (BITMAPINFOHEADER, color table, bits) as a new device-dependent
 * bitmap: what LoadBitmapA makes of an RT_BITMAP resource. */
uint32_t gdi_bitmap_from_dib(uint32_t bi)
{
    uint32_t hsize = RD(bi);
    int32_t w = (int32_t)RD(bi + 4), h = (int32_t)RD(bi + 8);
    uint16_t bpp = RW(bi + 14);
    uint32_t compression = RD(bi + 16), used = RD(bi + 32);
    if (hsize < 40 || w <= 0 || h == 0 || compression != 0)
        fatal("bitmap: header %u, %dx%d, compression %u", hsize, w, h, compression);
    bool topdown = h < 0;
    if (topdown)
        h = -h;
    uint32_t ncolors = bpp <= 8 ? (used ? used : 1u << bpp) : 0;
    uint32_t colors = bi + hsize, data = colors + 4 * ncolors;
    uint32_t stride = (((uint32_t)w * bpp + 31) / 32) * 4;
    uint32_t hb = new_bitmap(w, h);
    GdiObject *b = gdi_get(hb, G_BITMAP, "bitmap");
    for (int y = 0; y < h; y++) {
        uint32_t row = data + stride * (uint32_t)(topdown ? y : h - 1 - y);
        for (int x = 0; x < w; x++) {
            uint32_t rgb;
            if (bpp <= 8) {
                uint32_t bit = (uint32_t)x * bpp;
                uint32_t idx = (RB(row + bit / 8) >> (8 - bpp - bit % 8)) & ((1u << bpp) - 1);
                rgb = RD(colors + 4 * idx) & 0xffffff;          /* RGBQUAD is B, G, R */
            } else if (bpp == 24) {
                uint32_t p = row + 3 * (uint32_t)x;
                rgb = RB(p) | (uint32_t)RB(p + 1) << 8 | (uint32_t)RB(p + 2) << 16;
            } else if (bpp == 32) {
                rgb = RD(row + 4 * (uint32_t)x) & 0xffffff;
            } else {
                fatal("bitmap with %u bits per pixel", bpp);
            }
            WD(b->bits + 4 * (uint32_t)(y * w + x), rgb);
        }
    }
    return hb;
}

static const stbtt_fontinfo *font_face(const GdiObject *f, int *k);

static int face_ascent[2], face_descent[2], face_em[2];

static void init_font_metrics(GdiObject *f)
{
    int k;
    const stbtt_fontinfo *fi = font_face(f, &k);
    int h = f->height ? f->height : -14;
    f->scale = h < 0 ? stbtt_ScaleForMappingEmToPixels(fi, (float)-h) : stbtt_ScaleForPixelHeight(fi, (float)h);
    f->em_px = h < 0 ? (float)-h : (float)h * (float)face_em[k] / (float)(face_ascent[k] - face_descent[k]);
    int asc, desc, gap;
    stbtt_GetFontVMetrics(fi, &asc, &desc, &gap);
    f->ascent = (int)lroundf(asc * f->scale);
    f->descent = (int)lroundf(-desc * f->scale);
}

static uint32_t new_dc(int target)
{
    if (!system_font) {
        system_font = gdi_new(G_FONT);
        GdiObject *f = gdi_get(system_font, G_FONT, "font");
        f->height = 16;
        f->weight = 400;
        init_font_metrics(f);
    }
    if (!default_pen) {
        default_pen = gdi_new(G_PEN);
        gdi_get(default_pen, G_PEN, "pen")->color = 0;
    }
    if (!default_brush) {
        default_brush = gdi_new(G_BRUSH);
        gdi_get(default_brush, G_BRUSH, "brush")->color = 0xffffff;
    }
    uint32_t hdc = gdi_new(G_DC);
    GdiObject *dc = gdi_get(hdc, G_DC, "DC");
    dc->target = target;
    dc->font = system_font;
    dc->pen = default_pen;
    dc->brush = default_brush;
    dc->bk_color = 0xffffff;
    dc->bk_mode = 2;            /* OPAQUE */
    return hdc;
}

/* A DC drawing into an RGB565 DirectDraw surface (GetDC of a surface) */
uint32_t gdi_surface_dc(uint32_t pixels, uint32_t pitch, int w, int h, bool keyed)
{
    uint32_t hdc = new_dc(DC_SURFACE);
    GdiObject *dc = gdi_get(hdc, G_DC, "DC");
    dc->pixels = pixels;
    dc->pitch = pitch;
    dc->sw = w;
    dc->sh = h;
    dc->keyed = keyed;
    return hdc;
}

/* False if hdc is not a DC of that surface (ReleaseDC of a surface) */
bool gdi_release_surface_dc(uint32_t hdc, uint32_t pixels)
{
    if (gdi_kind(hdc) != G_DC)
        return false;
    GdiObject *dc = &gdi[(hdc - GDI_BASE) / 4];
    if (dc->target != DC_SURFACE || dc->pixels != pixels)
        return false;
    dc->kind = G_FREE;
    return true;
}

/* The pixels a DC draws into */
typedef struct {
    uint32_t base, pitch;
    int w, h, bpp;              /* bpp 32 (0x00RRGGBB), 24 (BGR), or 16 (RGB565) */
    bool bottom_up;
} Target;

static Target dc_target(GdiObject *dc, const char *fn)
{
    if (dc->target == DC_SURFACE)
        return (Target){dc->pixels, dc->pitch, dc->sw, dc->sh, 16, false};
    if (dc->target == DC_MEMORY) {
        GdiObject *b = gdi_get(dc->bitmap, G_BITMAP, fn);
        if (b->dib_bpp)
            return (Target){b->bits, b->dib_stride, b->w, b->h, b->dib_bpp, b->dib_bottom_up};
        return (Target){b->bits, (uint32_t)b->w * 4, b->w, b->h, 32, false};
    }
    fatal("%s into a window DC, called from 0x%08x", fn, RD(ESP));
}

static uint32_t row_addr(const Target *t, int y)
{
    int ry = t->bottom_up ? (t->h - 1 - y) : y;
    return t->base + (uint32_t)ry * t->pitch;
}

static uint32_t get_rgb(const Target *t, int x, int y)
{
    uint32_t row = row_addr(t, y);
    if (t->bpp == 1) {
        uint8_t byte = RB(row + (uint32_t)(x >> 3));
        return (byte & (0x80u >> (x & 7))) ? 0xffffffu : 0u;
    }
    if (t->bpp == 8) {
        uint8_t v = RB(row + (uint32_t)x);
        return (uint32_t)v | ((uint32_t)v << 8) | ((uint32_t)v << 16);
    }
    if (t->bpp == 32)
        return RD(row + 4 * (uint32_t)x);
    if (t->bpp == 24) {
        uint32_t p = row + 3 * (uint32_t)x;
        return RB(p) | (uint32_t)RB(p + 1) << 8 | (uint32_t)RB(p + 2) << 16;
    }
    uint32_t p = RW(row + 2 * (uint32_t)x);
    uint32_t r = p >> 11 & 31, g = p >> 5 & 63, b = p & 31;
    return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}

static void put_rgb(const Target *t, int x, int y, uint32_t rgb)
{
    uint32_t row = row_addr(t, y);
    if (t->bpp == 1) {
        uint32_t addr = row + (uint32_t)(x >> 3);
        uint8_t bit = (uint8_t)(0x80u >> (x & 7));
        uint8_t byte = RB(addr);
        if (rgb & 0xffffffu)
            byte |= bit;
        else
            byte &= (uint8_t)~bit;
        WB(addr, byte);
    } else if (t->bpp == 8) {
        WB(row + (uint32_t)x, (uint8_t)(rgb & 0xff));
    } else if (t->bpp == 32) {
        WD(row + 4 * (uint32_t)x, rgb & 0xffffff);
    } else if (t->bpp == 24) {
        uint32_t p = row + 3 * (uint32_t)x;
        WB(p, (uint8_t)(rgb & 0xff));
        WB(p + 1, (uint8_t)(rgb >> 8 & 0xff));
        WB(p + 2, (uint8_t)(rgb >> 16 & 0xff));
    } else {
        uint32_t r = (rgb >> 16) & 0xff, g = (rgb >> 8) & 0xff, b = rgb & 0xff;
        WW(row + 2 * (uint32_t)x,
           (uint16_t)(((r * 31 + 127) / 255) << 11 | ((g * 63 + 127) / 255) << 5 | ((b * 31 + 127) / 255)));
    }
}

/* Gamma-aware alpha blend (gamma 1.4): keeps dark-on-olive button text punchy
 * while preserving bright-on-stone luminance on 16-bit RGB565 surfaces. */
static uint16_t gamma_to_lin[256];
static uint8_t gamma_to_srgb[4096];
static bool gamma_ready;

static void init_gamma_lut(void)
{
    if (gamma_ready)
        return;
    for (int i = 0; i < 256; i++)
        gamma_to_lin[i] = (uint16_t)lround(pow((double)i / 255.0, 1.4) * 4095.0);
    for (int i = 0; i < 4096; i++)
        gamma_to_srgb[i] = (uint8_t)lround(pow((double)i / 4095.0, 1.0 / 1.4) * 255.0);
    gamma_ready = true;
}

static uint32_t blend_rgb(uint32_t bgc, uint32_t fg, int a)
{
    if (a >= 255)
        return fg;
    if (!gamma_ready)
        init_gamma_lut();
    uint32_t out = 0;
    for (int sh = 0; sh < 24; sh += 8) {
        int fl = gamma_to_lin[fg >> sh & 0xff];
        int bl = gamma_to_lin[bgc >> sh & 0xff];
        int ml = (fl * a + bl * (255 - a) + 127) / 255;
        out |= (uint32_t)gamma_to_srgb[ml] << sh;
    }
    return out;
}

/* COLORREF is 0x00BBGGRR */
static uint32_t colorref_rgb(uint32_t c) { return (c & 0xff) << 16 | (c & 0xff00) | (c >> 16 & 0xff); }

/* CreateCompatibleDC(dc): a memory DC with a 1x1 bitmap selected */
static void g_CreateCompatibleDC(void)
{
    if (ARG(0) && gdi_kind(ARG(0)) != G_DC)
        fatal("CreateCompatibleDC of 0x%08x, called from 0x%08x", ARG(0), RD(ESP));
    if (!default_bitmap)
        default_bitmap = new_bitmap(1, 1);
    uint32_t hdc = new_dc(DC_MEMORY);
    gdi_get(hdc, G_DC, "CreateCompatibleDC")->bitmap = default_bitmap;
    RET_STD(1, hdc);
}

static void g_DeleteDC(void)
{
    GdiObject *dc = gdi_get(ARG(0), G_DC, "DeleteDC");
    if (dc->target != DC_MEMORY)
        fatal("DeleteDC of a DC from GetDC, called from 0x%08x", RD(ESP));
    dc->kind = G_FREE;
    RET_STD(1, 1);
}

/* GetDC(hwnd): a DC of a window, or of the screen for NULL. The game only
 * queries these (GetDeviceCaps, font creation); drawing into one stops. */
static void u_GetDC(void)
{
    uint32_t hdc = new_dc(DC_WINDOW);
    gdi_get(hdc, G_DC, "GetDC")->hwnd = ARG(0);
    RET_STD(1, hdc);
}

static void u_ReleaseDC(void)
{
    GdiObject *dc = gdi_get(ARG(1), G_DC, "ReleaseDC");
    if (dc->target != DC_WINDOW)
        fatal("ReleaseDC of a DC not from GetDC, called from 0x%08x", RD(ESP));
    dc->kind = G_FREE;
    RET_STD(2, 1);
}

/* GetDeviceCaps(dc, index): a 96 dpi screen in the 16-bit display mode */
static void g_GetDeviceCaps(void)
{
    gdi_get(ARG(0), G_DC, "GetDeviceCaps");
    uint32_t v;
    switch (ARG(1)) {
    case 12: v = 16; break;             /* BITSPIXEL */
    case 14: v = 1; break;              /* PLANES */
    case 88:                            /* LOGPIXELSX */
    case 90: v = 96; break;             /* LOGPIXELSY */
    default: fatal("GetDeviceCaps(%u), called from 0x%08x", ARG(1), RD(ESP));
    }
    RET_STD(2, v);
}

static void g_SetBkMode(void)
{
    GdiObject *dc = gdi_get(ARG(0), G_DC, "SetBkMode");
    if (ARG(1) != 1 && ARG(1) != 2)
        fatal("SetBkMode(%u), called from 0x%08x", ARG(1), RD(ESP));
    uint32_t old = dc->bk_mode;
    dc->bk_mode = ARG(1);
    RET_STD(2, old);
}

static void g_SetTextColor(void)
{
    GdiObject *dc = gdi_get(ARG(0), G_DC, "SetTextColor");
    uint32_t old = dc->text_color;
    dc->text_color = ARG(1) & 0xffffff;
    RET_STD(2, old);
}

static void g_SetTextAlign(void)
{
    GdiObject *dc = gdi_get(ARG(0), G_DC, "SetTextAlign");
    /* TA_UPDATECP (1) moves a current position nobody else uses */
    if (ARG(1) & ~(uint32_t)(2 | 6 | 8 | 24))
        fatal("SetTextAlign(0x%x), called from 0x%08x", ARG(1), RD(ESP));
    uint32_t old = dc->text_align;
    dc->text_align = ARG(1);
    RET_STD(2, old);
}

static void g_CreateCompatibleBitmap(void)
{
    gdi_get(ARG(0), G_DC, "CreateCompatibleBitmap");
    int w = (int)ARG(1), h = (int)ARG(2);
    if (w <= 0 || h <= 0)
        fatal("CreateCompatibleBitmap(%d, %d), called from 0x%08x", w, h, RD(ESP));
    RET_STD(3, new_bitmap(w, h));
}

/* SelectObject(dc, object): returns the object it replaces */
static void g_SelectObject(void)
{
    GdiObject *dc = gdi_get(ARG(0), G_DC, "SelectObject");
    uint32_t h = ARG(1), old = 0;
    switch (gdi_kind(h)) {
    case G_BITMAP:
        if (dc->target != DC_MEMORY)
            fatal("SelectObject of a bitmap into a non-memory DC, called from 0x%08x", RD(ESP));
        old = dc->bitmap;
        dc->bitmap = h;
        break;
    case G_FONT:
        old = dc->font;
        dc->font = h;
        break;
    case G_PEN:
        old = dc->pen;
        dc->pen = h;
        break;
    case G_BRUSH:
        old = dc->brush;
        dc->brush = h;
        break;
    case G_RGN: {
        GdiObject *rg = gdi_get(h, G_RGN, "SelectObject");
        dc->rgn = h;
        dc->has_clip = true;
        memcpy(dc->clip_rect, rg->rgn_rect, sizeof dc->clip_rect);
        old = 2; /* SIMPLEREGION */
        break;
    }
    default:
        fatal("SelectObject of 0x%08x, called from 0x%08x", h, RD(ESP));
    }
    RET_STD(2, old);
}

static void g_DeleteObject(void)
{
    uint32_t h = ARG(0);
    int kind = gdi_kind(h);
    if (kind == G_FREE || kind == G_DC) {
        RET_STD(1, 0);
        return;
    }
    if (h == default_bitmap || h == system_font || h == default_pen || h == default_brush) {
        RET_STD(1, 0);
        return;
    }
    for (uint32_t i = 0; i < MAX_GDI; i++)
        if (gdi[i].kind == G_DC && (gdi[i].bitmap == h || gdi[i].font == h || gdi[i].pen == h || gdi[i].brush == h)) {
            RET_STD(1, 0);
            return;
        }
    GdiObject *o = &gdi[(h - GDI_BASE) / 4];
    if (kind == G_BITMAP)
        heap_free(process_heap(), o->bits);
    o->kind = G_FREE;
    RET_STD(1, 1);
}

/* GetPixel(dc, x, y): COLORREF, CLR_INVALID outside */
static void g_GetPixel(void)
{
    Target t = dc_target(gdi_get(ARG(0), G_DC, "GetPixel"), "GetPixel");
    int x = (int)ARG(1), y = (int)ARG(2);
    if (x < 0 || y < 0 || x >= t.w || y >= t.h) {
        RET_STD(3, 0xffffffffu);
        return;
    }
    RET_STD(3, colorref_rgb(get_rgb(&t, x, y)));
}

/* BitBlt(dst, x, y, w, h, src, sx, sy, rop): SRCCOPY, clipped to both */
static void g_BitBlt(void)
{
    Target d = dc_target(gdi_get(ARG(0), G_DC, "BitBlt"), "BitBlt");
    int x = (int)ARG(1), y = (int)ARG(2), w = (int)ARG(3), h = (int)ARG(4);
    int sx = (int)ARG(6), sy = (int)ARG(7);
    if (ARG(8) != 0xcc0020)
        fatal("BitBlt with raster operation 0x%x, called from 0x%08x", ARG(8), RD(ESP));
    Target s = dc_target(gdi_get(ARG(5), G_DC, "BitBlt"), "BitBlt");
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            int dx = x + i, dy = y + j, px = sx + i, py = sy + j;
            if (dx >= 0 && dy >= 0 && dx < d.w && dy < d.h && px >= 0 && py >= 0 && px < s.w && py < s.h)
                put_rgb(&d, dx, dy, get_rgb(&s, px, py));
        }
    RET_STD(9, 1);
}

/* Liberation Sans stands in for Arial with the same metrics; weights go to the
 * nearer of its two faces, as on Windows */

static stbtt_fontinfo face[2];  /* regular, bold */

#ifdef HAVE_FREETYPE
static FT_Library ft_lib;
static FT_Face ft_face[2];
static FT_F26Dot6 ft_cur_size[2];
static bool ft_cur_italic[2];

static FT_Face ft_select_font(const GdiObject *f)
{
    if (!ft_lib) {
        if (FT_Init_FreeType(&ft_lib))
            fatal("FreeType initialization failed");
        const unsigned char *data[2] = {font_sans_regular, font_sans_bold};
        const unsigned long sizes[2] = {font_sans_regular_size, font_sans_bold_size};
        for (int i = 0; i < 2; i++) {
            if (FT_New_Memory_Face(ft_lib, data[i], (FT_Long)sizes[i], 0, &ft_face[i]))
                fatal("FreeType failed to load built-in font %d", i);
        }
    }
    int k = f->weight >= 600;
    FT_Face ft = ft_face[k];
    FT_F26Dot6 sz = (FT_F26Dot6)lroundf(f->em_px * 64.0f);
    if (sz < 64)
        sz = 64;
    if (ft_cur_size[k] != sz) {
        FT_Set_Char_Size(ft, 0, sz, 72, 72);
        ft_cur_size[k] = sz;
    }
    if (ft_cur_italic[k] != f->italic) {
        if (f->italic) {
            FT_Matrix m = {0x10000, 0x0366A, 0, 0x10000};
            FT_Set_Transform(ft, &m, NULL);
        } else {
            FT_Set_Transform(ft, NULL, NULL);
        }
        ft_cur_italic[k] = f->italic;
    }
    return ft;
}
#endif

static const stbtt_fontinfo *font_face(const GdiObject *f, int *k)
{
    if (!face_em[0]) {
        const unsigned char *data[2] = {font_sans_regular, font_sans_bold};
        for (int i = 0; i < 2; i++) {
            if (!stbtt_InitFont(&face[i], data[i], 0))
                fatal("the built-in font %d does not load", i);
            int gap;
            stbtt_GetFontVMetrics(&face[i], &face_ascent[i], &face_descent[i], &gap);
            face_em[i] = ttUSHORT(face[i].data + face[i].head + 18);   /* unitsPerEm */
        }
    }
    *k = f->weight >= 600;
    return &face[*k];
}

static uint32_t make_font(int32_t height, int weight, bool italic, bool underline, int charset, int quality,
                          const char *name)
{
    (void)name;
    uint32_t h = gdi_new(G_FONT);
    GdiObject *f = gdi_get(h, G_FONT, "CreateFont");
    f->height = height ? height : -14;
    f->weight = weight ? weight : 400;
    f->italic = italic;
    f->underline = underline;
    f->quality = quality;
    switch (charset & 0xff) {
    case 238: f->codepage = CP_1250; break;
    case 204: f->codepage = CP_1251; break;
    default: f->codepage = CP_1252; break;
    }
    init_font_metrics(f);
    TRACE("CreateFont(%d, weight %d, \"%s\") = 0x%08x: ascent %d, descent %d", f->height, f->weight,
          name ? name : "", h, f->ascent, f->descent);
    return h;
}

static void g_CreateFontA(void)
{
    const char *name = ARG(13) ? gstr(ARG(13)) : "";
    RET_STD(14, make_font((int32_t)ARG(0), (int)ARG(4), (ARG(5) & 0xff) != 0, (ARG(6) & 0xff) != 0,
                          (int)(ARG(8) & 0xff), (int)(ARG(11) & 0xff), name));
}

/* CreateFontIndirectA(const LOGFONTA *) */
static void g_CreateFontIndirectA(void)
{
    uint32_t lf = ARG(0);
    int32_t h = (int32_t)RD(lf);
    int weight = (int)RD(lf + 16);
    bool italic = RB(lf + 20) != 0;
    bool underline = RB(lf + 21) != 0;
    int charset = RB(lf + 23);
    int quality = RB(lf + 26);
    const char *name = gstr(lf + 28);
    RET_STD(1, make_font(h, weight, italic, underline, charset, quality, name));
}

/* the upper halves of the Windows code pages, as Unicode; the bytes
 * Windows leaves undefined stand for themselves */
static const uint16_t code_pages[CP_COUNT][128] = {
    [CP_1252] = {
        0x20ac, 0x0081, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030,
        0x0160, 0x2039, 0x0152, 0x008d, 0x017d, 0x008f, 0x0090, 0x2018, 0x2019, 0x201c,
        0x201d, 0x2022, 0x2013, 0x2014, 0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0x009d,
        0x017e, 0x0178, 0x00a0, 0x00a1, 0x00a2, 0x00a3, 0x00a4, 0x00a5, 0x00a6, 0x00a7,
        0x00a8, 0x00a9, 0x00aa, 0x00ab, 0x00ac, 0x00ad, 0x00ae, 0x00af, 0x00b0, 0x00b1,
        0x00b2, 0x00b3, 0x00b4, 0x00b5, 0x00b6, 0x00b7, 0x00b8, 0x00b9, 0x00ba, 0x00bb,
        0x00bc, 0x00bd, 0x00be, 0x00bf, 0x00c0, 0x00c1, 0x00c2, 0x00c3, 0x00c4, 0x00c5,
        0x00c6, 0x00c7, 0x00c8, 0x00c9, 0x00ca, 0x00cb, 0x00cc, 0x00cd, 0x00ce, 0x00cf,
        0x00d0, 0x00d1, 0x00d2, 0x00d3, 0x00d4, 0x00d5, 0x00d6, 0x00d7, 0x00d8, 0x00d9,
        0x00da, 0x00db, 0x00dc, 0x00dd, 0x00de, 0x00df, 0x00e0, 0x00e1, 0x00e2, 0x00e3,
        0x00e4, 0x00e5, 0x00e6, 0x00e7, 0x00e8, 0x00e9, 0x00ea, 0x00eb, 0x00ec, 0x00ed,
        0x00ee, 0x00ef, 0x00f0, 0x00f1, 0x00f2, 0x00f3, 0x00f4, 0x00f5, 0x00f6, 0x00f7,
        0x00f8, 0x00f9, 0x00fa, 0x00fb, 0x00fc, 0x00fd, 0x00fe, 0x00ff,
    },
    [CP_1250] = {
        0x20ac, 0x0081, 0x201a, 0x0083, 0x201e, 0x2026, 0x2020, 0x2021, 0x0088, 0x2030,
        0x0160, 0x2039, 0x015a, 0x0164, 0x017d, 0x0179, 0x0090, 0x2018, 0x2019, 0x201c,
        0x201d, 0x2022, 0x2013, 0x2014, 0x0098, 0x2122, 0x0161, 0x203a, 0x015b, 0x0165,
        0x017e, 0x017a, 0x00a0, 0x02c7, 0x02d8, 0x0141, 0x00a4, 0x0104, 0x00a6, 0x00a7,
        0x00a8, 0x00a9, 0x015e, 0x00ab, 0x00ac, 0x00ad, 0x00ae, 0x017b, 0x00b0, 0x00b1,
        0x02db, 0x0142, 0x00b4, 0x00b5, 0x00b6, 0x00b7, 0x00b8, 0x0105, 0x015f, 0x00bb,
        0x013d, 0x02dd, 0x013e, 0x017c, 0x0154, 0x00c1, 0x00c2, 0x0102, 0x00c4, 0x0139,
        0x0106, 0x00c7, 0x010c, 0x00c9, 0x0118, 0x00cb, 0x011a, 0x00cd, 0x00ce, 0x010e,
        0x0110, 0x0143, 0x0147, 0x00d3, 0x00d4, 0x0150, 0x00d6, 0x00d7, 0x0158, 0x016e,
        0x00da, 0x0170, 0x00dc, 0x00dd, 0x0162, 0x00df, 0x0155, 0x00e1, 0x00e2, 0x0103,
        0x00e4, 0x013a, 0x0107, 0x00e7, 0x010d, 0x00e9, 0x0119, 0x00eb, 0x011b, 0x00ed,
        0x00ee, 0x010f, 0x0111, 0x0144, 0x0148, 0x00f3, 0x00f4, 0x0151, 0x00f6, 0x00f7,
        0x0159, 0x016f, 0x00fa, 0x0171, 0x00fc, 0x00fd, 0x0163, 0x02d9,
    },
    [CP_1251] = {
        0x0402, 0x0403, 0x201a, 0x0453, 0x201e, 0x2026, 0x2020, 0x2021, 0x20ac, 0x2030,
        0x0409, 0x2039, 0x040a, 0x040c, 0x040b, 0x040f, 0x0452, 0x2018, 0x2019, 0x201c,
        0x201d, 0x2022, 0x2013, 0x2014, 0x0098, 0x2122, 0x0459, 0x203a, 0x045a, 0x045c,
        0x045b, 0x045f, 0x00a0, 0x040e, 0x045e, 0x0408, 0x00a4, 0x0490, 0x00a6, 0x00a7,
        0x0401, 0x00a9, 0x0404, 0x00ab, 0x00ac, 0x00ad, 0x00ae, 0x0407, 0x00b0, 0x00b1,
        0x0406, 0x0456, 0x0491, 0x00b5, 0x00b6, 0x00b7, 0x0451, 0x2116, 0x0454, 0x00bb,
        0x0458, 0x0405, 0x0455, 0x0457, 0x0410, 0x0411, 0x0412, 0x0413, 0x0414, 0x0415,
        0x0416, 0x0417, 0x0418, 0x0419, 0x041a, 0x041b, 0x041c, 0x041d, 0x041e, 0x041f,
        0x0420, 0x0421, 0x0422, 0x0423, 0x0424, 0x0425, 0x0426, 0x0427, 0x0428, 0x0429,
        0x042a, 0x042b, 0x042c, 0x042d, 0x042e, 0x042f, 0x0430, 0x0431, 0x0432, 0x0433,
        0x0434, 0x0435, 0x0436, 0x0437, 0x0438, 0x0439, 0x043a, 0x043b, 0x043c, 0x043d,
        0x043e, 0x043f, 0x0440, 0x0441, 0x0442, 0x0443, 0x0444, 0x0445, 0x0446, 0x0447,
        0x0448, 0x0449, 0x044a, 0x044b, 0x044c, 0x044d, 0x044e, 0x044f,
    },
};

static uint32_t unicode_of(const GdiObject *f, uint8_t c)
{
    return c >= 0x80 ? code_pages[f->codepage][c - 0x80] : c;
}

/* True if the entire byte span is strictly valid UTF-8 and contains at least one
 * multi-byte sequence (e.g. host macOS/Linux map filenames such as "512-4-Ödland"). */
static bool is_valid_utf8_multibyte(const uint8_t *s, size_t n)
{
    bool has_mb = false;
    for (size_t i = 0; i < n;) {
        uint8_t c = s[i];
        if (c < 0x80) {
            i++;
        } else if ((c & 0xe0u) == 0xc0u && i + 1 < n && (s[i + 1] & 0xc0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(c & 0x1fu) << 6) | (uint32_t)(s[i + 1] & 0x3fu);
            if (cp < 0x80u)
                return false;
            has_mb = true;
            i += 2;
        } else if ((c & 0xf0u) == 0xe0u && i + 2 < n &&
                   (s[i + 1] & 0xc0u) == 0x80u && (s[i + 2] & 0xc0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(c & 0x0fu) << 12) | ((uint32_t)(s[i + 1] & 0x3fu) << 6) |
                          (uint32_t)(s[i + 2] & 0x3fu);
            if (cp < 0x800u || (cp >= 0xd800u && cp <= 0xdfffu))
                return false;
            has_mb = true;
            i += 3;
        } else if ((c & 0xf8u) == 0xf0u && i + 3 < n &&
                   (s[i + 1] & 0xc0u) == 0x80u && (s[i + 2] & 0xc0u) == 0x80u &&
                   (s[i + 3] & 0xc0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(c & 0x07u) << 18) | ((uint32_t)(s[i + 1] & 0x3fu) << 12) |
                          ((uint32_t)(s[i + 2] & 0x3fu) << 6) | (uint32_t)(s[i + 3] & 0x3fu);
            if (cp < 0x10000u || cp > 0x10ffffu)
                return false;
            has_mb = true;
            i += 4;
        } else {
            return false;
        }
    }
    return has_mb;
}

static uint32_t decode_next_cp(const GdiObject *f, const uint8_t *s, size_t n, size_t *idx, bool utf8)
{
    size_t i = *idx;
    uint8_t c = s[i];
    if (!utf8 || c < 0x80) {
        *idx = i + 1;
        return unicode_of(f, c);
    }
    if ((c & 0xe0u) == 0xc0u && i + 1 < n && (s[i + 1] & 0xc0u) == 0x80u) {
        *idx = i + 2;
        return ((uint32_t)(c & 0x1fu) << 6) | (uint32_t)(s[i + 1] & 0x3fu);
    }
    if ((c & 0xf0u) == 0xe0u && i + 2 < n &&
        (s[i + 1] & 0xc0u) == 0x80u && (s[i + 2] & 0xc0u) == 0x80u) {
        *idx = i + 3;
        return ((uint32_t)(c & 0x0fu) << 12) | ((uint32_t)(s[i + 1] & 0x3fu) << 6) |
               (uint32_t)(s[i + 2] & 0x3fu);
    }
    if ((c & 0xf8u) == 0xf0u && i + 3 < n &&
        (s[i + 1] & 0xc0u) == 0x80u && (s[i + 2] & 0xc0u) == 0x80u &&
        (s[i + 3] & 0xc0u) == 0x80u) {
        *idx = i + 4;
        return ((uint32_t)(c & 0x07u) << 18) | ((uint32_t)(s[i + 1] & 0x3fu) << 12) |
               ((uint32_t)(s[i + 2] & 0x3fu) << 6) | (uint32_t)(s[i + 3] & 0x3fu);
    }
    *idx = i + 1;
    return unicode_of(f, c);
}

/* GDI advances by whole pixels per character */
static int cp_advance(const GdiObject *f, uint32_t cp)
{
#ifdef HAVE_FREETYPE
    FT_Face ft = ft_select_font(f);
    if (!FT_Load_Char(ft, (FT_ULong)cp, FT_LOAD_TARGET_NORMAL))
        return (int)((ft->glyph->advance.x + 32) >> 6);
#endif
    int k, adv, lsb;
    const stbtt_fontinfo *fi = font_face(f, &k);
    stbtt_GetCodepointHMetrics(fi, (int)cp, &adv, &lsb);
    return (int)lroundf(adv * f->scale);
}

static int char_advance(const GdiObject *f, uint8_t c)
{
    return cp_advance(f, unicode_of(f, c));
}

static int cp_kern(const GdiObject *f, uint32_t prev_cp, uint32_t cur_cp)
{
#ifdef HAVE_FREETYPE
    FT_Face ft = ft_select_font(f);
    if (FT_HAS_KERNING(ft)) {
        FT_UInt g0 = FT_Get_Char_Index(ft, (FT_ULong)prev_cp);
        FT_UInt g1 = FT_Get_Char_Index(ft, (FT_ULong)cur_cp);
        FT_Vector delta;
        if (g0 && g1 && !FT_Get_Kerning(ft, g0, g1, FT_KERNING_DEFAULT, &delta))
            return (int)((delta.x + (delta.x >= 0 ? 32 : -32)) >> 6);
    }
    return 0;
#else
    int k;
    const stbtt_fontinfo *fi = font_face(f, &k);
    int kern = stbtt_GetCodepointKernAdvance(fi, (int)prev_cp, (int)cur_cp);
    return (int)lroundf((float)kern * f->scale);
#endif
}

static int text_width_mode(const GdiObject *f, const uint8_t *s, size_t n, bool utf8)
{
    int w = 0;
    uint32_t prev_cp = 0;
    bool has_prev = false;
    for (size_t i = 0; i < n;) {
        uint32_t cp = decode_next_cp(f, s, n, &i, utf8);
        if (has_prev)
            w += cp_kern(f, prev_cp, cp);
        w += cp_advance(f, cp);
        prev_cp = cp;
        has_prev = true;
    }
    return w;
}

static int text_width(const GdiObject *f, const uint8_t *s, size_t n)
{
    return text_width_mode(f, s, n, is_valid_utf8_multibyte(s, n));
}

/* n characters with the cell's top at (x, y), clipped to (x0, y0, x1, y1);
 * anti-aliased on non-keyed colour surfaces (menus, dialogs), monochrome-hinted on 1-bpp DIBs. */
static void draw_text(GdiObject *dc, int x, int y, const uint8_t *s, size_t n, const int clip[4])
{
    Target t = dc_target(dc, "text output");
    GdiObject *f = gdi_get(dc->font, G_FONT, "text output");
    int cx0 = clip[0] > 0 ? clip[0] : 0, cy0 = clip[1] > 0 ? clip[1] : 0;
    int cx1 = clip[2] < t.w ? clip[2] : t.w, cy1 = clip[3] < t.h ? clip[3] : t.h;
    if (dc->has_clip) {
        if (dc->clip_rect[0] > cx0) cx0 = dc->clip_rect[0];
        if (dc->clip_rect[1] > cy0) cy0 = dc->clip_rect[1];
        if (dc->clip_rect[2] < cx1) cx1 = dc->clip_rect[2];
        if (dc->clip_rect[3] < cy1) cy1 = dc->clip_rect[3];
    }
    if (cx0 >= cx1 || cy0 >= cy1)
        return;
    bool utf8 = is_valid_utf8_multibyte(s, n);
    uint32_t fg = colorref_rgb(dc->text_color);
    int width = text_width_mode(f, s, n, utf8), height = f->ascent + f->descent;
    if (dc->bk_mode == 2) {
        uint32_t bg = colorref_rgb(dc->bk_color);
        for (int py = y; py < y + height; py++)
            for (int px = x; px < x + width; px++)
                if (px >= cx0 && py >= cy0 && px < cx1 && py < cy1)
                    put_rgb(&t, px, py, bg);
    }
    bool smooth = t.bpp != 1 && !dc->keyed;
    int pen = x, base = y + f->ascent;
    uint32_t prev_cp = 0;
    bool has_prev = false;
#ifdef HAVE_FREETYPE
    FT_Face ft = ft_select_font(f);
    FT_Int32 load_flags = smooth ? (FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL) : (FT_LOAD_RENDER | FT_LOAD_TARGET_MONO);
    for (size_t i = 0; i < n;) {
        uint32_t cp = decode_next_cp(f, s, n, &i, utf8);
        if (has_prev)
            pen += cp_kern(f, prev_cp, cp);
        if (!FT_Load_Char(ft, (FT_ULong)cp, load_flags)) {
            FT_GlyphSlot slot = ft->glyph;
            const FT_Bitmap *bm = &slot->bitmap;
            int gw = (int)bm->width, gh = (int)bm->rows;
            int ox = slot->bitmap_left, oy = -slot->bitmap_top;
            int stride = bm->pitch >= 0 ? bm->pitch : -bm->pitch;
            for (int gy = 0; gy < gh; gy++) {
                int py = base + oy + gy;
                if (py < cy0 || py >= cy1)
                    continue;
                const unsigned char *row = bm->pitch >= 0 ? bm->buffer + gy * stride
                                                          : bm->buffer + (gh - 1 - gy) * stride;
                for (int gx = 0; gx < gw; gx++) {
                    int px = pen + ox + gx;
                    if (px < cx0 || px >= cx1)
                        continue;
                    if (bm->pixel_mode == FT_PIXEL_MODE_MONO) {
                        if (row[gx >> 3] & (0x80u >> (gx & 7)))
                            put_rgb(&t, px, py, fg);
                    } else {
                        int a = row[gx];
                        if (!a)
                            continue;
                        if (!smooth) {
                            if (a >= 128)
                                put_rgb(&t, px, py, fg);
                        } else {
                            put_rgb(&t, px, py, blend_rgb(get_rgb(&t, px, py), fg, a));
                        }
                    }
                }
            }
        }
        pen += smooth ? (int)((ft->glyph->advance.x + 32) >> 6) : cp_advance(f, cp);
        prev_cp = cp;
        has_prev = true;
    }
#else
    int k;
    const stbtt_fontinfo *fi = font_face(f, &k);
    for (size_t i = 0; i < n;) {
        uint32_t cp = decode_next_cp(f, s, n, &i, utf8);
        if (has_prev)
            pen += cp_kern(f, prev_cp, cp);
        int gw, gh, ox, oy;
        unsigned char *g = stbtt_GetCodepointBitmap(fi, f->scale, f->scale, (int)cp, &gw, &gh, &ox, &oy);
        for (int gy = 0; g && gy < gh; gy++)
            for (int gx = 0; gx < gw; gx++) {
                int a = g[gy * gw + gx], px = pen + ox + gx, py = base + oy + gy;
                if (!a || px < cx0 || py < cy0 || px >= cx1 || py >= cy1)
                    continue;
                if (!smooth) {
                    if (a >= 128)
                        put_rgb(&t, px, py, fg);
                    continue;
                }
                put_rgb(&t, px, py, blend_rgb(get_rgb(&t, px, py), fg, a));
            }
        stbtt_FreeBitmap(g, NULL);
        pen += cp_advance(f, cp);
        prev_cp = cp;
        has_prev = true;
    }
#endif
    if (f->underline)
        for (int px = x; px < x + width; px++)
            if (px >= cx0 && base + 1 >= cy0 && px < cx1 && base + 1 < cy1)
                put_rgb(&t, px, base + 1, fg);
}

/* TextOutA(dc, x, y, string, length) */
static void g_TextOutA(void)
{
    GdiObject *dc = gdi_get(ARG(0), G_DC, "TextOutA");
    GdiObject *f = gdi_get(dc->font, G_FONT, "TextOutA");
    int x = (int)ARG(1), y = (int)ARG(2), n = (int)ARG(4);
    const uint8_t *s = MEM_PTR(ARG(3));
    int w = text_width(f, s, (size_t)n);
    if ((dc->text_align & 6) == 6)
        x -= w / 2;
    else if (dc->text_align & 2)
        x -= w;
    if ((dc->text_align & 24) == 24)
        y -= f->ascent;
    else if (dc->text_align & 8)
        y -= f->ascent + f->descent;
    static const int noclip[4] = {-0x40000000, -0x40000000, 0x40000000, 0x40000000};
    draw_text(dc, x, y, s, (size_t)n, noclip);
    RET_STD(5, 1);
}

/* GetTextExtentPoint32A(dc, string, length, SIZE *) */
static void g_GetTextExtentPoint32A(void)
{
    GdiObject *dc = gdi_get(ARG(0), G_DC, "GetTextExtentPoint32A");
    GdiObject *f = gdi_get(dc->font, G_FONT, "GetTextExtentPoint32A");
    WD(ARG(3), (uint32_t)text_width(f, MEM_PTR(ARG(1)), ARG(2)));
    WD(ARG(3) + 4, (uint32_t)(f->ascent + f->descent));
    RET_STD(4, 1);
}

#define DT_CENTER 0x1
#define DT_RIGHT 0x2
#define DT_VCENTER 0x4
#define DT_BOTTOM 0x8
#define DT_WORDBREAK 0x10
#define DT_SINGLELINE 0x20
#define DT_NOCLIP 0x100
#define DT_CALCRECT 0x400
#define DT_NOPREFIX 0x800

/* DrawTextA(dc, string, length, RECT *, format): the text height. Breaks at \n and,
 * with DT_WORDBREAK, between words; '&' marks a mnemonic unless DT_NOPREFIX. */
static void u_DrawTextA(void)
{
    GdiObject *dc = gdi_get(ARG(0), G_DC, "DrawTextA");
    GdiObject *f = gdi_get(dc->font, G_FONT, "DrawTextA");
    int32_t len = (int32_t)ARG(2);
    uint32_t r = ARG(3), fmt = ARG(4);
    /* Benign flags such as DT_EDITCONTROL (0x2000), DT_EXPANDTABS (0x40),
     * DT_EXTERNALLEADING (0x200), DT_END_ELLIPSIS (0x8000) are accepted. */
    if (fmt & ~(uint32_t)(DT_CENTER | DT_RIGHT | DT_VCENTER | DT_BOTTOM | DT_WORDBREAK | DT_SINGLELINE | DT_NOCLIP |
                          DT_CALCRECT | DT_NOPREFIX | 0x40 | 0x200 | 0x2000 | 0x8000 | 0x40000))
        DEBUG("DrawTextA with extra format flags 0x%x, called from 0x%08x", fmt, RD(ESP));
    const char *src = gstr(ARG(1));
    size_t n = len < 0 ? strlen(src) : (size_t)len;
    uint8_t *text = malloc(n + 1);
    size_t tn = 0;
    for (size_t i = 0; i < n; i++) {
        if (src[i] == '&' && !(fmt & DT_NOPREFIX)) {
            if (i + 1 < n && src[i + 1] == '&')
                text[tn++] = (uint8_t)src[i++];
            continue;
        }
        text[tn++] = (uint8_t)src[i];
    }
    int left = (int32_t)RD(r), top = (int32_t)RD(r + 4), right = (int32_t)RD(r + 8), bottom = (int32_t)RD(r + 12);
    int line_h = f->ascent + f->descent;

    /* lines as (start, length) */
    size_t starts[256], lens[256], nl = 0;
    size_t i = 0;
    while (i <= tn && nl < 256) {
        size_t e = i;
        while (e < tn && text[e] != '\n')
            e++;
        size_t ln = e - i;
        if (ln && text[i + ln - 1] == '\r')
            ln--;
        if (fmt & DT_SINGLELINE) {
            ln = tn - i;
            e = tn;
        }
        /* word wrap: cut after the last space that still fits */
        while ((fmt & DT_WORDBREAK) && !(fmt & DT_SINGLELINE) && ln && text_width(f, text + i, ln) > right - left &&
               nl < 255) {
            size_t cut = ln;
            while (cut > 0 && text_width(f, text + i, cut) > right - left)
                cut--;
            size_t sp = cut;
            while (sp > 0 && text[i + sp] != ' ')
                sp--;
            if (sp == 0)
                break;          /* one word wider than the box stays whole */
            starts[nl] = i;
            lens[nl++] = sp;
            i += sp + 1;
            ln -= sp + 1;
        }
        starts[nl] = i;
        lens[nl++] = ln;
        if (e >= tn)
            break;
        i = e + 1;
    }
    int total = line_h * (int)nl;
    if (fmt & DT_CALCRECT) {
        int widest = 0;
        for (size_t l = 0; l < nl; l++) {
            int w = text_width(f, text + starts[l], lens[l]);
            widest = w > widest ? w : widest;
        }
        WD(r + 8, (uint32_t)(left + widest));
        WD(r + 12, (uint32_t)(top + total));
        free(text);
        RET_STD(5, (uint32_t)total);
        return;
    }
    int y = top;
    if (fmt & DT_SINGLELINE) {
        if (fmt & DT_VCENTER)
            y = top + (bottom - top - line_h) / 2;
        else if (fmt & DT_BOTTOM)
            y = bottom - line_h;
    }
    int clip[4] = {left, top, right, bottom};
    if (fmt & DT_NOCLIP)
        clip[0] = clip[1] = -0x40000000, clip[2] = clip[3] = 0x40000000;
    for (size_t l = 0; l < nl; l++, y += line_h) {
        int w = text_width(f, text + starts[l], lens[l]);
        int x = fmt & DT_CENTER ? left + (right - left - w) / 2 : fmt & DT_RIGHT ? right - w : left;
        draw_text(dc, x, y, text + starts[l], lens[l], clip);
    }
    free(text);
    RET_STD(5, (uint32_t)total);
}

/* LineDDA(x1, y1, x2, y2, proc, lparam): proc(x, y, lparam) stdcall per point,
 * Bresenham style, the end left out as on Windows (statistics graphs, 0x56b583) */
static void g_LineDDA(void)
{
    int x = (int)ARG(0), y = (int)ARG(1);
    int dx = (int)ARG(2) - x, dy = (int)ARG(3) - y;
    uint32_t proc = ARG(4), data = ARG(5);
    int sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1;
    dx = abs(dx);
    dy = abs(dy);
    bool flat = dx > dy;
    int n = flat ? dx : dy, minor = flat ? dy : dx;
    int err = 2 * minor - n;
    for (int i = 0; i < n; i++) {
        PUSH32(data);
        PUSH32((uint32_t)y);
        PUSH32((uint32_t)x);
        if (!guest_call(proc))
            return;
        if (err > 0) {
            if (flat)
                y += sy;
            else
                x += sx;
            err -= 2 * n;
        }
        err += 2 * minor;
        if (flat)
            x += sx;
        else
            y += sy;
    }
    RET_STD(6, 1);
}

static uint32_t stock_objs[20];

static void g_GetStockObject(void)
{
    uint32_t idx = ARG(0);
    if (idx >= 20) {
        RET_STD(1, 0);
        return;
    }
    if (!stock_objs[idx]) {
        if (idx <= 5) { /* WHITE/LTGRAY/GRAY/DKGRAY/BLACK/NULL_BRUSH */
            static const uint32_t bcols[6] = {0xffffff, 0xc0c0c0, 0x808080, 0x404040, 0x000000, 0};
            uint32_t h = gdi_new(G_BRUSH);
            gdi_get(h, G_BRUSH, "GetStockObject")->color = bcols[idx];
            stock_objs[idx] = h;
        } else if (idx <= 8) { /* WHITE/BLACK/NULL_PEN */
            static const uint32_t pcols[3] = {0xffffff, 0x000000, 0};
            uint32_t h = gdi_new(G_PEN);
            GdiObject *p = gdi_get(h, G_PEN, "GetStockObject");
            p->color = pcols[idx - 6];
            p->pen_style = idx == 8 ? 5 : 0; /* PS_NULL */
            stock_objs[idx] = h;
        } else { /* stock fonts */
            if (!system_font) {
                system_font = make_font(-14, 400, false, false, 0, 0, "Arial");
            }
            stock_objs[idx] = system_font;
        }
    }
    RET_STD(1, stock_objs[idx]);
}

static void g_SetBkColor(void)
{
    GdiObject *dc = gdi_get(ARG(0), G_DC, "SetBkColor");
    uint32_t old = dc->bk_color;
    dc->bk_color = ARG(1) & 0xffffff;
    RET_STD(2, old);
}

static void g_GdiFlush(void) { RET_STD(0, 1); }

static void g_CreatePen(void)
{
    uint32_t h = gdi_new(G_PEN);
    GdiObject *p = gdi_get(h, G_PEN, "CreatePen");
    p->pen_style = (int)ARG(0);
    p->pen_width = (int)ARG(1);
    p->color = ARG(2) & 0xffffff;
    RET_STD(3, h);
}

static void g_MoveToEx(void)
{
    GdiObject *dc = gdi_get(ARG(0), G_DC, "MoveToEx");
    if (ARG(3)) {
        WD(ARG(3), (uint32_t)dc->cur_x);
        WD(ARG(3) + 4, (uint32_t)dc->cur_y);
    }
    dc->cur_x = (int32_t)ARG(1);
    dc->cur_y = (int32_t)ARG(2);
    RET_STD(4, 1);
}

static void g_LineTo(void)
{
    GdiObject *dc = gdi_get(ARG(0), G_DC, "LineTo");
    int x0 = dc->cur_x, y0 = dc->cur_y;
    int x1 = (int32_t)ARG(1), y1 = (int32_t)ARG(2);
    dc->cur_x = x1;
    dc->cur_y = y1;
    if (dc->target == DC_WINDOW) {
        RET_STD(3, 1);
        return;
    }
    Target t = dc_target(dc, "LineTo");
    GdiObject *pen = gdi_get(dc->pen, G_PEN, "LineTo");
    if (pen->pen_style != 5) {
        uint32_t rgb = colorref_rgb(pen->color);
        int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
        int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
        int err = dx + dy;
        while (x0 != x1 || y0 != y1) {
            if (x0 >= 0 && y0 >= 0 && x0 < t.w && y0 < t.h)
                put_rgb(&t, x0, y0, rgb);
            int e2 = 2 * err;
            if (e2 >= dy) { err += dy; x0 += sx; }
            if (e2 <= dx) { err += dx; y0 += sy; }
        }
    }
    RET_STD(3, 1);
}

static void g_CreateRectRgn(void)
{
    uint32_t h = gdi_new(G_RGN);
    GdiObject *r = gdi_get(h, G_RGN, "CreateRectRgn");
    r->rgn_rect[0] = (int32_t)ARG(0);
    r->rgn_rect[1] = (int32_t)ARG(1);
    r->rgn_rect[2] = (int32_t)ARG(2);
    r->rgn_rect[3] = (int32_t)ARG(3);
    RET_STD(4, h);
}

static void g_SelectClipRgn(void)
{
    GdiObject *dc = gdi_get(ARG(0), G_DC, "SelectClipRgn");
    uint32_t hrgn = ARG(1);
    dc->rgn = hrgn;
    if (hrgn && gdi_kind(hrgn) == G_RGN) {
        /* Win32 SelectClipRgn copies the region so callers can DeleteObject(hrgn) immediately. */
        GdiObject *rg = gdi_get(hrgn, G_RGN, "SelectClipRgn");
        dc->has_clip = true;
        memcpy(dc->clip_rect, rg->rgn_rect, sizeof dc->clip_rect);
    } else {
        dc->has_clip = false;
    }
    RET_STD(2, 2); /* SIMPLEREGION */
}

static void g_GetCurrentObject(void)
{
    GdiObject *dc = gdi_get(ARG(0), G_DC, "GetCurrentObject");
    uint32_t h = 0;
    switch (ARG(1)) {
    case 1: h = dc->pen; break;    /* OBJ_PEN */
    case 2: h = dc->brush; break;  /* OBJ_BRUSH */
    case 6: h = dc->font; break;   /* OBJ_FONT */
    case 7: h = dc->bitmap; break; /* OBJ_BITMAP */
    }
    RET_STD(2, h);
}

static void g_GetTextMetricsA(void)
{
    GdiObject *dc = gdi_get(ARG(0), G_DC, "GetTextMetricsA");
    GdiObject *f = gdi_get(dc->font, G_FONT, "GetTextMetricsA");
    uint32_t tm = ARG(1);
    memset(MEM_PTR(tm), 0, 56);
    int h = f->ascent + f->descent;
    int ave = char_advance(f, 'x');
    int maxw = char_advance(f, 'W');
    WD(tm + 0, (uint32_t)h);
    WD(tm + 4, (uint32_t)f->ascent);
    WD(tm + 8, (uint32_t)f->descent);
    WD(tm + 20, (uint32_t)(ave > 0 ? ave : 7));
    WD(tm + 24, (uint32_t)(maxw > 0 ? maxw : 14));
    WD(tm + 28, (uint32_t)f->weight);
    WB(tm + 44, (uint8_t)f->italic);
    WB(tm + 45, (uint8_t)f->underline);
    WB(tm + 48, 32);
    WB(tm + 49, 255);
    WB(tm + 50, '?');
    WB(tm + 51, ' ');
    RET_STD(2, 1);
}

/* GetTextExtentExPointA(dc, str, count, maxExtent, lpnFit, alpDx, lpSize) */
static void g_GetTextExtentExPointA(void)
{
    GdiObject *dc = gdi_get(ARG(0), G_DC, "GetTextExtentExPointA");
    GdiObject *f = gdi_get(dc->font, G_FONT, "GetTextExtentExPointA");
    const uint8_t *s = MEM_PTR(ARG(1));
    int count = (int32_t)ARG(2), max_ext = (int32_t)ARG(3);
    uint32_t pfit = ARG(4), pdx = ARG(5), psize = ARG(6);
    bool utf8 = count > 0 && is_valid_utf8_multibyte(s, (size_t)count);
    int w = 0, fit = 0;
    uint32_t prev_cp = 0;
    bool has_prev = false;
    for (int i = 0; i < count;) {
        int start = i;
        size_t pos = (size_t)i;
        uint32_t cp = decode_next_cp(f, s, (size_t)count, &pos, utf8);
        if (has_prev)
            w += cp_kern(f, prev_cp, cp);
        w += cp_advance(f, cp);
        prev_cp = cp;
        has_prev = true;
        for (int k = start; k < (int)pos; k++) {
            if (pdx)
                WD(pdx + 4 * (uint32_t)k, (uint32_t)w);
            if (!pfit || w <= max_ext)
                fit = k + 1;
        }
        i = (int)pos;
    }
    if (pfit)
        WD(pfit, (uint32_t)fit);
    if (psize) {
        WD(psize, (uint32_t)w);
        WD(psize + 4, (uint32_t)(f->ascent + f->descent));
    }
    RET_STD(7, 1);
}

/* CreateDIBSection(hdc, pbmi, usage, ppvBits, hSection, offset) */
static void g_CreateDIBSection(void)
{
    uint32_t bi = ARG(1), ppv = ARG(3);
    int32_t w = (int32_t)RD(bi + 4), h = (int32_t)RD(bi + 8);
    uint16_t bpp = RW(bi + 14);
    bool bottom_up = h > 0;
    if (h < 0) h = -h;
    if (w <= 0 || h <= 0 || (bpp != 1 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32))
        fatal("CreateDIBSection(%dx%d, %u bpp), called from 0x%08x", w, h, bpp, RD(ESP));
    uint32_t stride = (((uint32_t)w * bpp + 31) / 32) * 4;
    uint32_t hb = gdi_new(G_BITMAP);
    GdiObject *b = gdi_get(hb, G_BITMAP, "CreateDIBSection");
    b->w = w;
    b->h = h;
    b->dib_bpp = bpp;
    b->dib_stride = stride;
    b->dib_bottom_up = bottom_up;
    b->bits = heap_alloc(process_heap(), stride * (uint32_t)h, true);
    if (!b->bits)
        fatal("out of guest memory for CreateDIBSection %dx%d", w, h);
    if (ppv)
        WD(ppv, b->bits);
    RET_STD(6, hb);
}

/* Host RGBA8888 (little-endian 0xAABBGGRR / SDL_PIXELFORMAT_ABGR8888) text helpers
 * sharing our FreeType / Liberation Sans renderer for crisp runtime overlays. */
int gdi_measure_text(const char *text, int px_size, bool bold)
{
    if (!text || !*text || px_size <= 0)
        return 0;
    GdiObject tmp = {.kind = G_FONT, .height = px_size, .weight = bold ? 700 : 400, .codepage = CP_1252};
    init_font_metrics(&tmp);
    return text_width_mode(&tmp, (const uint8_t *)text, strlen(text), true);
}

void gdi_draw_text_rgba(uint32_t *rgba, int w, int h, int x, int y,
                        const char *text, int px_size, bool bold, uint32_t argb)
{
    if (!rgba || !text || !*text || w <= 0 || h <= 0 || px_size <= 0)
        return;
    GdiObject tmp = {.kind = G_FONT, .height = px_size, .weight = bold ? 700 : 400, .codepage = CP_1252};
    init_font_metrics(&tmp);
    int fa = (int)((argb >> 24) & 0xff);
    if (!fa)
        return;
    int fr = (int)((argb >> 16) & 0xff);
    int fg = (int)((argb >> 8) & 0xff);
    int fb = (int)(argb & 0xff);
    size_t n = strlen(text);
    const uint8_t *s = (const uint8_t *)text;
    int pen = x, base = y + tmp.ascent;
    uint32_t prev_cp = 0;
    bool has_prev = false;
#ifdef HAVE_FREETYPE
    FT_Face ft = ft_select_font(&tmp);
    for (size_t i = 0; i < n;) {
        uint32_t cp = decode_next_cp(&tmp, s, n, &i, true);
        if (has_prev)
            pen += cp_kern(&tmp, prev_cp, cp);
        if (!FT_Load_Char(ft, (FT_ULong)cp, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT)) {
            FT_GlyphSlot slot = ft->glyph;
            const FT_Bitmap *bm = &slot->bitmap;
            int gw = (int)bm->width, gh = (int)bm->rows;
            int ox = slot->bitmap_left, oy = -slot->bitmap_top;
            int stride = bm->pitch >= 0 ? bm->pitch : -bm->pitch;
            for (int gy = 0; gy < gh; gy++) {
                int py = base + oy + gy;
                if (py < 0 || py >= h)
                    continue;
                const unsigned char *row = bm->pitch >= 0 ? bm->buffer + gy * stride
                                                          : bm->buffer + (gh - 1 - gy) * stride;
                uint32_t *dst = rgba + (size_t)py * (size_t)w;
                for (int gx = 0; gx < gw; gx++) {
                    int px = pen + ox + gx;
                    if (px < 0 || px >= w)
                        continue;
                    int a = (row[gx] * fa + 127) / 255;
                    if (!a)
                        continue;
                    uint32_t bg = dst[px];
                    int br = (int)(bg & 0xff), bgc = (int)((bg >> 8) & 0xff), bb = (int)((bg >> 16) & 0xff);
                    int ba = (int)((bg >> 24) & 0xff);
                    int or_ = (fr * a + br * (255 - a) + 127) / 255;
                    int og_ = (fg * a + bgc * (255 - a) + 127) / 255;
                    int ob_ = (fb * a + bb * (255 - a) + 127) / 255;
                    int oa_ = a + (ba * (255 - a) + 127) / 255;
                    dst[px] = (uint32_t)or_ | (uint32_t)og_ << 8 | (uint32_t)ob_ << 16 | (uint32_t)oa_ << 24;
                }
            }
            pen += (int)((slot->advance.x + 32) >> 6);
        } else {
            pen += cp_advance(&tmp, cp);
        }
        prev_cp = cp;
        has_prev = true;
    }
#else
    int k;
    const stbtt_fontinfo *fi = font_face(&tmp, &k);
    for (size_t i = 0; i < n;) {
        uint32_t cp = decode_next_cp(&tmp, s, n, &i, true);
        if (has_prev)
            pen += cp_kern(&tmp, prev_cp, cp);
        int gw, gh, ox, oy;
        unsigned char *g = stbtt_GetCodepointBitmap(fi, tmp.scale, tmp.scale, (int)cp, &gw, &gh, &ox, &oy);
        for (int gy = 0; g && gy < gh; gy++) {
            int py = base + oy + gy;
            if (py < 0 || py >= h)
                continue;
            uint32_t *dst = rgba + (size_t)py * (size_t)w;
            for (int gx = 0; gx < gw; gx++) {
                int px = pen + ox + gx;
                if (px < 0 || px >= w)
                    continue;
                int a = (g[gy * gw + gx] * fa + 127) / 255;
                if (!a)
                    continue;
                uint32_t bg = dst[px];
                int br = (int)(bg & 0xff), bgc = (int)((bg >> 8) & 0xff), bb = (int)((bg >> 16) & 0xff);
                int ba = (int)((bg >> 24) & 0xff);
                int or_ = (fr * a + br * (255 - a) + 127) / 255;
                int og_ = (fg * a + bgc * (255 - a) + 127) / 255;
                int ob_ = (fb * a + bb * (255 - a) + 127) / 255;
                int oa_ = a + (ba * (255 - a) + 127) / 255;
                dst[px] = (uint32_t)or_ | (uint32_t)og_ << 8 | (uint32_t)ob_ << 16 | (uint32_t)oa_ << 24;
            }
        }
        stbtt_FreeBitmap(g, NULL);
        pen += cp_advance(&tmp, cp);
        prev_cp = cp;
        has_prev = true;
    }
#endif
}

const NativeExport gdi32_exports[] = {
    {"gdi32", "LineDDA", g_LineDDA},
    {"gdi32", "CreateCompatibleDC", g_CreateCompatibleDC},
    {"gdi32", "DeleteDC", g_DeleteDC},
    {"gdi32", "GetDeviceCaps", g_GetDeviceCaps},
    {"gdi32", "SetBkMode", g_SetBkMode},
    {"gdi32", "SetBkColor", g_SetBkColor},
    {"gdi32", "SetTextColor", g_SetTextColor},
    {"gdi32", "SetTextAlign", g_SetTextAlign},
    {"gdi32", "CreateCompatibleBitmap", g_CreateCompatibleBitmap},
    {"gdi32", "CreateDIBSection", g_CreateDIBSection},
    {"gdi32", "SelectObject", g_SelectObject},
    {"gdi32", "DeleteObject", g_DeleteObject},
    {"gdi32", "GetStockObject", g_GetStockObject},
    {"gdi32", "GetCurrentObject", g_GetCurrentObject},
    {"gdi32", "CreatePen", g_CreatePen},
    {"gdi32", "MoveToEx", g_MoveToEx},
    {"gdi32", "LineTo", g_LineTo},
    {"gdi32", "CreateRectRgn", g_CreateRectRgn},
    {"gdi32", "SelectClipRgn", g_SelectClipRgn},
    {"gdi32", "GdiFlush", g_GdiFlush},
    {"gdi32", "GetPixel", g_GetPixel},
    {"gdi32", "BitBlt", g_BitBlt},
    {"gdi32", "CreateFontA", g_CreateFontA},
    {"gdi32", "CreateFontIndirectA", g_CreateFontIndirectA},
    {"gdi32", "TextOutA", g_TextOutA},
    {"gdi32", "GetTextMetricsA", g_GetTextMetricsA},
    {"gdi32", "GetTextExtentPoint32A", g_GetTextExtentPoint32A},
    {"gdi32", "GetTextExtentExPointA", g_GetTextExtentExPointA},
    {"user32", "GetDC", u_GetDC},
    {"user32", "ReleaseDC", u_ReleaseDC},
    {"user32", "DrawTextA", u_DrawTextA},
    {NULL, NULL, NULL},
};
