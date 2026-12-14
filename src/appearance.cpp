#include "appearance.h"

#include <commdlg.h>
#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "popup.h"
#include "transcript.h"

namespace {

const wchar_t kClass[] = L"LilStationAppearance";
constexpr COLORREF kProbe = RGB(0xff, 0x2b, 0xd6);  // magenta: muestra qué pinta el color bajo el mouse
constexpr int kW = 640, kH = 500, kPad = 18, kLeftW = 290, kRowH = 62, kRowsTop = 64, kBtnW = 96, kBtnH = 30;
constexpr wchar_t kGlyphPlay = 0xE768, kGlyphHeadphones = 0xE7F6;
constexpr UINT kCenter = DT_CENTER | DT_VCENTER | DT_SINGLELINE;
constexpr UINT kLeftLine = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS;

const wchar_t* const kColorNames[ColCount] = {L"Fondo", L"Texto", L"Acento", L"Resaltado", L"Apagado"};
// Lo que pinta cada color en la ventana principal (main.cpp). Bordes, hover y la pista de la
// barra salen de mezclar Texto con Fondo (MakeTheme).
const wchar_t* const kColorUse[ColCount] = {
    L"Ventana, transcripción y listas.",
    L"Títulos, frases, botones y bordes.",
    L"Botón play, barra de tiempo, pestaña activa e interruptor.",
    L"Fondo de la frase que suena.",
    L"Frases ya dichas, tiempos, datos y avisos.",
};

// Transcripción falsa de la vista previa. La posición cae en la cuarta línea.
const Cue kCues[] = {
    {0, 6, L"Hoy vamos a ver funciones y cómo se grafican."},
    {6, 12, L"Una función le asigna a cada x un único valor."},
    {12, 19, L"Por ejemplo, f de x igual a x al cuadrado."},
    {19, 25, L"Si x vale 2, f de x vale 4."},
    {25, 31, L"Si x vale 3, f de x vale 9."},
    {31, 38, L"Ahora veamos qué pasa con los negativos."},
    {38, 44, L"Menos 2 al cuadrado también da 4."},
    {44, 50, L"Por eso la gráfica es simétrica."},
};
constexpr double kNow = 21, kLength = 50;

enum Hot { HNone = -1, HStyle = 0, HRow0, HReset = HRow0 + ColCount, HOk, HApply, HCancel, HCount };

struct Wnd {
    HWND wnd = nullptr, owner = nullptr;
    Appearance work;      // lo que se está editando
    Appearance original;  // lo aplicado al abrir: Cancelar vuelve a esto
    bool applied = false; // se usó Aplicar
    Theme chrome{};   // colores de esta ventana: los aplicados, no los que se editan
    std::function<void(const Appearance&)> apply;
    int dpi = 96;
    bool mdl2 = false, done = false;
    HFONT ui = nullptr, uiSemi = nullptr, meta = nullptr, metaSemi = nullptr, title = nullptr, glyph = nullptr,
          glyphBig = nullptr, text = nullptr;
    TranscriptView view;
    RECT hot[HCount] = {};
    RECT preview{}, list{}, warn{};
    int hover = HNone, pressed = HNone;
    bool tracking = false;
    int S(int v) const { return MulDiv(v, dpi, 96); }
};
Wnd* g_w = nullptr;  // una sola a la vez

const wchar_t kDeleteText[] = L"Borrar estos colores personalizados";

std::wstring StyleName(int s, bool custom) { return std::wstring(kStyles[s].name) + (custom ? L" · personalizado" : L""); }

// Colores de esta ventana: los aplicados, salvo que Texto casi no se distinga del Fondo. Ahí se usan
// los de fábrica del estilo, para que siempre se pueda leer y arreglar.
Theme ChromeTheme(const Appearance& a) {
    const Palette& p = a.Current();
    return MakeTheme(a.style, ContrastRatio(p.c[ColText], p.c[ColBg]) >= 3 ? p : kStyles[a.style].factory);
}

HFONT MakeFont(int dpi, const wchar_t* face, int px, int weight = FW_NORMAL) {
    return CreateFontW(-MulDiv(px, dpi, 96), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
}

void Fill(HDC dc, const RECT& r, COLORREF c) {
    SetDCBrushColor(dc, c);
    FillRect(dc, &r, HBRUSH(GetStockObject(DC_BRUSH)));
}

void Solid(HDC dc, COLORREF fill, COLORREF edge) {
    SetDCBrushColor(dc, fill);
    SetDCPenColor(dc, edge);
}

void Text(HDC dc, HFONT f, COLORREF c, const std::wstring& s, RECT r, UINT fmt) {
    SelectObject(dc, f);
    SetTextColor(dc, c);
    DrawTextW(dc, s.c_str(), -1, &r, fmt | DT_NOPREFIX);
}

void Glyph(const Wnd& w, HDC dc, HFONT f, COLORREF c, wchar_t glyph, const wchar_t* fallback, const RECT& r) {
    if (w.mdl2)
        Text(dc, f, c, std::wstring(1, glyph), r, kCenter);
    else
        Text(dc, w.ui, c, fallback, r, kCenter);
}

int TextWidth(HDC dc, HFONT f, const wchar_t* s) {
    SelectObject(dc, f);
    SIZE sz{};
    GetTextExtentPoint32W(dc, s, int(wcslen(s)), &sz);
    return sz.cx;
}

// Colores de la vista previa: los que se editan, con el color bajo el mouse en magenta.
Theme PreviewTheme(const Wnd& w) {
    Palette p = w.work.Current();
    const int slot = w.hover - HRow0;
    if (slot >= 0 && slot < ColCount) p.c[slot] = kProbe;
    return MakeTheme(w.work.style, p);
}

void UpdatePreview(Wnd& w) {
    w.view.SetTheme(PreviewTheme(w), w.text, w.meta, w.metaSemi, w.dpi);
    InvalidateRect(w.wnd, nullptr, FALSE);
}

// Fuente de la transcripción del estilo elegido (como ApplyTheme en main.cpp).
void SetStyleFont(Wnd& w) {
    const StyleDef& st = kStyles[w.work.style];
    HFONT old = w.text;
    w.text = MakeFont(w.dpi, FontExists(st.font) ? st.font : st.fontAlt, st.fontPx);
    UpdatePreview(w);
    if (old) DeleteObject(old);
}

void Layout(Wnd& w) {
    HDC dc = GetDC(w.wnd);
    const int l = w.S(kPad), r = w.S(kW - kPad);
    w.hot[HStyle] = {l + w.S(56), w.S(kPad), l + w.S(kLeftW), w.S(kPad + 30)};
    for (int i = 0; i < ColCount; ++i)
        w.hot[HRow0 + i] = {l, w.S(kRowsTop + i * kRowH), l + w.S(kLeftW), w.S(kRowsTop + (i + 1) * kRowH)};
    const int below = w.hot[HRow0 + ColCount - 1].bottom;
    w.hot[HReset] = {l + w.S(8), below + w.S(10),
                     l + w.S(8) + TextWidth(dc, w.ui, kDeleteText), below + w.S(30)};
    const int by = w.S(kH - kPad - kBtnH);
    w.warn = {l + w.S(8), below + w.S(38), l + w.S(kLeftW), by - w.S(8)};
    w.hot[HCancel] = {r - w.S(kBtnW), by, r, by + w.S(kBtnH)};
    w.hot[HApply] = {w.hot[HCancel].left - w.S(8 + kBtnW), by, w.hot[HCancel].left - w.S(8), by + w.S(kBtnH)};
    w.hot[HOk] = {w.hot[HApply].left - w.S(8 + kBtnW), by, w.hot[HApply].left - w.S(8), by + w.S(kBtnH)};
    w.preview = {l + w.S(kLeftW + 20), w.S(kRowsTop), r, by - w.S(16)};
    // Dentro del marco: cabecera (64), transporte (40), línea, transcripción y barra de estado (28).
    w.list = {w.preview.left + 1, w.preview.top + w.S(105), w.preview.right - 1, w.preview.bottom - w.S(28)};
    ReleaseDC(w.wnd, dc);
    MoveWindow(w.view.Hwnd(), w.list.left, w.list.top, w.list.right - w.list.left, w.list.bottom - w.list.top, TRUE);
}

// La ventana principal en chico, con los colores que se editan. La transcripción es un
// TranscriptView de verdad (la misma clase que la principal), puesto encima de w.list.
void PaintPreview(const Wnd& w, HDC dc) {
    const Theme t = PreviewTheme(w);
    RECT p = w.preview;
    Fill(dc, p, w.chrome.border);
    InflateRect(&p, -1, -1);
    Fill(dc, p, t.bg);

    const RECT th{p.left + w.S(12), p.top + w.S(12), p.left + w.S(52), p.top + w.S(52)};
    Fill(dc, th, t.border);
    RECT in = th;
    InflateRect(&in, -1, -1);
    Fill(dc, in, t.hover);
    Glyph(w, dc, w.glyphBig, t.mute, kGlyphHeadphones, L"♪", in);
    Text(dc, w.title, t.text, L"Clase 3: Funciones", RECT{th.right + w.S(12), p.top + w.S(12), p.right - w.S(10), p.top + w.S(31)}, kLeftLine);
    Text(dc, w.meta, t.mute, L"youtube.com · español", RECT{th.right + w.S(12), p.top + w.S(33), p.right - w.S(10), p.top + w.S(50)}, kLeftLine);

    const int cy = p.top + w.S(84);
    const RECT play{p.left + w.S(12), cy - w.S(15), p.left + w.S(42), cy + w.S(15)};
    Solid(dc, t.accent, t.accent);
    Ellipse(dc, play.left, play.top, play.right, play.bottom);
    Glyph(w, dc, w.glyph, t.onAccent, kGlyphPlay, L">", play);
    Text(dc, w.meta, t.text, L"0:21", RECT{play.right + w.S(8), cy - w.S(10), play.right + w.S(40), cy + w.S(10)}, kLeftLine);
    Text(dc, w.meta, t.mute, L"0:50", RECT{p.right - w.S(44), cy - w.S(10), p.right - w.S(10), cy + w.S(10)}, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    const int x0 = play.right + w.S(44), x1 = p.right - w.S(52), ty = cy - w.S(1);
    Fill(dc, RECT{x0, ty, x1, ty + w.S(3)}, t.track);
    const int px = x0 + int((x1 - x0) * kNow / kLength);
    Fill(dc, RECT{x0, ty, px, ty + w.S(3)}, t.accent);
    Ellipse(dc, px - w.S(5), ty + w.S(1) - w.S(5), px + w.S(6), ty + w.S(1) + w.S(6));
    Fill(dc, RECT{p.left, w.list.top - 1, p.right, w.list.top}, t.border);

    const RECT st{p.left, w.list.bottom, p.right, p.bottom};
    Fill(dc, RECT{st.left, st.top, st.right, st.top + 1}, t.border);
    const int sy = (st.top + st.bottom) / 2;
    const RECT sw{st.left + w.S(12), sy - w.S(6), st.left + w.S(36), sy + w.S(7)};
    Solid(dc, t.accent, t.accent);
    RoundRect(dc, sw.left, sw.top, sw.right, sw.bottom, w.S(13), w.S(13));
    Solid(dc, t.onAccent, t.onAccent);
    Ellipse(dc, sw.right - w.S(11), sw.top + w.S(2), sw.right - w.S(2), sw.top + w.S(11));
    Text(dc, w.meta, t.mute, L"Seguir audio", RECT{sw.right + w.S(6), st.top, st.right, st.bottom}, DT_SINGLELINE | DT_VCENTER);
}

void DrawButton(const Wnd& w, HDC dc, int id, const wchar_t* text, bool primary) {
    const Theme& t = w.chrome;
    const RECT& r = w.hot[id];
    const bool hot = w.hover == id;
    if (primary) {
        const COLORREF bg = hot ? Mix(RGB(255, 255, 255), t.accent, 10) : t.accent;
        Solid(dc, bg, bg);
    } else {
        Solid(dc, hot ? t.hover : t.bg, t.border);
    }
    RoundRect(dc, r.left, r.top, r.right, r.bottom, w.S(6), w.S(6));
    Text(dc, w.ui, primary ? t.onAccent : t.text, text, r, kCenter);
}

void Paint(const Wnd& w, HDC dc, const RECT& rc) {
    const Theme& c = w.chrome;
    Fill(dc, rc, c.bg);
    SetBkMode(dc, TRANSPARENT);
    const int l = w.S(kPad);

    // Estilo: un desplegable dibujado (abre un ShowPopup).
    Text(dc, w.ui, c.text, L"Estilo", RECT{l, w.S(kPad), w.hot[HStyle].left, w.S(kPad + 30)}, kLeftLine);
    const RECT& cb = w.hot[HStyle];
    Solid(dc, w.hover == HStyle ? c.hover : c.bg, c.border);
    RoundRect(dc, cb.left, cb.top, cb.right, cb.bottom, w.S(6), w.S(6));
    Text(dc, w.ui, c.text, StyleName(w.work.style, w.work.custom), RECT{cb.left + w.S(10), cb.top, cb.right - w.S(26), cb.bottom}, kLeftLine);
    Text(dc, w.ui, c.mute, L"▾", RECT{cb.right - w.S(26), cb.top, cb.right - w.S(6), cb.bottom}, kCenter);
    Text(dc, w.ui, c.mute, L"Vista previa", RECT{w.preview.left, w.S(kPad), w.preview.right, w.S(kPad + 30)}, kLeftLine);

    // Los 5 colores: muestra, nombre, valor y lo que pintan.
    const Palette& pal = w.work.Current();
    for (int i = 0; i < ColCount; ++i) {
        const RECT& r = w.hot[HRow0 + i];
        if (w.hover == HRow0 + i) Fill(dc, r, c.hover);
        const RECT sw{r.left + w.S(8), r.top + w.S(12), r.left + w.S(42), r.top + w.S(46)};
        Fill(dc, sw, c.border);
        Fill(dc, RECT{sw.left + 1, sw.top + 1, sw.right - 1, sw.bottom - 1}, pal.c[i]);
        const int tx = sw.right + w.S(12);
        Text(dc, w.uiSemi, c.text, kColorNames[i], RECT{tx, r.top + w.S(8), r.right - w.S(8), r.top + w.S(27)}, kLeftLine);
        wchar_t hex[8];
        FormatColor(pal.c[i], hex);
        Text(dc, w.meta, c.mute, hex, RECT{tx, r.top + w.S(8), r.right - w.S(8), r.top + w.S(27)}, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        Text(dc, w.meta, c.mute, kColorUse[i], RECT{tx, r.top + w.S(28), r.right - w.S(8), r.bottom - w.S(2)}, DT_WORDBREAK);
    }

    // Lo de fábrica no se toca: editar un color crea la versión personalizada, que se puede borrar.
    const RECT& rs = w.hot[HReset];
    if (w.work.custom) {
        Text(dc, w.ui, c.accent, kDeleteText, rs, kLeftLine);
        if (w.hover == HReset) Fill(dc, RECT{rs.left, rs.bottom - w.S(2), rs.right, rs.bottom - w.S(1)}, c.accent);
    } else {
        Text(dc, w.meta, c.mute, L"Colores de fábrica. Al cambiar uno se crea una versión personalizada; estos no se pierden.",
             RECT{rs.left, rs.top, w.S(kPad + kLeftW), rs.top + w.S(32)}, DT_WORDBREAK);
    }

    // Aviso (no bloquea): texto difícil de leer sobre el fondo.
    const double ratio = ContrastRatio(pal.c[ColText], pal.c[ColBg]);
    if (ratio < 3) {
        wchar_t buf[160];
        swprintf_s(buf, L"⚠ Poco contraste entre Texto y Fondo (%.1f:1). Puede costar leer la transcripción.", ratio);
        Text(dc, w.meta, c.text, buf, w.warn, DT_WORDBREAK);
    }

    DrawButton(w, dc, HOk, L"Aceptar", true);
    DrawButton(w, dc, HApply, L"Aplicar", false);
    DrawButton(w, dc, HCancel, L"Cancelar", false);
    PaintPreview(w, dc);
}

int HitTest(const Wnd& w, POINT p) {
    for (int i = 0; i < HCount; ++i)
        if (PtInRect(&w.hot[i], p) && (i != HReset || w.work.custom)) return i;
    return HNone;
}

void SetHover(Wnd& w, int h) {
    if (h == w.hover) return;
    const bool rows = (w.hover >= HRow0 && w.hover < HReset) || (h >= HRow0 && h < HReset);
    w.hover = h;
    if (rows)
        UpdatePreview(w);  // entra o sale el magenta
    else
        InvalidateRect(w.wnd, nullptr, FALSE);
}

void SetDarkFrame(const Wnd& w) {
    const BOOL dark = IsDark(w.chrome.bg);
    DwmSetWindowAttribute(w.wnd, 20, &dark, sizeof(dark));  // 20 = DWMWA_USE_IMMERSIVE_DARK_MODE (ver main.cpp)
    SetWindowPos(w.wnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void Close(Wnd& w) {
    EnableWindow(w.owner, TRUE);  // antes de destruir: si no, Windows activa otra aplicación
    DestroyWindow(w.wnd);
}

// Cancelar (también Esc y la X): deshace lo aplicado mientras la ventana estuvo abierta.
void Cancel(Wnd& w) {
    if (w.applied) w.apply(w.original);
    Close(w);
}

void Apply(Wnd& w) {
    w.apply(w.work);
    w.applied = true;
    w.chrome = ChromeTheme(w.work);
    SetDarkFrame(w);
    InvalidateRect(w.wnd, nullptr, FALSE);
}

void PickColor(Wnd& w, int slot) {
    Appearance& a = w.work;
    const Palette start = a.Current();
    // Los colores que se ven quedan a mano en los "personalizados" del diálogo.
    static COLORREF custom[16] = {};
    std::copy(std::begin(start.c), std::end(start.c), custom);
    CHOOSECOLORW cc{sizeof(cc)};
    cc.hwndOwner = w.wnd;
    cc.rgbResult = start.c[slot];
    cc.lpCustColors = custom;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    SetHover(w, HNone);  // sin magenta mientras se elige
    if (!ChooseColorW(&cc) || cc.rgbResult == start.c[slot]) return;
    if (!a.custom) {
        // Se parte de los de fábrica. Si el estilo ya tenía una versión personalizada, se pregunta
        // antes de reemplazarla (hay una sola por estilo).
        if (a.has[a.style]) {
            const std::wstring ask = L"Ya tienes colores personalizados para " + std::wstring(kStyles[a.style].name) +
                                     L".\n¿Reemplazarlos por estos (los de fábrica con este cambio)?";
            if (MessageBoxW(w.wnd, ask.c_str(), L"Apariencia", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
        }
        a.colors[a.style] = start;
        a.has[a.style] = true;
        a.custom = true;
    }
    a.colors[a.style].c[slot] = cc.rgbResult;
    UpdatePreview(w);
}

// Desplegable de estilos: los de fábrica y, en otra sección, las versiones personalizadas.
void StyleMenu(Wnd& w) {
    enum { MFactory = 1, MCustom = 100 };
    std::vector<PopupItem> m;
    m.push_back({0, L"Estilos", false, false, true});
    for (int s = 0; s < StyleCount; ++s)
        m.push_back({MFactory + s, kStyles[s].name, !w.work.custom && s == w.work.style});
    m.push_back({});
    m.push_back({0, L"Personalizados", false, false, true});
    bool any = false;
    for (int s = 0; s < StyleCount; ++s)
        if (w.work.has[s]) {
            m.push_back({MCustom + s, StyleName(s, true), w.work.custom && s == w.work.style});
            any = true;
        }
    if (!any) m.push_back({0, L"Todavía no hay: cambia un color para crear uno.", false, true});
    RECT r = w.hot[HStyle];
    MapWindowPoints(w.wnd, nullptr, reinterpret_cast<POINT*>(&r), 2);
    const int id = ShowPopup(w.wnd, r, m, w.chrome, w.dpi);
    if (id <= 0) return;
    w.work.custom = id >= MCustom;
    w.work.style = id - (w.work.custom ? MCustom : MFactory);
    SetStyleFont(w);
}
void OnHot(Wnd& w, int h) {
    if (h >= HRow0 && h < HReset) return PickColor(w, h - HRow0);
    switch (h) {
        case HStyle: StyleMenu(w); break;
        case HReset: {  // borra la versión personalizada y vuelve a los colores de fábrica
            const std::wstring ask = L"¿Borrar los colores personalizados de " + std::wstring(kStyles[w.work.style].name) + L"?";
            if (MessageBoxW(w.wnd, ask.c_str(), L"Apariencia", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) break;
            w.work.has[w.work.style] = false;
            w.work.custom = false;
            UpdatePreview(w);
            break;
        }
        case HOk:
            w.apply(w.work);
            Close(w);
            break;
        case HApply: Apply(w); break;
        case HCancel: Cancel(w); break;
        default: break;
    }
}

LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Wnd* w = g_w;
    if (!w || (w->wnd && w->wnd != h)) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT rc;
            GetClientRect(h, &rc);
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, std::max(1L, rc.right), std::max(1L, rc.bottom));
            HGDIOBJ oldBmp = SelectObject(mem, bmp), oldFont = SelectObject(mem, w->ui);
            HGDIOBJ oldBrush = SelectObject(mem, GetStockObject(DC_BRUSH)), oldPen = SelectObject(mem, GetStockObject(DC_PEN));
            Paint(*w, mem, rc);
            BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
            SelectObject(mem, oldPen);
            SelectObject(mem, oldBrush);
            SelectObject(mem, oldFont);
            SelectObject(mem, oldBmp);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_MOUSEMOVE:
            if (!w->tracking) {
                TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, h, 0};
                w->tracking = TrackMouseEvent(&t) != 0;
            }
            SetHover(*w, HitTest(*w, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}));
            return 0;
        case WM_MOUSELEAVE:
            w->tracking = false;
            SetHover(*w, HNone);
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT && w->hover == HReset) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;
        case WM_LBUTTONDOWN:
            w->pressed = HitTest(*w, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            return 0;
        case WM_LBUTTONUP: {
            const int hit = HitTest(*w, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}), pressed = w->pressed;
            w->pressed = HNone;  // antes de OnHot, que puede abrir un menú o un diálogo
            if (hit != HNone && hit == pressed) OnHot(*w, hit);
            return 0;
        }
        case WM_CLOSE: Cancel(*w); return 0;
        case WM_DESTROY: w->done = true; return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

double ContrastRatio(COLORREF a, COLORREF b) {
    // Luminancia relativa de WCAG 2.x.
    auto lum = [](COLORREF c) {
        auto ch = [](BYTE v) {
            const double s = v / 255.0;
            return s <= 0.03928 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * ch(GetRValue(c)) + 0.7152 * ch(GetGValue(c)) + 0.0722 * ch(GetBValue(c));
    };
    double la = lum(a), lb = lum(b);
    if (la < lb) std::swap(la, lb);
    return (la + 0.05) / (lb + 0.05);
}

void ShowAppearance(HWND owner, const Appearance& current, int dpi, const std::function<void(const Appearance&)>& apply) {
    if (g_w) return;  // ya está abierta (la principal queda deshabilitada mientras tanto)
    HINSTANCE inst = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = Proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        // El logo en la barra de título (res/app.rc, ícono 1).
        wc.hIcon = HICON(LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0));
        wc.hIconSm = HICON(LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
        wc.lpszClassName = kClass;
        registered = RegisterClassExW(&wc) != 0;
    }

    auto* w = new Wnd;
    w->owner = owner;
    w->work = w->original = current;
    w->chrome = ChromeTheme(current);
    w->apply = apply;
    w->dpi = dpi;
    w->mdl2 = FontExists(L"Segoe MDL2 Assets");
    w->ui = CreateFontW(-MulDiv(9, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    w->uiSemi = CreateFontW(-MulDiv(9, dpi, 72), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    w->meta = MakeFont(dpi, L"Segoe UI", 11);
    w->metaSemi = MakeFont(dpi, L"Segoe UI", 11, FW_SEMIBOLD);
    w->title = MakeFont(dpi, L"Segoe UI", 13, FW_SEMIBOLD);
    w->glyph = MakeFont(dpi, L"Segoe MDL2 Assets", 14);
    w->glyphBig = MakeFont(dpi, L"Segoe MDL2 Assets", 20);

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    RECT wr{0, 0, w->S(kW), w->S(kH)};
    AdjustWindowRectExForDpi(&wr, style, FALSE, 0, UINT(dpi));
    const int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
    RECT orc;
    GetWindowRect(owner, &orc);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &mi);
    const int x = std::clamp(int(orc.left + orc.right - ww) / 2, int(mi.rcWork.left), std::max(int(mi.rcWork.left), int(mi.rcWork.right) - ww));
    const int y = std::clamp(int(orc.top + orc.bottom - wh) / 2, int(mi.rcWork.top), std::max(int(mi.rcWork.top), int(mi.rcWork.bottom) - wh));

    g_w = w;
    HWND h = CreateWindowExW(0, kClass, L"Apariencia", style, x, y, ww, wh, owner, nullptr, inst, nullptr);
    if (h) {
        w->wnd = h;
        w->view.Create(h, 1);
        // Clic en una línea: la vista previa "salta" ahí, como la principal.
        w->view.onSeek = [](double t) { g_w->view.SetTime(t); };
        Layout(*w);
        SetStyleFont(*w);  // también le da los colores a la vista
        w->view.SetCues(std::vector<Cue>(std::begin(kCues), std::end(kCues)), false);
        w->view.SetTime(kNow);
        w->view.SetFollow(true);
        SetDarkFrame(*w);
        EnableWindow(owner, FALSE);
        ShowWindow(h, SW_SHOW);

        // Bucle propio hasta que se cierre. Los avisos del audio y las teclas globales siguen
        // llegando a la ventana principal por este mismo bucle.
        MSG m;
        while (!w->done) {
            const BOOL r = GetMessageW(&m, nullptr, 0, 0);
            if (r <= 0) {
                if (r == 0) PostQuitMessage(int(m.wParam));  // que lo vea también el bucle principal
                break;
            }
            if (m.message == WM_KEYDOWN && (m.hwnd == h || IsChild(h, m.hwnd))) {
                if (m.wParam == VK_ESCAPE) {
                    Cancel(*w);
                    continue;
                }
                if (m.wParam == VK_RETURN) {
                    OnHot(*w, HOk);
                    continue;
                }
            }
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (IsWindow(h)) Close(*w);
    }
    EnableWindow(owner, TRUE);
    for (HFONT f : {w->ui, w->uiSemi, w->meta, w->metaSemi, w->title, w->glyph, w->glyphBig, w->text})
        if (f) DeleteObject(f);
    delete w;
    g_w = nullptr;
}
