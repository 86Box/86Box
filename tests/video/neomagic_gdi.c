/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Win9x GDI coverage test for the NeoMagic MagicGraph 128ZV.
 *
 *          Every case is drawn twice: on the screen, where the display
 *          driver may use the 2D engine, and on a DIB section of the same
 *          format, which GDI renders in software. The two are compared.
 *          Results go to C:\NMGDI.TXT.
 *
 *          Command line words: "8" switches to 8 bits per pixel for the run.
 *          "dump" appends both images of each failed case to C:\NMGDI.BIN,
 *          as the case number (32 bits), the reference, then the screen.
 *          "mark" also writes the case number to GR EFh
 *          before each case, to label an emulator device log. Emulator only.
 *
 *          Build with MinGW-w64:
 *          i686-w64-mingw32-gcc -O2 neomagic_gdi.c -o nmgdi.exe -lgdi32
 *
 * Authors: Dizzy O'Malley-Morrison <dizzy@domad.science>
 *
 *          Copyright 2026 Dizzy O'Malley-Morrison.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define AREA_W 384
#define AREA_H 256

static HANDLE log_file, dump_file;
static HDC    screen, ref, actual, mono, color;
static int    bpp, marking;
static BYTE  *ref_bits, *actual_bits, *back_bits;
static int    stride;
static HBRUSH solid, mono_brush, color_brush;
static HFONT  font;
static struct {
    BITMAPINFOHEADER header;
    RGBQUAD          colors[256];
} info;

void *
memset(void *dst, int value, size_t count)
{
    unsigned char *p = dst;
    while (count--)
        *p++ = (unsigned char) value;
    return dst;
}

static void
log_text(const char *text)
{
    DWORD written;
    WriteFile(log_file, text, lstrlenA(text), &written, NULL);
    FlushFileBuffers(log_file);
}

/* Representable exactly in RGB565, so that neither side dithers. */
static COLORREF
rgb565(int r, int g, int b)
{
    return RGB((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2));
}

/* The 8-bit cases are limited to static palette colours. */
static COLORREF
pick(int n)
{
    static const COLORREF fixed[8] = {
        RGB(0, 0, 0), RGB(255, 255, 255), RGB(255, 0, 0), RGB(0, 255, 0),
        RGB(0, 0, 255), RGB(255, 255, 0), RGB(0, 255, 255), RGB(255, 0, 255)
    };
    if (bpp == 8)
        return fixed[n & 7];
    return rgb565((n * 7 + 3) & 31, (n * 13 + 5) & 63, (n * 11 + 9) & 31);
}

static void
mark(int value)
{
    if (marking)
        __asm__ volatile("movw $0x3ce, %%dx\n\t"
                         "movb $0xef, %%al\n\t"
                         "outb %%al, %%dx\n\t"
                         "incw %%dx\n\t"
                         "movb %0, %%al\n\t"
                         "outb %%al, %%dx"
                         :
                         : "q"((BYTE) value)
                         : "eax", "edx");
}

static void
fill(HDC dc, int x, int y, int w, int h, HBRUSH brush, DWORD rop)
{
    SelectObject(dc, brush);
    PatBlt(dc, x, y, w, h, rop);
}

/* All 16 ternary codes that use only the pattern and the destination. */
static const DWORD pattern_rops[16] = {
    0x000042, 0x0500a9, 0x0a0329, 0x0f0001, 0x500325, 0x550009, 0x5a0049, 0x5f00e9,
    0xa000c9, 0xa50065, 0xaa0029, 0xaf0229, 0xf00021, 0xf50225, 0xfa0089, 0xff0062
};
/* And those that use only the source and the destination. */
static const DWORD source_rops[14] = {
    0x1100a6, 0x220326, 0x330008, 0x440328, 0x660046, 0x7700e6, 0x8800c6,
    0x990066, 0xbb0226, 0xcc0020, 0xdd0228, 0xee0086, 0x000042, 0xff0062
};
/* Source, pattern and destination together. */
static const DWORD ternary_rops[6] = {
    0xc000ca, 0xfb0a09, 0xb8074a, 0xe20746, 0x960169, 0xca0749
};

