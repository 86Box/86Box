/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Button-grid layout definitions for all emulated keyboards.
 */
#include "qt_softkeyboard.hpp"

#include <QCoreApplication>

#include <algorithm>

namespace {

static void
addK(SoftLayoutSpec &out, int col, int row, int colSpan, int rowSpan,
     uint16_t scan, const char *name, const char *label,
     SoftKeyKind kind = SoftKeyKind::Normal, bool dup = false)
{
    SoftKeySpec k {};
    k.col               = col;
    k.row               = row;
    k.colSpan           = colSpan;
    k.rowSpan           = rowSpan;
    k.scan              = scan;
    k.kind              = kind;
    k.isDuplicateVisual = dup;
    k.name              = name;
    k.label             = label;
    out.keys.push_back(k);
    out.totalCols = std::max(out.totalCols, col + colSpan);
}

/* Standard 101/104/102/105/JIS/KSC/ABNT2/AX/5576 function row (row 0, height 2) */
static void
addStdFuncRow(SoftLayoutSpec &out, bool withSysKeys)
{
    addK(out, 0, 0, 8, 2, 0x001, "Esc", "Esc");
    for (int i = 0; i < 4; i++) {
        static const char *const fn[4] = { "F1", "F2", "F3", "F4" };
        addK(out, 16 + i * 8, 0, 8, 2, static_cast<uint16_t>(0x03b + i), fn[i], fn[i]);
    }
    for (int i = 0; i < 4; i++) {
        static const char *const fn[4] = { "F5", "F6", "F7", "F8" };
        addK(out, 52 + i * 8, 0, 8, 2, static_cast<uint16_t>(0x03f + i), fn[i], fn[i]);
    }
    static const char *const fn3[4]  = { "F9", "F10", "F11", "F12" };
    static const uint16_t    sc3[4]  = { 0x043, 0x044, 0x057, 0x058 };
    for (int i = 0; i < 4; i++)
        addK(out, 88 + i * 8, 0, 8, 2, sc3[i], fn3[i], fn3[i]);

    if (withSysKeys) {
        addK(out, 124, 0, 8, 2, 0x137, "Print Screen", "PrtSc");
        addK(out, 132, 0, 8, 2, 0x046, "Scroll Lock", "ScrLk");
        addK(out, 140, 0, 8, 2, 0x145, "Pause / Break", "Pause");
    }
}

/* Standard 6-key nav cluster + inverted-T arrows starting at col=baseCol, row=baseRow */
static void
addStdNavCluster(SoftLayoutSpec &out, int baseCol, int baseRow)
{
    addK(out, baseCol + 0, baseRow + 0, 8, 2, 0x152, "Insert", "Ins");
    addK(out, baseCol + 8, baseRow + 0, 8, 2, 0x147, "Home", "Home");
    addK(out, baseCol + 16, baseRow + 0, 8, 2, 0x149, "Page Up", "PgUp");

    addK(out, baseCol + 0, baseRow + 2, 8, 2, 0x153, "Delete", "Del");
    addK(out, baseCol + 8, baseRow + 2, 8, 2, 0x14f, "End", "End");
    addK(out, baseCol + 16, baseRow + 2, 8, 2, 0x151, "Page Down", "PgDn");

    addK(out, baseCol + 8, baseRow + 6, 8, 2, 0x148, "Up", "\u2191");
    addK(out, baseCol + 0, baseRow + 8, 8, 2, 0x14b, "Left", "\u2190");
    addK(out, baseCol + 8, baseRow + 8, 8, 2, 0x150, "Down", "\u2193");
    addK(out, baseCol + 16, baseRow + 8, 8, 2, 0x14d, "Right", "\u2192");
}

/* Standard 17-key AT/PS2/USB numpad starting at col=baseCol, row=baseRow */
static void
addStdNumpad(SoftLayoutSpec &out, int baseCol, int baseRow, bool abnt2Split = false)
{
    addK(out, baseCol + 0, baseRow + 0, 8, 2, 0x045, "Num Lock", "Num");
    addK(out, baseCol + 8, baseRow + 0, 8, 2, 0x135, "Numpad /", "/");
    addK(out, baseCol + 16, baseRow + 0, 8, 2, 0x037, "Numpad *", "*");
    addK(out, baseCol + 24, baseRow + 0, 8, 2, 0x04a, "Numpad -", "-");

    addK(out, baseCol + 0, baseRow + 2, 8, 2, 0x047, "Numpad 7", "7");
    addK(out, baseCol + 8, baseRow + 2, 8, 2, 0x048, "Numpad 8", "8");
    addK(out, baseCol + 16, baseRow + 2, 8, 2, 0x049, "Numpad 9", "9");
    if (abnt2Split) {
        addK(out, baseCol + 24, baseRow + 2, 8, 2, 0x04e, "Numpad +", "+");
        addK(out, baseCol + 24, baseRow + 4, 8, 2, 0x07e, "Numpad .", ".");
    } else {
        addK(out, baseCol + 24, baseRow + 2, 8, 4, 0x04e, "Numpad +", "+");
    }

    addK(out, baseCol + 0, baseRow + 4, 8, 2, 0x04b, "Numpad 4", "4");
    addK(out, baseCol + 8, baseRow + 4, 8, 2, 0x04c, "Numpad 5", "5");
    addK(out, baseCol + 16, baseRow + 4, 8, 2, 0x04d, "Numpad 6", "6");

    addK(out, baseCol + 0, baseRow + 6, 8, 2, 0x04f, "Numpad 1", "1");
    addK(out, baseCol + 8, baseRow + 6, 8, 2, 0x050, "Numpad 2", "2");
    addK(out, baseCol + 16, baseRow + 6, 8, 2, 0x051, "Numpad 3", "3");
    addK(out, baseCol + 24, baseRow + 6, 8, 4, 0x11c, "Numpad Enter", "Ent");

    addK(out, baseCol + 0, baseRow + 8, 16, 2, 0x052, "Numpad 0", "0");
    addK(out, baseCol + 16, baseRow + 8, 8, 2, 0x053, abnt2Split ? "Numpad ," : "Numpad .", abnt2Split ? "," : ".");
}

/* Standard ANSI main block (cols 0..119, rows r..r+9) */
static void
addAnsiMainBlock(SoftLayoutSpec &out, int r, bool hasMetaKeys, bool kscKorean = false)
{
    static const char *const numL[12] = {
        "!\n1", "@\n2", "#\n3", "$\n4", "%\n5", "^\n6", "&\n7", "*\n8", "(\n9", ")\n0", "_\n-", "+\n="
    };
    static const char *const numN[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "=" };
    addK(out, 0, r, 8, 2, 0x029, "` ~", "~\n`");
    for (int i = 0; i < 12; i++)
        addK(out, 8 + i * 8, r, 8, 2, static_cast<uint16_t>(0x002 + i), numN[i], numL[i]);
    addK(out, 104, r, 16, 2, 0x00e, "Backspace", "BkSp");

    static const char *const qRow[10]    = { "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P" };
    static const char *const qRowKsc[10] = {
        "Q\n\u3142", "W\n\u3148", "E\n\u3137", "R\n\u3131", "T\n\u3145",
        "Y\n\u315b", "U\n\u3155", "I\n\u3151", "O\n\u3150", "P\n\u3154"
    };
    addK(out, 0, r + 2, 12, 2, 0x00f, "Tab", "Tab");
    for (int i = 0; i < 10; i++)
        addK(out, 12 + i * 8, r + 2, 8, 2, static_cast<uint16_t>(0x010 + i), qRow[i], kscKorean ? qRowKsc[i] : qRow[i]);
    addK(out, 92, r + 2, 8, 2, 0x01a, "[", "{\n[");
    addK(out, 100, r + 2, 8, 2, 0x01b, "]", "}\n]");
    addK(out, 108, r + 2, 12, 2, 0x02b, kscKorean ? "\u20a9 |" : "\\ |", kscKorean ? "|\n\u20a9" : "|\n\\");

    static const char *const aRow[9]    = { "A", "S", "D", "F", "G", "H", "J", "K", "L" };
    static const char *const aRowKsc[9] = {
        "A\n\u3141", "S\n\u3134", "D\n\u3147", "F\n\u3139", "G\n\u314e",
        "H\n\u3157", "J\n\u3153", "K\n\u314f", "L\n\u3163"
    };
    addK(out, 0, r + 4, 14, 2, 0x03a, "Caps Lock", "Caps");
    for (int i = 0; i < 9; i++)
        addK(out, 14 + i * 8, r + 4, 8, 2, static_cast<uint16_t>(0x01e + i), aRow[i], kscKorean ? aRowKsc[i] : aRow[i]);
    addK(out, 86, r + 4, 8, 2, 0x027, ";", ":\n;");
    addK(out, 94, r + 4, 8, 2, 0x028, "'", "\"\n'");
    addK(out, 102, r + 4, 18, 2, 0x01c, "Enter", "Enter");

    static const char *const zRow[7]    = { "Z", "X", "C", "V", "B", "N", "M" };
    static const char *const zRowKsc[7] = {
        "Z\n\u314b", "X\n\u314c", "C\n\u314a", "V\n\u314d", "B\n\u3160", "N\n\u315c", "M\n\u3161"
    };
    addK(out, 0, r + 6, 18, 2, 0x02a, "Left Shift", "Shift", SoftKeyKind::Modifier);
    for (int i = 0; i < 7; i++)
        addK(out, 18 + i * 8, r + 6, 8, 2, static_cast<uint16_t>(0x02c + i), zRow[i], kscKorean ? zRowKsc[i] : zRow[i]);
    addK(out, 74, r + 6, 8, 2, 0x033, ",", "<\n,");
    addK(out, 82, r + 6, 8, 2, 0x034, ".", ">\n.");
    addK(out, 90, r + 6, 8, 2, 0x035, "/", "?\n/");
    addK(out, 98, r + 6, 22, 2, 0x036, "Right Shift", "Shift", SoftKeyKind::Modifier);

    if (kscKorean) {
        addK(out, 0, r + 8, 10, 2, 0x01d, "Left Ctrl", "Ctrl", SoftKeyKind::Modifier);
        addK(out, 10, r + 8, 10, 2, 0x15b, "Left Meta", "Meta", SoftKeyKind::Modifier);
        addK(out, 20, r + 8, 10, 2, 0x038, "Left Alt", "Alt", SoftKeyKind::Modifier);
        addK(out, 30, r + 8, 10, 2, 0x0f1, "Hanja", "\ud55c\uc790");
        addK(out, 40, r + 8, 30, 2, 0x039, "Space", "");
        addK(out, 70, r + 8, 10, 2, 0x0f2, "Hangul", "\ud55c/\uc601");
        addK(out, 80, r + 8, 10, 2, 0x138, "Right Alt", "Alt", SoftKeyKind::Modifier);
        addK(out, 90, r + 8, 10, 2, 0x15c, "Right Meta", "Meta", SoftKeyKind::Modifier);
        addK(out, 100, r + 8, 10, 2, 0x15d, "Menu", "Menu");
        addK(out, 110, r + 8, 10, 2, 0x11d, "Right Ctrl", "Ctrl", SoftKeyKind::Modifier);
    } else if (hasMetaKeys) {
        addK(out, 0, r + 8, 10, 2, 0x01d, "Left Ctrl", "Ctrl", SoftKeyKind::Modifier);
        addK(out, 10, r + 8, 10, 2, 0x15b, "Left Meta", "Meta", SoftKeyKind::Modifier);
        addK(out, 20, r + 8, 10, 2, 0x038, "Left Alt", "Alt", SoftKeyKind::Modifier);
        addK(out, 30, r + 8, 50, 2, 0x039, "Space", "");
        addK(out, 80, r + 8, 10, 2, 0x138, "Right Alt", "Alt", SoftKeyKind::Modifier);
        addK(out, 90, r + 8, 10, 2, 0x15c, "Right Meta", "Meta", SoftKeyKind::Modifier);
        addK(out, 100, r + 8, 10, 2, 0x15d, "Menu", "Menu");
        addK(out, 110, r + 8, 10, 2, 0x11d, "Right Ctrl", "Ctrl", SoftKeyKind::Modifier);
    } else {
        addK(out, 0, r + 8, 12, 2, 0x01d, "Left Ctrl", "Ctrl", SoftKeyKind::Modifier);
        addK(out, 12, r + 8, 12, 2, 0x038, "Left Alt", "Alt", SoftKeyKind::Modifier);
        addK(out, 24, r + 8, 72, 2, 0x039, "Space", "");
        addK(out, 96, r + 8, 12, 2, 0x138, "Right Alt", "Alt", SoftKeyKind::Modifier);
        addK(out, 108, r + 8, 12, 2, 0x11d, "Right Ctrl", "Ctrl", SoftKeyKind::Modifier);
    }
}

/* Standard ISO / ABNT2 main block (cols 0..119, rows r..r+9) */
static void
addIsoMainBlock(SoftLayoutSpec &out, int r, bool hasMetaKeys, bool abnt2 = false, bool lk250 = false)
{
    static const char *const numL[12] = {
        "!\n1", "\"\n2", "#\n3", "$\n4", "%\n5", "&\n6", "/\n7", "(\n8", ")\n9", "=\n0", "?\n-", "+\n="
    };
    static const char *const numLAbnt2[12] = {
        "!\n1", "@\n2", "#\n3", "$\n4", "%\n5", "\u00a8\n6", "&\n7", "*\n8", "(\n9", ")\n0", "_\n-", "+\n="
    };
    static const char *const numN[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "=" };
    addK(out, 0, r, 8, 2, 0x029, abnt2 ? "' \"" : "` ~", abnt2 ? "\"\n'" : "~\n`");
    for (int i = 0; i < 12; i++)
        addK(out, 8 + i * 8, r, 8, 2, static_cast<uint16_t>(0x002 + i), numN[i], abnt2 ? numLAbnt2[i] : numL[i]);
    addK(out, 104, r, 16, 2, 0x00e, "Backspace", "BkSp");

    static const char *const qRow[10] = { "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P" };
    addK(out, 0, r + 2, 12, 2, 0x00f, "Tab", "Tab");
    for (int i = 0; i < 10; i++)
        addK(out, 12 + i * 8, r + 2, 8, 2, static_cast<uint16_t>(0x010 + i), qRow[i], qRow[i]);
    addK(out, 92, r + 2, 8, 2, 0x01a, abnt2 ? "\u00b4 `" : "[", abnt2 ? "`\n\u00b4" : "{\n[");
    addK(out, 100, r + 2, 10, 2, 0x01b, abnt2 ? "[" : "]", abnt2 ? "{\n[" : "}\n]");
    addK(out, 110, r + 2, 10, 4, 0x01c, "Enter", "Enter");

    static const char *const aRow[9] = { "A", "S", "D", "F", "G", "H", "J", "K", "L" };
    addK(out, 0, r + 4, 14, 2, 0x03a, lk250 ? "Lock" : "Caps Lock", lk250 ? "Lock" : "Caps");
    for (int i = 0; i < 9; i++)
        addK(out, 14 + i * 8, r + 4, 8, 2, static_cast<uint16_t>(0x01e + i), aRow[i], aRow[i]);
    addK(out, 86, r + 4, 8, 2, 0x027, abnt2 ? "\u00c7" : ";", abnt2 ? "\u00c7" : ":\n;");
    addK(out, 94, r + 4, 8, 2, 0x028, abnt2 ? "~ ^" : "'", abnt2 ? "^\n~" : "\"\n'");
    addK(out, 102, r + 4, 8, 2, 0x02b, abnt2 ? "] }" : "# ~", abnt2 ? "}\n]" : "~\n#");

    static const char *const zRow[7] = { "Z", "X", "C", "V", "B", "N", "M" };
    addK(out, 0, r + 6, 10, 2, 0x02a, "Left Shift", "Shift", SoftKeyKind::Modifier);
    addK(out, 10, r + 6, 8, 2, 0x056, abnt2 ? "\\ |" : "< >", abnt2 ? "|\n\\" : ">\n<");
    for (int i = 0; i < 7; i++)
        addK(out, 18 + i * 8, r + 6, 8, 2, static_cast<uint16_t>(0x02c + i), zRow[i], zRow[i]);
    addK(out, 74, r + 6, 8, 2, 0x033, ",", "<\n,");
    addK(out, 82, r + 6, 8, 2, 0x034, ".", ">\n.");
    addK(out, 90, r + 6, 8, 2, 0x035, abnt2 ? "; :" : "/", abnt2 ? ":\n;" : "?\n/");
    if (abnt2) {
        addK(out, 98, r + 6, 8, 2, 0x073, "/ ?", "?\n/");
        addK(out, 106, r + 6, 14, 2, 0x036, "Right Shift", "Shift", SoftKeyKind::Modifier);
    } else {
        addK(out, 98, r + 6, 22, 2, 0x036, "Right Shift", "Shift", SoftKeyKind::Modifier);
    }

    if (hasMetaKeys) {
        addK(out, 0, r + 8, 10, 2, 0x01d, "Left Ctrl", "Ctrl", SoftKeyKind::Modifier);
        addK(out, 10, r + 8, 10, 2, 0x15b, "Left Meta", "Meta", SoftKeyKind::Modifier);
        addK(out, 20, r + 8, 10, 2, 0x038, "Left Alt", "Alt", SoftKeyKind::Modifier);
        addK(out, 30, r + 8, 50, 2, 0x039, "Space", "");
        addK(out, 80, r + 8, 10, 2, 0x138, "AltGr", "AltGr", SoftKeyKind::Modifier);
        addK(out, 90, r + 8, 10, 2, 0x15c, "Right Meta", "Meta", SoftKeyKind::Modifier);
        addK(out, 100, r + 8, 10, 2, 0x15d, "Menu", "Menu");
        addK(out, 110, r + 8, 10, 2, 0x11d, "Right Ctrl", "Ctrl", SoftKeyKind::Modifier);
    } else {
        addK(out, 0, r + 8, 12, 2, 0x01d, "Left Ctrl", "Ctrl", SoftKeyKind::Modifier);
        addK(out, 12, r + 8, 12, 2, 0x038, lk250 ? "Compose" : "Left Alt", lk250 ? "Comp" : "Alt", SoftKeyKind::Modifier);
        addK(out, 24, r + 8, 72, 2, 0x039, "Space", "");
        addK(out, 96, r + 8, 12, 2, 0x138, lk250 ? "Compose" : "AltGr", lk250 ? "Comp" : "AltGr", SoftKeyKind::Modifier);
        addK(out, 108, r + 8, 12, 2, 0x11d, "Right Ctrl", "Ctrl", SoftKeyKind::Modifier);
    }
}

/* JIS / AX / 5576 Japanese main block (cols 0..119, rows r..r+9) */
static void
addJapaneseMainBlock(SoftLayoutSpec &out, int r, int variant /* 0=JIS109, 1=AX, 2=5576 */)
{
    const bool kata = (variant == 1);
    addK(out, 0, r, 8, 2, 0x029, variant == 1 ? "Kanji" : "Hankaku/Zenkaku",
         variant == 1 ? "\u6f22\u5b57" : "\u534a/\u5168");

    static const char *const numK[12] = {
        "!\u30cc\n1", "\"\u30d5\n2", "#\u30a2\n3", "$\u30a6\n4", "%\u30a8\n5", "&\u30aa\n6",
        "'\u30e4\n7", "(\u30e6\n8", ")\u30e8\n9", "\u30f2\u30ef\n0", "=\u30db\n-", "~\u30d8\n^"
    };
    static const char *const numH[12] = {
        "!\u306c\n1", "\"\u3075\n2", "#\u3042\n3", "$\u3046\n4", "%\u3048\n5", "&\u304a\n6",
        "'\u3084\n7", "(\u3086\n8", ")\u3088\n9", "\u3092\u308f\n0", "=\u307b\n-", "~\u3078\n^"
    };
    static const char *const numN[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "^" };
    for (int i = 0; i < 12; i++)
        addK(out, 8 + i * 8, r, 8, 2, static_cast<uint16_t>(0x002 + i), numN[i], kata ? numK[i] : numH[i]);
    addK(out, 104, r, 8, 2, 0x07d, "\u00a5", "|\u30fc\n\u00a5");
    addK(out, 112, r, 8, 2, 0x00e, "Backspace", "BS");

    static const char *const qK[10] = {
        "Q\n\u30bf", "W\n\u30c6", "E\n\u30a4", "R\n\u30b9", "T\n\u30ab",
        "Y\n\u30f3", "U\n\u30ca", "I\n\u30cb", "O\n\u30e9", "P\n\u30bb"
    };
    static const char *const qH[10] = {
        "Q\n\u305f", "W\n\u3066", "E\n\u3044", "R\n\u3059", "T\n\u304b",
        "Y\n\u3093", "U\n\u306a", "I\n\u306b", "O\n\u3089", "P\n\u305b"
    };
    static const char *const qN[10] = { "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P" };
    addK(out, 0, r + 2, 12, 2, 0x00f, "Tab", "Tab");
    for (int i = 0; i < 10; i++)
        addK(out, 12 + i * 8, r + 2, 8, 2, static_cast<uint16_t>(0x010 + i), qN[i], kata ? qK[i] : qH[i]);
    addK(out, 92, r + 2, 8, 2, 0x01a, "@", "`\u309b\n@");
    addK(out, 100, r + 2, 10, 2, 0x01b, "[", "{\u309c\n[");
    addK(out, 110, r + 2, 10, 4, 0x01c, "Enter", "Enter");

    static const char *const aK[9] = {
        "A\n\u30c1", "S\n\u30c8", "D\n\u30b7", "F\n\u30cf", "G\n\u30ad",
        "H\n\u30af", "J\n\u30de", "K\n\u30ce", "L\n\u30ea"
    };
    static const char *const aH[9] = {
        "A\n\u3061", "S\n\u3068", "D\n\u3057", "F\n\u306f", "G\n\u304d",
        "H\n\u304f", "J\n\u307e", "K\n\u306e", "L\n\u308a"
    };
    static const char *const aN[9] = { "A", "S", "D", "F", "G", "H", "J", "K", "L" };
    addK(out, 0, r + 4, 14, 2, 0x03a, variant == 1 ? "Eisuu/Caps" : "Caps Lock",
         variant == 1 ? "\u82f1\u6570" : "Caps");
    for (int i = 0; i < 9; i++)
        addK(out, 14 + i * 8, r + 4, 8, 2, static_cast<uint16_t>(0x01e + i), aN[i], kata ? aK[i] : aH[i]);
    addK(out, 86, r + 4, 8, 2, 0x027, ";", kata ? "+\u30ec\n;" : "+\u308c\n;");
    addK(out, 94, r + 4, 8, 2, 0x028, ":", kata ? "*\u30b1\n:" : "*\u3051\n:");
    addK(out, 102, r + 4, 8, 2, 0x02b, "]", kata ? "}\u30e0\n]" : "}\u3080\n]");

    static const char *const zK[7] = {
        "Z\n\u30c4", "X\n\u30b5", "C\n\u30bd", "V\n\u30d2", "B\n\u30b3", "N\n\u30df", "M\n\u30e2"
    };
    static const char *const zH[7] = {
        "Z\n\u3064", "X\n\u3055", "C\n\u305d", "V\n\u3072", "B\n\u3053", "N\n\u307f", "M\n\u3082"
    };
    static const char *const zN[7] = { "Z", "X", "C", "V", "B", "N", "M" };
    addK(out, 0, r + 6, 18, 2, 0x02a, "Left Shift", "Shift", SoftKeyKind::Modifier);
    for (int i = 0; i < 7; i++)
        addK(out, 18 + i * 8, r + 6, 8, 2, static_cast<uint16_t>(0x02c + i), zN[i], kata ? zK[i] : zH[i]);
    addK(out, 74, r + 6, 8, 2, 0x033, ",", kata ? "<\u30cd\n," : "<\u306d\n,");
    addK(out, 82, r + 6, 8, 2, 0x034, ".", kata ? ">\u30eb\n." : ">\u308b\n.");
    addK(out, 90, r + 6, 8, 2, 0x035, "/", kata ? "?\u30e1\n/" : "?\u3081\n/");
    addK(out, 98, r + 6, 8, 2, 0x073, "Ro", kata ? "_\u30ed\n\\" : "_\u308d\n\\");
    addK(out, 106, r + 6, 14, 2, 0x036, "Right Shift", "Shift", SoftKeyKind::Modifier);

    if (variant == 0) {
        // 109-key JIS
        addK(out, 0, r + 8, 10, 2, 0x01d, "Left Ctrl", "Ctrl", SoftKeyKind::Modifier);
        addK(out, 10, r + 8, 8, 2, 0x15b, "Left Meta", "Meta", SoftKeyKind::Modifier);
        addK(out, 18, r + 8, 8, 2, 0x038, "Left Alt", "Alt", SoftKeyKind::Modifier);
        addK(out, 26, r + 8, 10, 2, 0x07b, "Muhenkan", "\u7121\u5909\u63db");
        addK(out, 36, r + 8, 28, 2, 0x039, "Space", "");
        addK(out, 64, r + 8, 10, 2, 0x079, "Henkan", "\u5909\u63db");
        addK(out, 74, r + 8, 10, 2, 0x070, "Kana", "\u304b\u306a");
        addK(out, 84, r + 8, 8, 2, 0x138, "Right Alt", "Alt", SoftKeyKind::Modifier);
        addK(out, 92, r + 8, 8, 2, 0x15c, "Right Meta", "Meta", SoftKeyKind::Modifier);
        addK(out, 100, r + 8, 10, 2, 0x15d, "Menu", "Menu");
        addK(out, 110, r + 8, 10, 2, 0x11d, "Right Ctrl", "Ctrl", SoftKeyKind::Modifier);
    } else if (variant == 1) {
        // AX
        addK(out, 0, r + 8, 12, 2, 0x01d, "Left Ctrl", "Ctrl", SoftKeyKind::Modifier);
        addK(out, 12, r + 8, 10, 2, 0x038, "Left Alt", "Alt", SoftKeyKind::Modifier);
        addK(out, 22, r + 8, 12, 2, 0x07b, "Muhenkan", "\u7121\u5909\u63db");
        addK(out, 34, r + 8, 36, 2, 0x039, "Space", "");
        addK(out, 70, r + 8, 12, 2, 0x079, "Henkan", "\u5909\u63db");
        addK(out, 82, r + 8, 12, 2, 0x070, "Kana", "\u30ab\u30ca");
        addK(out, 94, r + 8, 12, 2, 0x05c, "AX", "AX");
        addK(out, 106, r + 8, 14, 2, 0x11d, "Right Ctrl", "Ctrl", SoftKeyKind::Modifier);
    } else {
        // 5576 (PS/55 & 5550)
        addK(out, 0, r + 8, 12, 2, 0x01d, "Left Ctrl", "Ctrl", SoftKeyKind::Modifier);
        addK(out, 12, r + 8, 10, 2, 0x038, "Kanji", "\u6f22\u5b57", SoftKeyKind::Modifier);
        addK(out, 22, r + 8, 12, 2, 0x07b, "Muhenkan", "\u7121\u5909\u63db");
        addK(out, 34, r + 8, 36, 2, 0x039, "Space", "");
        addK(out, 70, r + 8, 12, 2, 0x079, "Henkan", "\u5909\u63db");
        addK(out, 82, r + 8, 12, 2, 0x070, "Hiragana", "\u3072\u3089\u304c\u306a");
        addK(out, 94, r + 8, 12, 2, 0x138, "Zenmen", "\u524d\u9762", SoftKeyKind::Modifier);
        addK(out, 106, r + 8, 14, 2, 0x11d, "Right Ctrl", "Ctrl", SoftKeyKind::Modifier);
    }
}

/* PC-9801 Classic (106-key) & PC-9801-119 Extended (109-key) */
static void
buildPc98Layout(SoftLayoutSpec &out, bool extended)
{
    out.gapRow       = 2;
    out.ledMask      = SoftLedCaps | SoftLedKana;
    out.kanaKatakana = !extended;

    // Row 0: Function row
    addK(out, 0, 0, 8, 2, 0x60, "STOP", "STOP");
    addK(out, 8, 0, 8, 2, 0x61, "COPY", "COPY");
    static const char *const fL[10] = {
        "f\u30fb1", "f\u30fb2", "f\u30fb3", "f\u30fb4", "f\u30fb5",
        "f\u30fb6", "f\u30fb7", "f\u30fb8", "f\u30fb9", "f\u30fb10"
    };
    static const char *const fN[10] = { "f.1", "f.2", "f.3", "f.4", "f.5", "f.6", "f.7", "f.8", "f.9", "f.10" };
    for (int i = 0; i < 5; i++)
        addK(out, 18 + i * 10, 0, 10, 2, static_cast<uint16_t>(0x62 + i), fN[i], fL[i]);
    for (int i = 0; i < 5; i++)
        addK(out, 72 + i * 10, 0, 10, 2, static_cast<uint16_t>(0x67 + i), fN[5 + i], fL[5 + i]);
    static const char *const vfL[5] = { "vf\u30fb1", "vf\u30fb2", "vf\u30fb3", "vf\u30fb4", "vf\u30fb5" };
    static const char *const vfN[5] = { "vf.1", "vf.2", "vf.3", "vf.4", "vf.5" };
    for (int i = 0; i < 5; i++)
        addK(out, 126 + i * 10, 0, 10, 2, static_cast<uint16_t>(0x52 + i), vfN[i], vfL[i]);

    const int r = 3;
    // Row 1
    addK(out, 0, r, 8, 2, 0x00, "ESC", "ESC");
    static const char *const nK[13] = {
        "!\u30cc\n1", "\"\u30d5\n2", "#\u30a2\n3", "$\u30a6\n4", "%\u30a8\n5", "&\u30aa\n6",
        "'\u30e4\n7", "(\u30e6\n8", ")\u30e8\n9", "\u30f2\u30ef\n0", "=\u30db\n-", "`\u30d8\n^", "|\u30fc\n\u00a5"
    };
    static const char *const nH[13] = {
        "!\u306c\n1", "\"\u3075\n2", "#\u3042\n3", "$\u3046\n4", "%\u3048\n5", "&\u304a\n6",
        "'\u3084\n7", "(\u3086\n8", ")\u3088\n9", "\u3092\u308f\n0", "=\u307b\n-", "`\u3078\n^", "|\u30fc\n\u00a5"
    };
    static const char *const nN[13] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "^", "\u00a5" };
    for (int i = 0; i < 13; i++)
        addK(out, 8 + i * 8, r, 8, 2, static_cast<uint16_t>(0x01 + i), nN[i], extended ? nH[i] : nK[i]);
    addK(out, 112, r, 10, 2, 0x0e, "BS", "BS");

