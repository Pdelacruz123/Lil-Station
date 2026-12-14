#include "about.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>

#include "process.h"  // ExeDir, FileExists

namespace {

const wchar_t kClass[] = L"LilStationAbout";
const wchar_t kRepo[] = L"https://github.com/Pdelacruz123/Lil-Station";
constexpr int kWidth = 430, kPad = 22, kLogo = 56, kKeyCol = 180;
constexpr int kIconId = 1;  // res/app.rc

enum FontId { FTitle, FBody, FSemi, FSmall, FCount };
enum Kind { KText, KLink, KKey };

struct Block {
    Kind kind;
    std::wstring a, b;    // texto; en KKey, acción y tecla
    int font;
    bool mute;
    int gap;              // espacio antes, a 96 DPI
    std::wstring target;  // KLink: dirección web o archivo
    RECT rc{};
};

struct AboutWnd {
    HWND wnd = nullptr;
    Theme th{};
    int dpi = 96;
    HFONT f[FCount] = {};
    HICON logo = nullptr;
    std::vector<Block> blocks;
    RECT close{}, copy{};
    int hover = -1;  // índice del bloque bajo el mouse; kCloseHot = el botón Cerrar
    bool tracking = false;
    int S(int v) const { return MulDiv(v, dpi, 96); }
};
constexpr int kCloseHot = 10000;
AboutWnd* g_about = nullptr;  // una sola a la vez

HFONT MakeFont(int dpi, int px, int weight) {
    return CreateFontW(-MulDiv(px, dpi, 96), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

void Fill(HDC dc, const RECT& r, COLORREF c) {
    SetDCBrushColor(dc, c);
    FillRect(dc, &r, HBRUSH(GetStockObject(DC_BRUSH)));
}

// Ubica cada bloque para el ancho de la ventana y devuelve el alto del contenido.
int Layout(AboutWnd& w, HDC dc) {
    const int left = w.S(kPad), right = w.S(kWidth) - w.S(kPad);
    int y = w.S(kPad) + w.S(kLogo) + w.S(14);
    for (Block& b : w.blocks) {
        y += w.S(b.gap);
        SelectObject(dc, w.f[b.font]);
        RECT r{left, y, right, y};
        if (b.kind == KText) {
            DrawTextW(dc, b.a.c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
            r.right = right;
        } else {
            DrawTextW(dc, b.a.c_str(), -1, &r, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
            if (b.kind == KKey) r.right = right;
        }
        b.rc = r;
        y = r.bottom;
    }
    y += w.S(20);
    w.close = {right - w.S(90), y, right, y + w.S(30)};
    w.copy = {left, y, w.close.left - w.S(8), y + w.S(30)};
    return y + w.S(30) + w.S(kPad);
}

void Paint(AboutWnd& w, HDC dc, const RECT& rc) {
    const Theme& t = w.th;
    Fill(dc, rc, t.bg);
    SetBkMode(dc, TRANSPARENT);
    const int left = w.S(kPad), tx = left + w.S(kLogo) + w.S(14);
    if (w.logo) DrawIconEx(dc, left, w.S(kPad), w.logo, w.S(kLogo), w.S(kLogo), 0, nullptr, DI_NORMAL);
    SelectObject(dc, w.f[FTitle]);
    SetTextColor(dc, t.text);
    RECT r{tx, w.S(kPad) + w.S(4), rc.right - left, w.S(kPad) + w.S(34)};
    DrawTextW(dc, L"Lil Station", -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SelectObject(dc, w.f[FBody]);
    SetTextColor(dc, t.mute);
    r = {tx, w.S(kPad) + w.S(34), rc.right - left, w.S(kPad) + w.S(kLogo)};
    DrawTextW(dc, L"Clases y charlas, sin abrir el navegador", -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

    for (size_t i = 0; i < w.blocks.size(); ++i) {
        const Block& b = w.blocks[i];
        SelectObject(dc, w.f[b.font]);
        RECT br = b.rc;
        if (b.kind == KText) {
            SetTextColor(dc, b.mute ? t.mute : t.text);
            DrawTextW(dc, b.a.c_str(), -1, &br, DT_WORDBREAK | DT_NOPREFIX);
        } else if (b.kind == KLink) {
            SetTextColor(dc, t.accent);
            DrawTextW(dc, b.a.c_str(), -1, &br, DT_SINGLELINE | DT_NOPREFIX);
            Fill(dc, RECT{br.left, br.bottom - 1, br.right, br.bottom}, t.accent);  // subrayado: se nota que es un link
        } else {
            SetTextColor(dc, t.text);
            DrawTextW(dc, b.a.c_str(), -1, &br, DT_SINGLELINE | DT_NOPREFIX);
            br.left += w.S(kKeyCol);
            SetTextColor(dc, t.mute);
            DrawTextW(dc, b.b.c_str(), -1, &br, DT_SINGLELINE | DT_NOPREFIX);
        }
    }

    SelectObject(dc, w.f[FSmall]);
    SetTextColor(dc, t.mute);
    RECT cr = w.copy;
    DrawTextW(dc, L"© 2026 Pdelacruz123 · Licencia MIT", -1, &cr, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, w.hover == kCloseHot ? t.hover : t.bg);
    SetDCPenColor(dc, t.border);
    RoundRect(dc, w.close.left, w.close.top, w.close.right, w.close.bottom, w.S(6), w.S(6));
    SelectObject(dc, w.f[FBody]);
    SetTextColor(dc, t.text);
    RECT xr = w.close;
    DrawTextW(dc, L"Cerrar", -1, &xr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

int HitTest(const AboutWnd& w, POINT p) {
    if (PtInRect(&w.close, p)) return kCloseHot;
    for (size_t i = 0; i < w.blocks.size(); ++i)
        if (w.blocks[i].kind == KLink && PtInRect(&w.blocks[i].rc, p)) return int(i);
    return -1;
}

void Open(const std::wstring& target) {
    // Solo dos destinos fijos, escritos en este archivo: el repositorio y los avisos de terceros.
    if (target.compare(0, 8, L"https://") != 0 && !FileExists(target)) return;
    ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    AboutWnd* w = g_about;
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
            HGDIOBJ oldBmp = SelectObject(mem, bmp), oldFont = SelectObject(mem, w->f[FBody]);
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
        case WM_MOUSEMOVE: {
            if (!w->tracking) {
                TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, h, 0};
                w->tracking = TrackMouseEvent(&t) != 0;
            }
            const int hot = HitTest(*w, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            if (hot != w->hover) {
                w->hover = hot;
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            w->tracking = false;
            w->hover = -1;
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, w->hover >= 0 ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_LBUTTONUP: {
            const int hot = HitTest(*w, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            if (hot == kCloseHot)
                DestroyWindow(h);
            else if (hot >= 0)
                Open(w->blocks[size_t(hot)].target);
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE || wp == VK_RETURN) DestroyWindow(h);
            return 0;
        case WM_NCDESTROY:
            for (HFONT f : w->f) DeleteObject(f);
            if (w->logo) DestroyIcon(w->logo);
            delete w;
            g_about = nullptr;
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

void ShowAbout(HWND owner, const Theme& t, int dpi, const std::vector<std::pair<std::wstring, std::wstring>>& keys) {
    if (g_about) {
        SetForegroundWindow(g_about->wnd);
        return;
    }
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

    auto* w = new AboutWnd;
    w->th = t;
    w->dpi = dpi;
    w->f[FTitle] = MakeFont(dpi, 22, FW_SEMIBOLD);
    w->f[FBody] = MakeFont(dpi, 12, FW_NORMAL);
    w->f[FSemi] = MakeFont(dpi, 12, FW_SEMIBOLD);
    w->f[FSmall] = MakeFont(dpi, 11, FW_NORMAL);
    w->logo = HICON(LoadImageW(inst, MAKEINTRESOURCEW(kIconId), IMAGE_ICON, w->S(kLogo), w->S(kLogo), 0));

    auto text = [&](const wchar_t* s, int font, bool mute, int gap) { w->blocks.push_back({KText, s, L"", font, mute, gap}); };
    auto link = [&](const wchar_t* s, int font, int gap, const std::wstring& target) {
        w->blocks.push_back({KLink, s, L"", font, false, gap, target});
    };
    text(L"Pegas un link de YouTube (u otro sitio) o importas un archivo, y Lil Station baja solo el audio, "
         L"lo reproduce de fondo y arma la transcripción para seguirla o saltar a cualquier momento. Las teclas "
         L"globales funcionan aunque estés en otro programa.",
         FBody, false, 0);
    text(L"Está pensada para escuchar mientras la PC está ocupada con algo pesado: usa muy poca memoria y todo "
         L"se procesa en tu PC, sin cuentas ni servidores.",
         FBody, false, 8);
    text(L"¿Quieres colaborar?", FSemi, false, 18);
    text(L"Lil Station es gratis y de código abierto. Si encuentras un error, tienes una idea o quieres sumar "
         L"código, diseño, traducciones o pruebas en otras PCs, toda ayuda suma. El proyecto está en GitHub:",
         FBody, false, 4);
    link(L"github.com/Pdelacruz123/Lil-Station", FBody, 6, kRepo);
    // shortcut: las teclas se muestran acá hasta que exista Opciones > Teclas.
    text(L"Teclas globales", FSemi, false, 18);
    for (size_t i = 0; i < keys.size(); ++i)
        w->blocks.push_back({KKey, keys[i].first, keys[i].second, FBody, false, i ? 2 : 4});
    text(L"Usa whisper.cpp y ggml (MIT), el modelo Parakeet TDT 0.6B v3 de NVIDIA (CC BY 4.0), yt-dlp y Deno. "
         L"Estos dos últimos no vienen incluidos: se bajan de sus páginas oficiales.",
         FSmall, true, 18);
    link(L"Avisos de terceros", FSmall, 4, ExeDir() + L"\\THIRD_PARTY_NOTICES.txt");

    HDC dc = GetDC(nullptr);
    const int clientH = Layout(*w, dc);
    ReleaseDC(nullptr, dc);

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    RECT wr{0, 0, w->S(kWidth), clientH};
    AdjustWindowRectExForDpi(&wr, style, FALSE, 0, UINT(dpi));
    const int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
    RECT orc;
    GetWindowRect(owner, &orc);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &mi);
    const int x = std::clamp(int(orc.left + orc.right - ww) / 2, int(mi.rcWork.left), std::max(int(mi.rcWork.left), int(mi.rcWork.right) - ww));
    const int y = std::clamp(int(orc.top + orc.bottom - wh) / 2, int(mi.rcWork.top), std::max(int(mi.rcWork.top), int(mi.rcWork.bottom) - wh));

    g_about = w;
    HWND h = CreateWindowExW(0, kClass, L"Acerca de Lil Station", style, x, y, ww, wh, owner, nullptr, inst, nullptr);
    if (!h) {  // si no llegó a WM_NCDESTROY (que libera todo), se libera acá
        if (g_about) {
            for (HFONT f : g_about->f) DeleteObject(f);
            if (g_about->logo) DestroyIcon(g_about->logo);
            delete g_about;
            g_about = nullptr;
        }
        return;
    }
    w->wnd = h;
    const BOOL dark = IsDark(t.bg);
    DwmSetWindowAttribute(h, 20, &dark, sizeof(dark));  // 20 = DWMWA_USE_IMMERSIVE_DARK_MODE (ver main.cpp)
    ShowWindow(h, SW_SHOW);
}