static const int widths[10] = { 1, 2, 3, 4, 5, 7, 8, 9, 33, 101 };

static void
case_background(HDC dc, int arg)
{
    (void) dc;
    (void) arg;
}

static void
case_fill_rop(HDC dc, int arg)
{
    fill(dc, 13, 9, 101, 37, solid, pattern_rops[arg]);
    fill(dc, 200, 60, 3, 50, solid, pattern_rops[arg]);
}

static void
case_fill_widths(HDC dc, int arg)
{
    int i;
    for (i = 0; i < 10; i++)
        fill(dc, 1 + i * 3, 1 + i * 20, widths[i], 1 + i, solid, arg ? PATINVERT : PATCOPY);
    fill(dc, 140, 5, 244, 1, solid, arg ? PATINVERT : PATCOPY);
    fill(dc, 140, 10, 1, 240, solid, arg ? PATINVERT : PATCOPY);
}

static void
case_pattern(HDC dc, int arg)
{
    static const DWORD rops[4] = { PATCOPY, PATINVERT, 0x500325, 0xa000c9 };
    HBRUSH             brush   = (arg < 4) ? mono_brush : color_brush;

    SetTextColor(dc, pick(2));
    SetBkColor(dc, pick(5));
    fill(dc, 11, 7, 173, 61, brush, rops[arg & 3]);
    fill(dc, 205, 75, 3, 90, brush, rops[arg & 3]);
    fill(dc, 3, 90, 65, 2, brush, rops[arg & 3]);
}

static void
case_hatch(HDC dc, int arg)
{
    HBRUSH brush = CreateHatchBrush(arg, pick(3));

    SetBkColor(dc, pick(4));
    SetBkMode(dc, arg & 1 ? TRANSPARENT : OPAQUE);
    fill(dc, 21, 13, 190, 101, brush, PATCOPY);
    SelectObject(dc, solid);
    DeleteObject(brush);
}

/* Overlapping copies in eight directions, including none vertically or horizontally. */
static void
case_copy_direction(HDC dc, int arg)
{
    static const int dx[8] = { 5, -5, 0, 0, 7, -7, 7, -7 };
    static const int dy[8] = { 0, 0, 5, -5, 3, 3, -3, -3 };

    BitBlt(dc, 40 + dx[arg], 40 + dy[arg], 151, 97, dc, 40, 40, SRCCOPY);
    BitBlt(dc, 250 + dx[arg], 150 + dy[arg], 3, 33, dc, 250, 150, SRCCOPY);
}

static void
case_copy_rop(HDC dc, int arg)
{
    BitBlt(dc, 201, 11, 99, 45, dc, 3, 2, source_rops[arg]);
    BitBlt(dc, 41, 133, 99, 45, dc, 33, 121, source_rops[arg]);
}

static void
case_copy_ternary(HDC dc, int arg)
{
    SelectObject(dc, solid);
    BitBlt(dc, 201, 11, 99, 45, dc, 3, 2, ternary_rops[arg]);
    SelectObject(dc, mono_brush);
    SetTextColor(dc, pick(2));
    SetBkColor(dc, pick(5));
    BitBlt(dc, 41, 133, 99, 45, dc, 3, 2, ternary_rops[arg]);
}

static void
case_upload(HDC dc, int arg)
{
    int i;
    for (i = 0; i < 10; i++)
        SetDIBitsToDevice(dc, 2 + i * 3 + arg, 3 + i * 22, widths[i], 17, 0, 0, 0, AREA_H,
                          back_bits, (BITMAPINFO *) &info, DIB_RGB_COLORS);
    SetDIBitsToDevice(dc, 150 + arg, 20, 201, 99, 5, 0, 0, AREA_H,
                      back_bits, (BITMAPINFO *) &info, DIB_RGB_COLORS);
}

static void
case_memory_blt(HDC dc, int arg)
{
    int i;
    SelectObject(dc, solid);
    for (i = 0; i < 10; i++)
        BitBlt(dc, 1 + i * 3, 2 + i * 22, widths[i], 17, color, i, i, source_rops[arg]);
    BitBlt(dc, 151, 21, 130, 100, color, 3, 4, source_rops[arg]);
}