    // Row 2
    addK(out, 0, r + 2, 12, 2, 0x0f, "TAB", "TAB");
    static const char *const qK[10] = {
        "Q\n\u30bf", "W\n\u30c6", "E\n\u30a4", "R\n\u30b9", "T\n\u30ab",
        "Y\n\u30f3", "U\n\u30ca", "I\n\u30cb", "O\n\u30e9", "P\n\u30bb"
    };
    static const char *const qH[10] = {
        "Q\n\u305f", "W\n\u3066", "E\n\u3044", "R\n\u3059", "T\n\u304b",
        "Y\n\u3093", "U\n\u306a", "I\n\u306b", "O\n\u3089", "P\n\u305b"
    };
    static const char *const qN[10] = { "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P" };
    for (int i = 0; i < 10; i++)
        addK(out, 12 + i * 8, r + 2, 8, 2, static_cast<uint16_t>(0x10 + i), qN[i], extended ? qH[i] : qK[i]);
    addK(out, 92, r + 2, 8, 2, 0x1a, "@", "~\u309b\n@");
    addK(out, 100, r + 2, 10, 2, 0x1b, "[", "{\u309c\n[");
    addK(out, 110, r + 2, 12, 4, 0x1c, "RETURN", extended ? "\u21b5\nEnter" : "\u21b5");

