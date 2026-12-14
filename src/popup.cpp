#include "popup.h"

#include <windowsx.h>

#include <algorithm>

namespace {

const wchar_t kClass[] = L"LilStationPopup";
constexpr int kItemH = 28, kHeaderH = 24, kSepH = 9, kPadY = 4, kTextX = 28;

struct State {
    const std::vector<PopupItem>* items = nullptr;
    Theme th{};
    int dpi = 96;
    HFONT font = nullptr;
    std::vector<int> tops;  // tops[i] = y de la fila i; tops[n] = fin de la última
    int hover = -1, chosen = 0;
    bool open = true;
    int S(int v) const { return MulDiv(v, dpi, 96); }
};

bool Selectable(const PopupItem& it) { return !it.text.empty() && !it.header && !it.disabled; }

int Height(const State& s, const PopupItem& it) {
    return it.text.empty() ? s.S(kSepH) : it.header ? s.S(kHeaderH) : s.S(kItemH);
}

int RowAt(const State& s, POINT p, const RECT& client) {
    if (!PtInRect(&client, p)) return -1;
    for (size_t i = 0; i + 1 < s.tops.size(); ++i)
        if (p.y >= s.tops[i] && p.y < s.tops[i + 1]) return Selectable((*s.items)[i]) ? int(i) : -1;
    return -1;
}

void Fill(HDC dc, const RECT& r, COLORREF c) {
    SetDCBrushColor(dc, c);
    FillRect(dc, &r, HBRUSH(GetStockObject(DC_BRUSH)));
}

void Paint(const State& s, HDC dc, const RECT& rc) {
    Fill(dc, rc, s.th.border);  // borde de 1 px
    Fill(dc, RECT{1, 1, rc.right - 1, rc.bottom - 1}, s.th.bg);
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, s.font);
    for (size_t i = 0; i < s.items->size(); ++i) {
        const PopupItem& it = (*s.items)[i];
        const RECT row{1, s.tops[i], rc.right - 1, s.tops[i + 1]};
        if (it.text.empty()) {
            const int y = (row.top + row.bottom) / 2;
            Fill(dc, RECT{s.S(8), y, rc.right - s.S(8), y + 1}, s.th.border);
            continue;
        }
        if (int(i) == s.hover) Fill(dc, row, s.th.hover);
        if (it.checked) {
            const int cx = s.S(14), cy = (row.top + row.bottom) / 2, r = s.S(3);
            SelectObject(dc, GetStockObject(DC_BRUSH));
            SelectObject(dc, GetStockObject(DC_PEN));
            SetDCBrushColor(dc, s.th.accent);
            SetDCPenColor(dc, s.th.accent);
            Ellipse(dc, cx - r, cy - r, cx + r + 1, cy + r + 1);
        }
        SetTextColor(dc, it.header || it.disabled ? s.th.mute : s.th.text);
        RECT tr{it.header ? s.S(12) : s.S(kTextX), row.top, rc.right - s.S(12), row.bottom};
        DrawTextW(dc, it.text.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
}

LRESULT CALLBACK Proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto* s = reinterpret_cast<State*>(GetWindowLongPtrW(w, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE:
            SetWindowLongPtrW(w, GWLP_USERDATA, LONG_PTR(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
            break;
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;  // la ventana principal sigue activa
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(w, &ps);
            RECT rc;
            GetClientRect(w, &rc);
            Paint(*s, dc, rc);  // pocas filas y sin animación: no hace falta doble buffer
            EndPaint(w, &ps);
            return 0;
        }
        case WM_MOUSEMOVE: {
            RECT rc;
            GetClientRect(w, &rc);
            const int row = RowAt(*s, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, rc);
            if (row != s->hover) {
                s->hover = row;
                InvalidateRect(w, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN: {  // con la captura, un clic afuera también llega acá: cierra
            RECT rc;
            GetClientRect(w, &rc);
            if (!PtInRect(&rc, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)})) s->open = false;
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_RBUTTONUP: {
            RECT rc;
            GetClientRect(w, &rc);
            const int row = RowAt(*s, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, rc);
            if (row >= 0) {
                s->chosen = (*s->items)[size_t(row)].id;
                s->open = false;
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (s && HWND(lp) != w) s->open = false;
            return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

void MoveHover(State& s, int dir) {
    const int n = int(s.items->size());
    int i = s.hover >= 0 ? s.hover : dir > 0 ? -1 : n;
    for (int k = 0; k < n; ++k) {
        i = (i + dir + n) % n;
        if (Selectable((*s.items)[size_t(i)])) {
            s.hover = i;
            return;
        }
    }
}

}  // namespace

int ShowPopup(HWND owner, const RECT& anchor, const std::vector<PopupItem>& items, const Theme& t, int dpi,
              bool rightAlign, bool up) {
    if (items.empty()) return 0;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = Proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClass;
        registered = RegisterClassExW(&wc) != 0;
    }

    State s;
    s.items = &items;
    s.th = t;
    s.dpi = dpi;
    s.font = CreateFontW(-MulDiv(9, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

    // Medidas: el texto más ancho define el ancho.
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, s.font);
    int textW = 0;
    for (const PopupItem& it : items) {
        SIZE sz{};
        GetTextExtentPoint32W(dc, it.text.c_str(), int(it.text.size()), &sz);
        textW = std::max(textW, int(sz.cx) + (it.header ? s.S(12) : s.S(kTextX)));
    }
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    s.tops.push_back(1 + s.S(kPadY));
    for (const PopupItem& it : items) s.tops.push_back(s.tops.back() + Height(s, it));
    const int w = std::max(textW + s.S(24), s.S(140)), h = s.tops.back() + s.S(kPadY) + 1;

    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& wa = mi.rcWork;
    int x = rightAlign ? anchor.right - w : anchor.left;
    x = std::max(int(wa.left), std::min(x, int(wa.right) - w));
    int y = up ? anchor.top - h : anchor.bottom;
    if (up && y < wa.top) y = anchor.bottom;
    if (!up && y + h > wa.bottom) y = anchor.top - h;
    y = std::clamp(y, int(wa.top), std::max(int(wa.top), int(wa.bottom) - h));

    HWND root = GetAncestor(owner, GA_ROOT);
    HWND wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, kClass, L"", WS_POPUP, x, y, w, h,
                               root, nullptr, inst, &s);
    if (!wnd) {
        DeleteObject(s.font);
        return 0;
    }
    ShowWindow(wnd, SW_SHOWNOACTIVATE);
    SetCapture(wnd);
    const HWND front = GetForegroundWindow();

    // Bucle propio mientras el menú está abierto: el teclado llega a la ventana con el foco y
    // se atiende acá; el mouse llega al menú por la captura.
    while (s.open) {
        MSG m;
        if (!PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (GetForegroundWindow() != front || GetCapture() != wnd) break;  // otra ventana pasó adelante
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 100, QS_ALLINPUT);
            continue;
        }
        if (m.message == WM_QUIT) {
            PostQuitMessage(int(m.wParam));
            break;
        }
        if (m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN) {
            switch (m.wParam) {
                case VK_DOWN: MoveHover(s, 1); break;
                case VK_UP: MoveHover(s, -1); break;
                case VK_RETURN:
                case VK_SPACE:
                    if (s.hover >= 0) s.chosen = items[size_t(s.hover)].id;
                    s.open = false;
                    break;
                default: s.open = false; break;  // Esc, Alt y cualquier otra tecla cierran
            }
            InvalidateRect(wnd, nullptr, FALSE);
            continue;
        }
        if (m.message == WM_CHAR || m.message == WM_SYSCHAR || m.message == WM_KEYUP || m.message == WM_SYSKEYUP)
            continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    s.open = false;
    if (GetCapture() == wnd) ReleaseCapture();
    DestroyWindow(wnd);
    DeleteObject(s.font);
    return s.chosen;
}