static void
case_mono_blt(HDC dc, int arg)
{
    static const DWORD rops[6] = { SRCCOPY, SRCAND, SRCPAINT, SRCINVERT, 0xb8074a, 0xe20746 };
    int                i;

    SelectObject(dc, solid);
    SetTextColor(dc, pick(2));
    SetBkColor(dc, pick(4));
    for (i = 0; i < 10; i++)
        BitBlt(dc, 1 + i * 5, 2 + i * 22, widths[i], 17, mono, i, i, rops[arg]);
    BitBlt(dc, 151, 21, 130, 100, mono, 3, 4, rops[arg]);
}

static void
case_text(HDC dc, int arg)
{
    static const char text[] = "The quick brown fox jumps over the lazy dog 0123456789";
    RECT              clip   = { 37, 33, 290, 201 };
    int               i;

    SelectObject(dc, arg & 4 ? font : GetStockObject(SYSTEM_FONT));
    SetTextColor(dc, pick(2));
    SetBkColor(dc, pick(5));
    SetBkMode(dc, arg & 1 ? TRANSPARENT : OPAQUE);
    for (i = 0; i < 9; i++)
        ExtTextOutA(dc, i * 3 - 5, 5 + i * 27, arg & 2 ? ETO_CLIPPED : 0,
                    arg & 2 ? &clip : NULL, text + i, lstrlenA(text + i), NULL);
}

static void
case_lines(HDC dc, int arg)
{
    static const int styles[4] = { PS_SOLID, PS_DOT, PS_SOLID, PS_SOLID };
    HPEN             pen       = CreatePen(styles[arg], arg == 3 ? 5 : 0, pick(2));
    int              i;

    SetROP2(dc, arg == 2 ? R2_XORPEN : R2_COPYPEN);
    SelectObject(dc, pen);
    for (i = 0; i < 24; i++) {
        MoveToEx(dc, 190, 126, NULL);
        LineTo(dc, i < 12 ? i * 34 : 370 - (i - 12) * 34, i < 12 ? 3 : 250);
    }
    MoveToEx(dc, 5, 100, NULL);
    LineTo(dc, 370, 100);
    MoveToEx(dc, 100, 5, NULL);
    LineTo(dc, 100, 250);
    SetROP2(dc, R2_COPYPEN);
    SelectObject(dc, GetStockObject(BLACK_PEN));
    DeleteObject(pen);
}

static void
case_shapes(HDC dc, int arg)
{
    static const POINT points[5] = {
        { 30,  200 },
        { 90,  40  },
        { 150, 230 },
        { 20,  90  },
        { 200, 100 }
    };
    RECT rect = { 260, 20, 351, 90 };

    HBRUSH brush = arg % 3 == 0 ? solid : arg % 3 == 1 ? mono_brush
                                                       : color_brush;
    HBRUSH hatch = CreateHatchBrush(HS_DIAGCROSS, pick(3));

    /* Solid, mono and colour brushes; then moved origins, a destination ROP and hatches. */
    if (arg >= 9)
        brush = hatch;
    SetBkMode(dc, arg == 9 ? TRANSPARENT : OPAQUE);
    if (arg >= 3 && arg < 6) {
        /* Win9x applies the origin to brushes selected afterwards. */
        UnrealizeObject(brush);
        SetBrushOrgEx(dc, 3, 5, NULL);
    }
    if (arg >= 6 && arg < 9)
        SetROP2(dc, R2_XORPEN);
    SetTextColor(dc, pick(2));
    SetBkColor(dc, pick(5));
    SelectObject(dc, GetStockObject(BLACK_PEN));
    SelectObject(dc, brush);
    Polygon(dc, points, 5);
    Ellipse(dc, 180, 110, 330, 240);
    RoundRect(dc, 210, 30, 250, 100, 15, 15);
    Rectangle(dc, 340, 100, 380, 250);
    FrameRect(dc, &rect, solid);
    InvertRect(dc, &rect);
    DrawFocusRect(dc, &rect);
    if (bpp != 8) /* Icon colour matching differs on a palettised DIB section. */
        DrawIcon(dc, 7, 3, LoadIconA(NULL, IDI_EXCLAMATION));
    SelectObject(dc, solid);
    if (arg >= 3 && arg < 6) {
        /* Do not leave a shifted realisation behind for later cases. */
        SetBrushOrgEx(dc, 0, 0, NULL);
        UnrealizeObject(brush);
    }
    DeleteObject(hatch);
}