    // Row 3
    addK(out, 0, r + 4, 7, 2, 0x74, "CTRL", "CTRL", SoftKeyKind::Modifier);
    addK(out, 7, r + 4, 7, 2, 0x71, "CAPS", "CAPS", SoftKeyKind::Lock);
    static const char *const aK[9] = {
        "A\n\u30c1", "S\n\u30c8", "D\n\u30b7", "F\n\u30cf", "G\n\u30ad",
        "H\n\u30af", "J\n\u30de", "K\n\u30ce", "L\n\u30ea"
    };
    static const char *const aH[9] = {
        "A\n\u3061", "S\n\u3068", "D\n\u3057", "F\n\u306f", "G\n\u304d",
        "H\n\u304f", "J\n\u307e", "K\n\u306e", "L\n\u308a"
    };
    static const char *const aN[9] = { "A", "S", "D", "F", "G", "H", "J", "K", "L" };
    for (int i = 0; i < 9; i++)
        addK(out, 14 + i * 8, r + 4, 8, 2, static_cast<uint16_t>(0x1d + i), aN[i], extended ? aH[i] : aK[i]);
    addK(out, 86, r + 4, 8, 2, 0x26, ";", extended ? "+\u308c\n;" : "+\u30ec\n;");
    addK(out, 94, r + 4, 8, 2, 0x27, ":", extended ? "*\u3051\n:" : "*\u30b1\n:");
    addK(out, 102, r + 4, 8, 2, 0x28, "]", extended ? "}\u3080\n]" : "}\u30e0\n]");

