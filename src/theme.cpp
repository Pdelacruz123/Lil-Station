#include "theme.h"

#include <cwchar>
#include <cwctype>

// clang-format off
const StyleDef kStyles[StyleCount] = {
    // key       nombre                              fondo     texto     acento    resaltado apagado    texto sobre Resaltado  fuente           respaldo      px tiempo líneas
    {L"lectura", L"Lectura",                        {{RGB(0xfb,0xf8,0xf1), RGB(0x2b,0x26,0x20), RGB(0xa1,0x4a,0x14), RGB(0xf5,0xe2,0xa8), RGB(0x8b,0x80,0x6c)}}, ColText, L"Georgia",       L"Times New Roman", 16, 50, false},
    {L"editor",  L"Editor",                         {{RGB(0x1e,0x1e,0x1e), RGB(0xd4,0xd4,0xd4), RGB(0x37,0x94,0xff), RGB(0x2a,0x2d,0x2e), RGB(0x85,0x85,0x85)}}, ColText, L"Cascadia Mono", L"Consolas",        13, 50, false},
    {L"brut",    L"Alto contraste",                 {{RGB(0xff,0xfe,0xf7), RGB(0x00,0x00,0x00), RGB(0x00,0x00,0x00), RGB(0xff,0xe6,0x00), RGB(0x44,0x44,0x44)}}, ColText, L"Segoe UI",      L"Tahoma",          13, 62, true},
    {L"classic", L"Clásico",                        {{RGB(0xec,0xe9,0xd8), RGB(0x00,0x00,0x00), RGB(0x31,0x6a,0xc5), RGB(0x31,0x6a,0xc5), RGB(0x6d,0x6d,0x6d)}}, -1,      L"Tahoma",        L"Segoe UI",        12, 50, false},
    {L"fui",     L"Retro-futuro A · Consola de datos", {{RGB(0x0a,0x0a,0x08), RGB(0xf2,0xc1,0x4b), RGB(0xf2,0xb7,0x05), RGB(0xf2,0xb7,0x05), RGB(0xa0,0x7d,0x1a)}}, ColBg, L"Cascadia Mono", L"Consolas",       13, 50, false},
    {L"space",   L"Retro-futuro B · Panel espacial", {{RGB(0xe3,0xd7,0xbb), RGB(0x2b,0x1d,0x14), RGB(0xf0,0x7f,0x2f), RGB(0xf0,0x7f,0x2f), RGB(0x7a,0x6a,0x55)}}, ColText, L"Bahnschrift",  L"Segoe UI",        13, 50, false},
};
// clang-format on

const wchar_t* const kColorKeys[ColCount] = {L"Fondo", L"Texto", L"Acento", L"Resaltado", L"Apagado"};

COLORREF Mix(COLORREF a, COLORREF b, int pct) {
    auto ch = [&](int sa, int sb) { return BYTE((sa * pct + sb * (100 - pct) + 50) / 100); };
    return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)), ch(GetBValue(a), GetBValue(b)));
}

bool IsDark(COLORREF c) {
    return GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114 < 128 * 1000;  // luminancia aproximada
}

Theme MakeTheme(int style, const Palette& p) {
    if (style < 0 || style >= StyleCount) style = kDefaultStyle;
    const StyleDef& s = kStyles[style];
    Theme t{};
    t.style = &s;
    t.bg = p.c[ColBg];
    t.text = p.c[ColText];
    t.accent = p.c[ColAccent];
    t.hl = p.c[ColHl];
    t.mute = p.c[ColMute];
    // Mismas proporciones que la galería (.ls-win: --border, --hover, --track).
    t.border = style == StyleBrut ? t.text : Mix(t.text, t.bg, 18);
    t.hover = Mix(t.text, t.bg, 7);
    t.track = Mix(t.text, t.bg, 16);
    t.onHl = s.onHl == ColBg ? t.bg : s.onHl == ColText ? t.text : RGB(255, 255, 255);
    t.onAccent = t.bg;
    return t;
}

bool ParseColor(const wchar_t* s, COLORREF& out) {
    if (!s || s[0] != L'#' || wcslen(s) != 7) return false;
    for (int i = 1; i < 7; ++i)
        if (!iswxdigit(s[i])) return false;
    const unsigned long v = wcstoul(s + 1, nullptr, 16);
    out = RGB((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
    return true;
}

void FormatColor(COLORREF c, wchar_t (&buf)[8]) {
    swprintf_s(buf, L"#%02x%02x%02x", GetRValue(c), GetGValue(c), GetBValue(c));
}

static int CALLBACK FoundFont(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM found) {
    *reinterpret_cast<bool*>(found) = true;
    return 0;  // con una alcanza
}

bool FontExists(const wchar_t* face) {
    LOGFONTW lf{};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcsncpy_s(lf.lfFaceName, face, _TRUNCATE);
    bool found = false;
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExW(dc, &lf, FoundFont, LPARAM(&found), 0);
    ReleaseDC(nullptr, dc);
    return found;
}