static void
case_clip(HDC dc, int arg)
{
    SaveDC(dc);
    IntersectClipRect(dc, 33, 29, 251, 187);
    ExcludeClipRect(dc, 90, 61, 147, 119);
    switch (arg) {
        case 0:
            fill(dc, 0, 0, AREA_W, AREA_H, solid, PATCOPY);
            break;
        case 1:
            BitBlt(dc, 11, 9, 300, 200, dc, 0, 0, SRCCOPY);
            break;
        case 2:
            case_upload(dc, 30);
            break;
        case 3:
            case_text(dc, 0);
            break;
        case 4:
            case_mono_blt(dc, 0);
            break;
        case 5:
            fill(dc, 0, 0, AREA_W, AREA_H, color_brush, PATCOPY);
            break;
        default:
            case_memory_blt(dc, 9);
            break;
    }
    RestoreDC(dc, -1);
}

static void
case_scroll(HDC dc, int arg)
{
    RECT rect = { 17, 23, 331, 233 };

    ScrollDC(dc, arg & 1 ? -9 : 9, arg & 2 ? -16 : 16, &rect, &rect, NULL, NULL);
}

static const struct {
    const char *name;
    void (*draw)(HDC dc, int arg);
    int count;
} cases[] = {
    { "background",     case_background,     1  },
    { "fill-rop",       case_fill_rop,       16 },
    { "fill-widths",    case_fill_widths,    2  },
    { "pattern",        case_pattern,        8  },
    { "hatch",          case_hatch,          6  },
    { "copy-direction", case_copy_direction, 8  },
    { "copy-rop",       case_copy_rop,       14 },
    { "copy-ternary",   case_copy_ternary,   6  },
    { "upload",         case_upload,         2  },
    { "memory-blt",     case_memory_blt,     14 },
    { "mono-blt",       case_mono_blt,       6  },
    { "text",           case_text,           8  },
    { "lines",          case_lines,          4  },
    { "shapes",         case_shapes,         11 },
    { "clip",           case_clip,           7  },
    { "scroll",         case_scroll,         4  }
};

static HBITMAP
make_dib(BYTE **bits)
{
    return CreateDIBSection(screen, (BITMAPINFO *) &info, DIB_RGB_COLORS, (void **) bits, NULL, 0);
}