    // Row 4
    addK(out, 0, r + 6, 18, 2, 0x70, "Left SHIFT", "SHIFT", SoftKeyKind::Modifier);
    static const char *const zK[7] = {
        "Z\n\u30c4", "X\n\u30b5", "C\n\u30bd", "V\n\u30d2", "B\n\u30b3", "N\n\u30df", "M\n\u30e2"
    };
    static const char *const zH[7] = {
        "Z\n\u3064", "X\n\u3055", "C\n\u305d", "V\n\u3072", "B\n\u3053", "N\n\u307f", "M\n\u3082"
    };
    static const char *const zN[7] = { "Z", "X", "C", "V", "B", "N", "M" };
    for (int i = 0; i < 7; i++)
        addK(out, 18 + i * 8, r + 6, 8, 2, static_cast<uint16_t>(0x29 + i), zN[i], extended ? zH[i] : zK[i]);
    addK(out, 74, r + 6, 8, 2, 0x30, ",", extended ? "<\u306d\n," : "<\u30cd\n,");
    addK(out, 82, r + 6, 8, 2, 0x31, ".", extended ? ">\u308b\n." : ">\u30eb\n.");
    addK(out, 90, r + 6, 8, 2, 0x32, "/", extended ? "?\u3081\n/" : "?\u30e1\n/");
    addK(out, 98, r + 6, 8, 2, 0x33, "_", extended ? "_\n\u308d" : "_\n\u30ed");
    addK(out, 106, r + 6, 16, 2, 0x7d, "Right SHIFT", "SHIFT", SoftKeyKind::Modifier);