static int
setup(void)
{
    static const WORD checker[8] = { 0xcc, 0x66, 0x33, 0x99, 0xf0, 0x81, 0x18, 0x0f };
    HBITMAP           back, bitmap;
    HDC               pattern_dc;
    int               i, x, y;

    info.header.biSize     = sizeof(info.header);
    info.header.biWidth    = AREA_W;
    info.header.biHeight   = -AREA_H;
    info.header.biPlanes   = 1;
    info.header.biBitCount = bpp;
    if (bpp == 16) {
        DWORD *masks              = (DWORD *) info.colors;
        info.header.biCompression = BI_BITFIELDS;
        masks[0]                  = 0xf800;
        masks[1]                  = 0x07e0;
        masks[2]                  = 0x001f;
    } else {
        PALETTEENTRY entries[256];
        GetSystemPaletteEntries(screen, 0, 256, entries);
        for (i = 0; i < 256; i++) {
            info.colors[i].rgbRed   = entries[i].peRed;
            info.colors[i].rgbGreen = entries[i].peGreen;
            info.colors[i].rgbBlue  = entries[i].peBlue;
        }
    }
    stride = AREA_W * (bpp / 8);
    ref    = CreateCompatibleDC(screen);
    actual = CreateCompatibleDC(screen);
    color  = CreateCompatibleDC(screen);
    mono   = CreateCompatibleDC(screen);
    SelectObject(ref, make_dib(&ref_bits));
    SelectObject(actual, make_dib(&actual_bits));
    back = make_dib(&back_bits);
    if (!back || !ref_bits || !actual_bits)
        return 0;
    for (y = 0; y < AREA_H; y++)
        for (x = 0; x < AREA_W; x++) {
            BYTE *p = back_bits + y * stride + x * (bpp / 8);
            if (bpp == 16) {
                WORD value = (WORD) ((x * 109 + y * 397) ^ (x * 31 + y * 2053));
                p[0]       = (BYTE) value;
                p[1]       = (BYTE) (value >> 8);
            } else {
                /* The static colours: indices 0-9 and 246-255. */
                int n = (x / 3 + y / 5 + (x * y) / 97) % 20;
                *p    = (BYTE) (n < 10 ? n : 236 + n);
            }
        }
    bitmap = CreateCompatibleBitmap(screen, AREA_W, AREA_H);
    SelectObject(color, bitmap);
    SetDIBitsToDevice(color, 0, 0, AREA_W, AREA_H, 0, 0, 0, AREA_H, back_bits,
                      (BITMAPINFO *) &info, DIB_RGB_COLORS);

    SelectObject(mono, CreateBitmap(AREA_W, AREA_H, 1, 1, NULL));
    PatBlt(mono, 0, 0, AREA_W, AREA_H, BLACKNESS);
    for (i = 0; i < 60; i++)
        PatBlt(mono, (i * 29) % 300, (i * 47) % 220, 1 + i % 17, 1 + i % 11, DSTINVERT);

    mono_brush = CreatePatternBrush(CreateBitmap(8, 8, 1, 1, checker));
    bitmap     = CreateCompatibleBitmap(screen, 8, 8);
    pattern_dc = CreateCompatibleDC(screen);
    SelectObject(pattern_dc, bitmap);
    for (y = 0; y < 8; y++)
        for (x = 0; x < 8; x++)
            SetPixel(pattern_dc, x, y, pick((x + y * 3) / 2));
    DeleteDC(pattern_dc);
    color_brush = CreatePatternBrush(bitmap);
    solid       = CreateSolidBrush(pick(6));
    font        = CreateFontA(-23, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, ANSI_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY,
                              DEFAULT_PITCH, "Times New Roman");
    return 1;
}

static int
has_word(const char *line, const char *word)
{
    int length = lstrlenA(word);

    for (; *line; line++)
        if (*line == ' ') {
            const char *a = line + 1, *b = word;
            while (*b && *a == *b)
                a++, b++;
            if (b == word + length && (!*a || *a == ' '))
                return 1;
        }
    return 0;
}

static void
pump(void)
{
    MSG message;
    Sleep(1000);
    while (PeekMessageA(&message, NULL, 0, 0, PM_REMOVE))
        DispatchMessageA(&message);
}

/* Palette indices with the same colour are equivalent. */
static DWORD
value_at(const BYTE *bits, int x, int y)
{
    const BYTE *p = bits + y * stride + x * (bpp / 8);
    if (bpp == 16)
        return p[0] | (p[1] << 8);
    return *(const DWORD *) &info.colors[*p] & 0xffffff;
}