    // Row 5
    if (extended) {
        addK(out, 6, r + 8, 8, 2, 0x72, "KANA", "\u304b\u306a", SoftKeyKind::Lock);
        addK(out, 14, r + 8, 8, 2, 0x77, "Left Meta", "META", SoftKeyKind::Modifier);
        addK(out, 22, r + 8, 8, 2, 0x73, "GRPH", "GRPH\nAlt", SoftKeyKind::Modifier);
        addK(out, 30, r + 8, 12, 2, 0x51, "NFER", "NFER");
        addK(out, 42, r + 8, 52, 2, 0x34, "SPACE", "");
        addK(out, 94, r + 8, 12, 2, 0x35, "XFER", "XFER");
        addK(out, 106, r + 8, 8, 2, 0x78, "Right Meta", "META", SoftKeyKind::Modifier);
        addK(out, 114, r + 8, 8, 2, 0x79, "Application", "Menu");
    } else {
        addK(out, 14, r + 8, 8, 2, 0x72, "KANA", "\u30ab\u30ca", SoftKeyKind::Lock);
        addK(out, 22, r + 8, 8, 2, 0x73, "GRPH", "GRPH", SoftKeyKind::Modifier);
        addK(out, 30, r + 8, 12, 2, 0x51, "NFER", "NFER");
        addK(out, 42, r + 8, 52, 2, 0x34, "SPACE", "");
        addK(out, 94, r + 8, 12, 2, 0x35, "XFER", "XFER");
    }

    // Navigation cluster (cols 124..139)
    addK(out, 124, r, 8, 2, 0x38, "INS", "INS");
    addK(out, 132, r, 8, 2, 0x39, "DEL", "DEL");
    addK(out, 124, r + 2, 8, 2, 0x36, "ROLL UP", extended ? "RollUp\nPgDn" : "ROLL\nUP");
    addK(out, 132, r + 2, 8, 2, 0x37, "ROLL DOWN", extended ? "RollDn\nPgUp" : "ROLL\nDOWN");
    addK(out, 124, r + 4, 16, 2, 0x3a, "Up", "\u2191");
    addK(out, 124, r + 6, 8, 2, 0x3b, "Left", "\u2190");
    addK(out, 132, r + 6, 8, 2, 0x3c, "Right", "\u2192");
    addK(out, 124, r + 8, 16, 2, 0x3d, "Down", "\u2193");

    // Numpad cluster (cols 144..175)
    addK(out, 144, r, 8, 2, 0x3e, "HOME CLR", "HOME\nCLR");
    addK(out, 152, r, 8, 2, 0x3f, "HELP", extended ? "HELP\nEnd" : "HELP");
    addK(out, 160, r, 8, 2, 0x40, "Numpad -", "-");
    addK(out, 168, r, 8, 2, 0x41, "Numpad /", "/");

    addK(out, 144, r + 2, 8, 2, 0x42, "Numpad 7", "7");
    addK(out, 152, r + 2, 8, 2, 0x43, "Numpad 8", "8");
    addK(out, 160, r + 2, 8, 2, 0x44, "Numpad 9", "9");
    addK(out, 168, r + 2, 8, 2, 0x45, "Numpad *", "*");

    addK(out, 144, r + 4, 8, 2, 0x46, "Numpad 4", "4");
    addK(out, 152, r + 4, 8, 2, 0x47, "Numpad 5", "5");
    addK(out, 160, r + 4, 8, 2, 0x48, "Numpad 6", "6");
    addK(out, 168, r + 4, 8, 2, 0x49, "Numpad +", "+");

    addK(out, 144, r + 6, 8, 2, 0x4a, "Numpad 1", "1");
    addK(out, 152, r + 6, 8, 2, 0x4b, "Numpad 2", "2");
    addK(out, 160, r + 6, 8, 2, 0x4c, "Numpad 3", "3");
    addK(out, 168, r + 6, 8, 2, 0x4d, "Numpad =", "=");

    addK(out, 144, r + 8, 8, 2, 0x4e, "Numpad 0", "0");
    addK(out, 152, r + 8, 8, 2, 0x4f, "Numpad ,", ",");
    addK(out, 160, r + 8, 8, 2, 0x50, "Numpad .", ".");
    addK(out, 168, r + 8, 8, 2, 0x1c, "Numpad Enter", "\u21b5", SoftKeyKind::Normal, true);
}