static int
run_case(int number, const char *name, void (*draw)(HDC dc, int arg), int arg)
{
    char  line[200];
    DWORD got = 0, wanted = 0, count = 0;
    int   left = AREA_W, top = AREA_H, right = 0, bottom = 0, x, y;
    HDC   targets[2] = { ref, screen };
    int   i;

    wsprintfA(line, "BEGIN %d %s %d\r\n", number, name, arg);
    log_text(line);
    for (i = 0; i < 2; i++) {
        HDC dc = targets[i];
        SetDIBitsToDevice(dc, 0, 0, AREA_W, AREA_H, 0, 0, 0, AREA_H, back_bits,
                          (BITMAPINFO *) &info, DIB_RGB_COLORS);
        SaveDC(dc);
        GdiFlush();
        if (i)
            mark(number);
        draw(dc, arg);
        GdiFlush();
        RestoreDC(dc, -1);
    }
    BitBlt(actual, 0, 0, AREA_W, AREA_H, screen, 0, 0, SRCCOPY);
    GdiFlush();
    for (y = 0; y < AREA_H; y++)
        for (x = 0; x < AREA_W; x++) {
            DWORD a = value_at(actual_bits, x, y), b = value_at(ref_bits, x, y);
            if (a == b)
                continue;
            if (!count++) {
                got    = a;
                wanted = b;
            }
            left   = x < left ? x : left;
            top    = y < top ? y : top;
            right  = x > right ? x : right;
            bottom = y > bottom ? y : bottom;
        }
    if (count)
        wsprintfA(line, "FAIL %d %s %d pixels=%lu box=%d,%d-%d,%d got=%06lx wanted=%06lx\r\n",
                  number, name, arg, count, left, top, right, bottom, got, wanted);
    else
        wsprintfA(line, "OK %d\r\n", number);
    log_text(line);
    if (count && dump_file) {
        DWORD written;
        WriteFile(dump_file, &number, sizeof(number), &written, NULL);
        WriteFile(dump_file, ref_bits, stride * AREA_H, &written, NULL);
        WriteFile(dump_file, actual_bits, stride * AREA_H, &written, NULL);
    }
    return count != 0;
}

void WINAPI
start(void)
{
    WNDCLASSA   window_class;
    HWND        window;
    char        line[80];
    const char *command = GetCommandLineA();
    int         number = 0, failures = 0, i, arg;

    marking  = has_word(command, "mark");
    log_file = CreateFileA("C:\\NMGDI.TXT", GENERIC_WRITE, FILE_SHARE_READ, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (log_file == INVALID_HANDLE_VALUE)
        ExitProcess(10);
    if (has_word(command, "dump"))
        dump_file = CreateFileA("C:\\NMGDI.BIN", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, NULL);
    if (has_word(command, "8")) {
        DEVMODEA mode;
        memset(&mode, 0, sizeof(mode));
        mode.dmSize       = sizeof(mode);
        mode.dmFields     = DM_BITSPERPEL;
        mode.dmBitsPerPel = 8;
        if (ChangeDisplaySettingsA(&mode, 0) != DISP_CHANGE_SUCCESSFUL) {
            log_text("8 BPP MODE CHANGE FAILED\r\n");
            ExitProcess(3);
        }
    }
    memset(&window_class, 0, sizeof(window_class));
    window_class.lpfnWndProc   = DefWindowProcA;
    window_class.hInstance     = GetModuleHandleA(NULL);
    window_class.hbrBackground = GetStockObject(BLACK_BRUSH);
    window_class.lpszClassName = "nmgdi";
    RegisterClassA(&window_class);
    window = CreateWindowExA(WS_EX_TOPMOST, "nmgdi", "nmgdi", WS_POPUP | WS_VISIBLE, 0, 0,
                             GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
                             NULL, NULL, window_class.hInstance, NULL);
    SetForegroundWindow(window);
    UpdateWindow(window);
    pump();
    screen = GetDC(window);
    bpp    = GetDeviceCaps(screen, BITSPIXEL) * GetDeviceCaps(screen, PLANES);
    wsprintfA(line, "DISPLAY %dx%d bpp=%d\r\n", GetDeviceCaps(screen, HORZRES),
              GetDeviceCaps(screen, VERTRES), bpp);
    log_text(line);
    if ((bpp != 8 && bpp != 16) || !setup()) {
        log_text("SETUP FAILED\r\n");
        ExitProcess(2);
    }
    for (i = 0; i < (int) (sizeof(cases) / sizeof(cases[0])); i++)
        for (arg = 0; arg < cases[i].count; arg++)
            failures += run_case(++number, cases[i].name, cases[i].draw, arg);
    wsprintfA(line, "DONE cases=%d failures=%d\r\n", number, failures);
    log_text(line);
    if (dump_file)
        CloseHandle(dump_file);
    CloseHandle(log_file);
    ReleaseDC(window, screen);
    DestroyWindow(window);
    ExitProcess(failures ? 1 : 0);
}