/* 83-key XT & 84-key AT (left 2x5 F1-F10, main block, combined nav/numpad) */
static void
buildXtAt8384Layout(SoftLayoutSpec &out, bool isAt84)
{
    out.gapRow  = -1;
    out.ledMask = isAt84 ? (SoftLedNum | SoftLedCaps | SoftLedScroll) : SoftLedNone;

    // Left 2x5 F1..F10 (cols 0..15)
    static const char *const fN[10] = { "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10" };
    for (int row = 0; row < 5; row++) {
        addK(out, 0, row * 2, 8, 2, static_cast<uint16_t>(0x03b + row * 2), fN[row * 2], fN[row * 2]);
        addK(out, 8, row * 2, 8, 2, static_cast<uint16_t>(0x03b + row * 2 + 1), fN[row * 2 + 1], fN[row * 2 + 1]);
    }

    const int m = 18; // Main block starts at col 18
    static const char *const numL[12] = {
        "!\n1", "@\n2", "#\n3", "$\n4", "%\n5", "^\n6", "&\n7", "*\n8", "(\n9", ")\n0", "_\n-", "+\n="
    };
    static const char *const numN[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "=" };
    if (isAt84) {
        addK(out, m + 0, 0, 8, 2, 0x029, "` ~", "~\n`");
        for (int i = 0; i < 12; i++)
            addK(out, m + 8 + i * 8, 0, 8, 2, static_cast<uint16_t>(0x002 + i), numN[i], numL[i]);
        addK(out, m + 104, 0, 8, 2, 0x02b, "\\ |", "|\n\\");
        addK(out, m + 112, 0, 10, 2, 0x00e, "Backspace", "BkSp");
    } else {
        addK(out, m + 0, 0, 8, 2, 0x001, "Esc", "Esc");
        for (int i = 0; i < 12; i++)
            addK(out, m + 8 + i * 8, 0, 8, 2, static_cast<uint16_t>(0x002 + i), numN[i], numL[i]);
        addK(out, m + 104, 0, 18, 2, 0x00e, "Backspace", "BkSp");
    }

    static const char *const qRow[10] = { "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P" };
    addK(out, m + 0, 2, 12, 2, 0x00f, "Tab", "Tab");
    for (int i = 0; i < 10; i++)
        addK(out, m + 12 + i * 8, 2, 8, 2, static_cast<uint16_t>(0x010 + i), qRow[i], qRow[i]);
    addK(out, m + 92, 2, 8, 2, 0x01a, "[", "{\n[");
    addK(out, m + 100, 2, 10, 2, 0x01b, "]", "}\n]");
    addK(out, m + 110, 2, 12, 4, 0x01c, "Enter", "Enter");

    static const char *const aRow[9] = { "A", "S", "D", "F", "G", "H", "J", "K", "L" };
    addK(out, m + 0, 4, 14, 2, 0x01d, "Ctrl", "Ctrl", SoftKeyKind::Modifier);
    for (int i = 0; i < 9; i++)
        addK(out, m + 14 + i * 8, 4, 8, 2, static_cast<uint16_t>(0x01e + i), aRow[i], aRow[i]);
    addK(out, m + 86, 4, 8, 2, 0x027, ";", ":\n;");
    addK(out, m + 94, 4, 8, 2, 0x028, "'", "\"\n'");
    if (!isAt84)
        addK(out, m + 102, 4, 8, 2, 0x029, "` ~", "~\n`");

    static const char *const zRow[7] = { "Z", "X", "C", "V", "B", "N", "M" };
    if (isAt84) {
        addK(out, m + 0, 6, 18, 2, 0x02a, "Left Shift", "Shift", SoftKeyKind::Modifier);
    } else {
        addK(out, m + 0, 6, 10, 2, 0x02a, "Left Shift", "Shift", SoftKeyKind::Modifier);
        addK(out, m + 10, 6, 8, 2, 0x02b, "\\ |", "|\n\\");
    }
    for (int i = 0; i < 7; i++)
        addK(out, m + 18 + i * 8, 6, 8, 2, static_cast<uint16_t>(0x02c + i), zRow[i], zRow[i]);
    addK(out, m + 74, 6, 8, 2, 0x033, ",", "<\n,");
    addK(out, m + 82, 6, 8, 2, 0x034, ".", ">\n.");
    addK(out, m + 90, 6, 8, 2, 0x035, "/", "?\n/");
    addK(out, m + 98, 6, 14, 2, 0x036, "Right Shift", "Shift", SoftKeyKind::Modifier);
    addK(out, m + 112, 6, 10, 2, 0x037, "PrtSc *", "PrtSc\n*");

    addK(out, m + 0, 8, 14, 2, 0x038, "Alt", "Alt", SoftKeyKind::Modifier);
    addK(out, m + 14, 8, 94, 2, 0x039, "Space", "");
    addK(out, m + 108, 8, 14, 2, 0x03a, "Caps Lock", "Caps");

    // Combined nav/numpad (cols m+124 .. m+155)
    const int n = m + 124;
    if (isAt84) {
        addK(out, n + 0, 0, 8, 2, 0x001, "Esc", "Esc");
        addK(out, n + 8, 0, 8, 2, 0x045, "Num Lock", "Num");
        addK(out, n + 16, 0, 8, 2, 0x046, "Scroll Lock", "ScrLk");
        addK(out, n + 24, 0, 8, 2, 0x054, "SysRq", "SysRq");
    } else {
        addK(out, n + 0, 0, 16, 2, 0x045, "Num Lock", "Num");
        addK(out, n + 16, 0, 16, 2, 0x046, "Scroll Lock", "ScrLk");
    }
    addK(out, n + 0, 2, 8, 2, 0x047, "7 Home", "7\nHome");
    addK(out, n + 8, 2, 8, 2, 0x048, "8 Up", "8\n\u2191");
    addK(out, n + 16, 2, 8, 2, 0x049, "9 PgUp", "9\nPgUp");
    addK(out, n + 24, 2, 8, 2, 0x04a, "Numpad -", "-");

    addK(out, n + 0, 4, 8, 2, 0x04b, "4 Left", "4\n\u2190");
    addK(out, n + 8, 4, 8, 2, 0x04c, "5", "5");
    addK(out, n + 16, 4, 8, 2, 0x04d, "6 Right", "6\n\u2192");
    addK(out, n + 24, 4, 8, 4, 0x04e, "Numpad +", "+");

    addK(out, n + 0, 6, 8, 2, 0x04f, "1 End", "1\nEnd");
    addK(out, n + 8, 6, 8, 2, 0x050, "2 Down", "2\n\u2193");
    addK(out, n + 16, 6, 8, 2, 0x051, "3 PgDn", "3\nPgDn");

    addK(out, n + 0, 8, 16, 2, 0x052, "0 Ins", "0 Ins");
    addK(out, n + 16, 8, 16, 2, 0x053, ". Del", ". Del");
}

/* LK250 terminal layout (F1..F20, ISO main, Find/Ins/Rem/Sel/Prev/Next, PF1..PF4) */
static void
buildLk250Layout(SoftLayoutSpec &out)
{
    out.gapRow  = 2;
    out.ledMask = SoftLedNum | SoftLedCaps | SoftLedScroll;

    static const char *const fNames[20] = {
        "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10",
        "F11", "F12", "F13", "F14", "F15", "F16", "F17", "F18", "F19", "F20"
    };
    static const uint16_t fScans[20] = {
        0x03b, 0x03c, 0x03d, 0x03e, 0x03f, 0x040, 0x041, 0x042, 0x043, 0x044,
        0x057, 0x058, 0x064, 0x065, 0x066, 0x067, 0x068, 0x069, 0x06a, 0x06b
    };
    addK(out, 0, 0, 8, 2, 0x001, "Esc", "Esc");
    for (int i = 0; i < 20; i++) {
        const int grp = i / 5;
        addK(out, 10 + i * 8 + grp * 2, 0, 8, 2, fScans[i], fNames[i], fNames[i]);
    }

    addIsoMainBlock(out, 3, false, false, true);

    // Terminal nav cluster (Find / Insert / Remove / Select / Prev / Next)
    const int nav = 124;
    addK(out, nav + 0, 3, 8, 2, 0x147, "Find", "Find");
    addK(out, nav + 8, 3, 8, 2, 0x152, "Insert Here", "Ins");
    addK(out, nav + 16, 3, 8, 2, 0x153, "Remove", "Rem");
    addK(out, nav + 0, 5, 8, 2, 0x14f, "Select", "Sel");
    addK(out, nav + 8, 5, 8, 2, 0x149, "Prev Screen", "Prev");
    addK(out, nav + 16, 5, 8, 2, 0x151, "Next Screen", "Next");
    addK(out, nav + 8, 9, 8, 2, 0x148, "Up", "\u2191");
    addK(out, nav + 0, 11, 8, 2, 0x14b, "Left", "\u2190");
    addK(out, nav + 8, 11, 8, 2, 0x150, "Down", "\u2193");
    addK(out, nav + 16, 11, 8, 2, 0x14d, "Right", "\u2192");

    // PF1-PF4 numpad
    const int np = 152;
    addK(out, np + 0, 3, 8, 2, 0x045, "PF1 / Num", "PF1");
    addK(out, np + 8, 3, 8, 2, 0x135, "PF2 / /", "PF2");
    addK(out, np + 16, 3, 8, 2, 0x037, "PF3 / *", "PF3");
    addK(out, np + 24, 3, 8, 2, 0x04a, "PF4 / -", "PF4");
    addK(out, np + 0, 5, 8, 2, 0x047, "Numpad 7", "7");
    addK(out, np + 8, 5, 8, 2, 0x048, "Numpad 8", "8");
    addK(out, np + 16, 5, 8, 2, 0x049, "Numpad 9", "9");
    addK(out, np + 24, 5, 8, 4, 0x04e, "Numpad +", "+");
    addK(out, np + 0, 7, 8, 2, 0x04b, "Numpad 4", "4");
    addK(out, np + 8, 7, 8, 2, 0x04c, "Numpad 5", "5");
    addK(out, np + 16, 7, 8, 2, 0x04d, "Numpad 6", "6");
    addK(out, np + 0, 9, 8, 2, 0x04f, "Numpad 1", "1");
    addK(out, np + 8, 9, 8, 2, 0x050, "Numpad 2", "2");
    addK(out, np + 16, 9, 8, 2, 0x051, "Numpad 3", "3");
    addK(out, np + 24, 9, 8, 4, 0x11c, "Numpad Enter", "Ent");
    addK(out, np + 0, 11, 16, 2, 0x052, "Numpad 0", "0");
    addK(out, np + 16, 11, 8, 2, 0x053, "Numpad .", ".");
}

/* 62-key compact PCjr layout */
static void
buildPcjrLayout(SoftLayoutSpec &out)
{
    out.gapRow  = -1;
    out.ledMask = SoftLedNone;

    addK(out, 0, 0, 8, 2, 0x001, "Esc", "Esc");
    static const char *const numL[12] = {
        "!\n1", "@\n2", "#\n3", "$\n4", "%\n5", "^\n6", "&\n7", "*\n8", "(\n9", ")\n0", "_\n-", "+\n="
    };
    static const char *const numN[12] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "=" };
    for (int i = 0; i < 12; i++)
        addK(out, 8 + i * 8, 0, 8, 2, static_cast<uint16_t>(0x002 + i), numN[i], numL[i]);
    addK(out, 104, 0, 12, 2, 0x00e, "Backspace", "BkSp");
    addK(out, 120, 0, 8, 2, 0x152, "Ins", "Ins");
    addK(out, 128, 0, 8, 2, 0x153, "Del", "Del");

    static const char *const qRow[10] = { "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P" };
    addK(out, 0, 2, 12, 2, 0x00f, "Tab", "Tab");
    for (int i = 0; i < 10; i++)
        addK(out, 12 + i * 8, 2, 8, 2, static_cast<uint16_t>(0x010 + i), qRow[i], qRow[i]);
    addK(out, 92, 2, 8, 2, 0x01a, "[", "{\n[");
    addK(out, 100, 2, 8, 2, 0x01b, "]", "}\n]");
    addK(out, 108, 2, 8, 2, 0x02b, "\\ |", "|\n\\");

    static const char *const aRow[9] = { "A", "S", "D", "F", "G", "H", "J", "K", "L" };
    addK(out, 0, 4, 14, 2, 0x01d, "Ctrl", "Ctrl", SoftKeyKind::Modifier);
    for (int i = 0; i < 9; i++)
        addK(out, 14 + i * 8, 4, 8, 2, static_cast<uint16_t>(0x01e + i), aRow[i], aRow[i]);
    addK(out, 86, 4, 8, 2, 0x027, ";", ":\n;");
    addK(out, 94, 4, 8, 2, 0x028, "'", "\"\n'");
    addK(out, 102, 4, 14, 2, 0x01c, "Enter", "Enter");
    addK(out, 124, 4, 8, 2, 0x148, "Up", "\u2191");

    static const char *const zRow[7] = { "Z", "X", "C", "V", "B", "N", "M" };
    addK(out, 0, 6, 18, 2, 0x02a, "Left Shift", "Shift", SoftKeyKind::Modifier);
    for (int i = 0; i < 7; i++)
        addK(out, 18 + i * 8, 6, 8, 2, static_cast<uint16_t>(0x02c + i), zRow[i], zRow[i]);
    addK(out, 74, 6, 8, 2, 0x033, ",", "<\n,");
    addK(out, 82, 6, 8, 2, 0x034, ".", ">\n.");
    addK(out, 90, 6, 8, 2, 0x035, "/", "?\n/");
    addK(out, 98, 6, 18, 2, 0x036, "Right Shift", "Shift", SoftKeyKind::Modifier);
    addK(out, 120, 6, 8, 2, 0x14b, "Left", "\u2190");
    addK(out, 128, 6, 8, 2, 0x14d, "Right", "\u2192");

    addK(out, 0, 8, 12, 2, 0x038, "Alt", "Alt", SoftKeyKind::Modifier);
    addK(out, 12, 8, 76, 2, 0x039, "Space", "");
    addK(out, 88, 8, 14, 2, 0x03a, "Caps Lock", "Caps");
    addK(out, 102, 8, 14, 2, 0x138, "Fn", "Fn", SoftKeyKind::Modifier);
    addK(out, 124, 8, 8, 2, 0x150, "Down", "\u2193");
}

/* 90-key 1000/2000 layout */
static void
buildTandyLayout(SoftLayoutSpec &out)
{
    out.gapRow  = 2;
    out.ledMask = SoftLedCaps | SoftLedNum;

    static const char *const fn[12] = { "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12" };
    static const uint16_t    fs[12] = { 0x03b, 0x03c, 0x03d, 0x03e, 0x03f, 0x040, 0x041, 0x042, 0x043, 0x044, 0x057, 0x058 };
    for (int i = 0; i < 12; i++)
        addK(out, i * 8, 0, 8, 2, fs[i], fn[i], fn[i]);
    addK(out, 100, 0, 8, 2, 0x045, "Hold / Num", "Hold");
    addK(out, 108, 0, 8, 2, 0x037, "Print", "Print");
    addK(out, 116, 0, 8, 2, 0x046, "Break", "Break");

    addAnsiMainBlock(out, 3, false, false);

    // Cursor + Home/Ins/Del cluster
    const int c = 124;
    addK(out, c + 8, 3, 8, 2, 0x148, "Up", "\u2191");
    addK(out, c + 0, 5, 8, 2, 0x14b, "Left", "\u2190");
    addK(out, c + 8, 5, 8, 2, 0x147, "Home", "Home");
    addK(out, c + 16, 5, 8, 2, 0x14d, "Right", "\u2192");
    addK(out, c + 8, 7, 8, 2, 0x150, "Down", "\u2193");
    addK(out, c + 0, 11, 12, 2, 0x152, "Insert", "Ins");
    addK(out, c + 12, 11, 12, 2, 0x153, "Delete", "Del");

    addStdNumpad(out, 152, 3, false);
}

/* 85-key PC1512/PC200 UK ISO layout */
static void
buildAmstradLayout(SoftLayoutSpec &out)
{
    out.gapRow  = 2;
    out.ledMask = SoftLedNum | SoftLedCaps | SoftLedScroll;

    addK(out, 0, 0, 8, 2, 0x001, "Esc", "Esc");
    static const char *const fn[10] = { "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10" };
    for (int i = 0; i < 10; i++)
        addK(out, 12 + i * 8, 0, 8, 2, static_cast<uint16_t>(0x03b + i), fn[i], fn[i]);
    addK(out, 100, 0, 10, 2, 0x153, "Del ->", "Del\u2192");
    addK(out, 110, 0, 10, 2, 0x046, "Break", "Break");

    addIsoMainBlock(out, 3, false, false, false);
    addStdNumpad(out, 124, 3, false);
}

/* 102-key M24/M240 Deluxe layout */
static void
buildOlivettiLayout(SoftLayoutSpec &out)
{
    out.gapRow  = 2;
    out.ledMask = SoftLedNum | SoftLedCaps | SoftLedScroll;

    addK(out, 0, 0, 8, 2, 0x001, "Esc", "Esc");
    static const char *const fn[18] = {
        "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9",
        "F10", "F11", "F12", "F13", "F14", "F15", "F16", "F17", "F18"
    };
    static const uint16_t fs[18] = {
        0x03b, 0x03c, 0x03d, 0x03e, 0x03f, 0x040, 0x041, 0x042, 0x043,
        0x044, 0x057, 0x058, 0x064, 0x065, 0x066, 0x067, 0x068, 0x069
    };
    for (int i = 0; i < 18; i++)
        addK(out, 10 + i * 8, 0, 8, 2, fs[i], fn[i], fn[i]);

    addAnsiMainBlock(out, 3, false, false);
    addStdNavCluster(out, 124, 3);
    addStdNumpad(out, 152, 3, false);
}

} // namespace

QString
softKeyboardLayoutName(int layout)
{
    switch (layout) {
        case KBD_SOFT_AUTO:
            return QCoreApplication::translate("SoftKeyboardWindow", "Auto (match machine)");
        case KBD_SOFT_XT_83:
            return QCoreApplication::translate("SoftKeyboardWindow", "83-key (XT)");
        case KBD_SOFT_AT_84:
            return QCoreApplication::translate("SoftKeyboardWindow", "84-key (AT)");
        case KBD_SOFT_ANSI_101:
            return QCoreApplication::translate("SoftKeyboardWindow", "101-key (ANSI)");
        case KBD_SOFT_ISO_102:
            return QCoreApplication::translate("SoftKeyboardWindow", "102-key (ISO)");
        case KBD_SOFT_ANSI_104:
            return QCoreApplication::translate("SoftKeyboardWindow", "104-key (ANSI)");
        case KBD_SOFT_ISO_105:
            return QCoreApplication::translate("SoftKeyboardWindow", "105-key (ISO)");
        case KBD_SOFT_JIS_109:
            return QCoreApplication::translate("SoftKeyboardWindow", "109-key (JIS)");
        case KBD_SOFT_KSC_106:
            return QCoreApplication::translate("SoftKeyboardWindow", "106-key (KSC)");
        case KBD_SOFT_ABNT2_107:
            return QCoreApplication::translate("SoftKeyboardWindow", "107-key (ABNT2)");
        case KBD_SOFT_AX:
            return QCoreApplication::translate("SoftKeyboardWindow", "105-key (AX)");
        case KBD_SOFT_PS55:
            return QCoreApplication::translate("SoftKeyboardWindow", "106-key (5576)");
        case KBD_SOFT_LK250:
            return QCoreApplication::translate("SoftKeyboardWindow", "105-key (LK250)");
        case KBD_SOFT_PCJR:
            return QCoreApplication::translate("SoftKeyboardWindow", "62-key (PCjr)");
        case KBD_SOFT_TANDY:
            return QCoreApplication::translate("SoftKeyboardWindow", "90-key (1000 / 2000)");
        case KBD_SOFT_AMSTRAD:
            return QCoreApplication::translate("SoftKeyboardWindow", "85-key (PC1512 / PC200)");
        case KBD_SOFT_OLIVETTI:
            return QCoreApplication::translate("SoftKeyboardWindow", "102-key (M24 / M240)");
        case KBD_SOFT_PC98_CLASSIC:
            return QCoreApplication::translate("SoftKeyboardWindow", "PC-9801 (Classic / Katakana)");
        case KBD_SOFT_PC98_EXTENDED:
            return QCoreApplication::translate("SoftKeyboardWindow", "PC-9801-119 (Extended / Hiragana)");
        default:
            return QCoreApplication::translate("SoftKeyboardWindow", "104-key (ANSI)");
    }
}

void
buildSoftKeyboardLayout(int layout, SoftLayoutSpec &out)
{
    out = SoftLayoutSpec {};

    switch (layout) {
        case KBD_SOFT_PC98_CLASSIC:
            buildPc98Layout(out, false);
            break;
        case KBD_SOFT_PC98_EXTENDED:
            buildPc98Layout(out, true);
            break;
        case KBD_SOFT_XT_83:
            buildXtAt8384Layout(out, false);
            break;
        case KBD_SOFT_AT_84:
            buildXtAt8384Layout(out, true);
            break;
        case KBD_SOFT_ANSI_101:
            out.gapRow  = 2;
            out.ledMask = SoftLedNum | SoftLedCaps | SoftLedScroll;
            addStdFuncRow(out, true);
            addAnsiMainBlock(out, 3, false, false);
            addStdNavCluster(out, 124, 3);
            addStdNumpad(out, 152, 3, false);
            break;
        case KBD_SOFT_ISO_102:
            out.gapRow  = 2;
            out.ledMask = SoftLedNum | SoftLedCaps | SoftLedScroll;
            addStdFuncRow(out, true);
            addIsoMainBlock(out, 3, false, false, false);
            addStdNavCluster(out, 124, 3);
            addStdNumpad(out, 152, 3, false);
            break;
        case KBD_SOFT_ISO_105:
            out.gapRow  = 2;
            out.ledMask = SoftLedNum | SoftLedCaps | SoftLedScroll;
            addStdFuncRow(out, true);
            addIsoMainBlock(out, 3, true, false, false);
            addStdNavCluster(out, 124, 3);
            addStdNumpad(out, 152, 3, false);
            break;
        case KBD_SOFT_JIS_109:
            out.gapRow  = 2;
            out.ledMask = SoftLedNum | SoftLedCaps | SoftLedScroll;
            addStdFuncRow(out, true);
            addJapaneseMainBlock(out, 3, 0);
            addStdNavCluster(out, 124, 3);
            addStdNumpad(out, 152, 3, false);
            break;
        case KBD_SOFT_KSC_106:
            out.gapRow  = 2;
            out.ledMask = SoftLedNum | SoftLedCaps | SoftLedScroll;
            addStdFuncRow(out, true);
            addAnsiMainBlock(out, 3, true, true);
            addStdNavCluster(out, 124, 3);
            addStdNumpad(out, 152, 3, false);
            break;
        case KBD_SOFT_ABNT2_107:
            out.gapRow  = 2;
            out.ledMask = SoftLedNum | SoftLedCaps | SoftLedScroll;
            addStdFuncRow(out, true);
            addIsoMainBlock(out, 3, true, true, false);
            addStdNavCluster(out, 124, 3);
            addStdNumpad(out, 152, 3, true);
            break;
        case KBD_SOFT_AX:
            out.gapRow       = 2;
            out.ledMask      = SoftLedNum | SoftLedCaps | SoftLedScroll | SoftLedKana;
            out.kanaKatakana = true;
            addStdFuncRow(out, true);
            addJapaneseMainBlock(out, 3, 1);
            addStdNavCluster(out, 124, 3);
            addStdNumpad(out, 152, 3, false);
            break;
        case KBD_SOFT_PS55:
            out.gapRow       = 2;
            out.ledMask      = SoftLedNum | SoftLedCaps | SoftLedScroll | SoftLedKana;
            out.kanaKatakana = true;
            addStdFuncRow(out, true);
            addJapaneseMainBlock(out, 3, 2);
            addStdNavCluster(out, 124, 3);
            addStdNumpad(out, 152, 3, false);
            break;
        case KBD_SOFT_LK250:
            buildLk250Layout(out);
            break;
        case KBD_SOFT_PCJR:
            buildPcjrLayout(out);
            break;
        case KBD_SOFT_TANDY:
            buildTandyLayout(out);
            break;
        case KBD_SOFT_AMSTRAD:
            buildAmstradLayout(out);
            break;
        case KBD_SOFT_OLIVETTI:
            buildOlivettiLayout(out);
            break;
        case KBD_SOFT_ANSI_104:
        default:
            out.gapRow  = 2;
            out.ledMask = SoftLedNum | SoftLedCaps | SoftLedScroll;
            addStdFuncRow(out, true);
            addAnsiMainBlock(out, 3, true, false);
            addStdNavCluster(out, 124, 3);
            addStdNumpad(out, 152, 3, false);
            break;
    }

    switch (layout) {
        case KBD_SOFT_JIS_109:
        case KBD_SOFT_AX:
        case KBD_SOFT_PS55:
        case KBD_SOFT_PC98_CLASSIC:
        case KBD_SOFT_PC98_EXTENDED:
            out.script = SoftKeyScript::Japanese;
            break;
        case KBD_SOFT_KSC_106:
            out.script = SoftKeyScript::Korean;
            break;
        default:
            out.script = SoftKeyScript::Latin;
            break;
    }

    if ((layout != KBD_SOFT_PC98_CLASSIC) && (layout != KBD_SOFT_PC98_EXTENDED)) {
        for (SoftKeySpec &k : out.keys) {
            if ((k.scan == 0x03a) || (k.scan == 0x045) || (k.scan == 0x046)
                || ((k.scan == 0x070) && ((out.ledMask & SoftLedKana) != 0)))
                k.kind = SoftKeyKind::MomentaryLock;
        }
    }
}
