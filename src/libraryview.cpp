#include "libraryview.h"

#include <windowsx.h>

#include <algorithm>

namespace {

const wchar_t kClass[] = L"LilStationLibrary";

// Columnas a 96 DPI: el título usa lo que sobra. Barra de "suena" y márgenes.
constexpr int kDurW = 58, kLangW = 50, kStateW = 128, kBar = 3, kPadLeft = 10, kPadRight = 10;
constexpr int kScrollW = 10;  // barra de desplazamiento (dibujada), en el margen derecho

void Fill(HDC dc, const RECT& r, COLORREF c) {
    SetDCBrushColor(dc, c);
    FillRect(dc, &r, HBRUSH(GetStockObject(DC_BRUSH)));
}

void Cell(HDC dc, const std::wstring& s, RECT r, UINT align) {
    DrawTextW(dc, s.c_str(), -1, &r, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
}

}  // namespace

bool LibraryView::Create(HWND parent, int id) {
    static bool registered = false;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = Proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClass;
        registered = RegisterClassExW(&wc) != 0;
    }
    wnd_ = CreateWindowExW(0, kClass, L"", WS_CHILD | WS_TABSTOP, 0, 0, 0, 0, parent,
                           HMENU(INT_PTR(id)), inst, this);
    return wnd_ != nullptr;
}

LRESULT CALLBACK LibraryView::Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* self = static_cast<LibraryView*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->wnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, LONG_PTR(self));
    }
    auto* self = reinterpret_cast<LibraryView*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (msg == WM_NCDESTROY) SetWindowLongPtrW(h, GWLP_USERDATA, 0);
    return self ? self->Handle(msg, wp, lp) : DefWindowProcW(h, msg, wp, lp);
}

void LibraryView::SetTheme(const Theme& t, HFONT font, HFONT meta, int dpi) {
    th_ = t;
    font_ = font;
    meta_ = meta;
    dpi_ = dpi;
    UpdateScrollBar();
    InvalidateRect(wnd_, nullptr, FALSE);
}

void LibraryView::SetRows(std::vector<LibraryRow> rows) {
    rows_ = std::move(rows);
    if (sel_ >= int(rows_.size()) || (sel_ >= 0 && rows_[size_t(sel_)].pending)) sel_ = -1;
    if (hover_ >= int(rows_.size())) hover_ = -1;
    UpdateScrollBar();
    InvalidateRect(wnd_, nullptr, FALSE);
}

void LibraryView::Select(int i) {
    if (i < 0 || i >= int(rows_.size()) || rows_[size_t(i)].pending) i = -1;
    sel_ = i;
    EnsureVisible(i);
    InvalidateRect(wnd_, nullptr, FALSE);
}

void LibraryView::UserSelect(int i) {
    if (i < 0 || i >= int(rows_.size()) || rows_[size_t(i)].pending || i == sel_) return;
    Select(i);
    if (onSelect) onSelect(i);
}

int LibraryView::RowAt(int y) const {
    if (y < HeadH()) return -1;
    const int i = (y - HeadH() + scroll_) / RowH();
    return i < int(rows_.size()) ? i : -1;
}

void LibraryView::UpdateScrollBar() {
    const int page = std::max(0, height_ - HeadH()), total = int(rows_.size()) * RowH();
    scroll_ = std::clamp(scroll_, 0, std::max(0, total - page));
    RECT rc;
    GetClientRect(wnd_, &rc);
    sb_.Set(RECT{rc.right - S(kScrollW), HeadH(), rc.right, height_}, total, page, scroll_);  // si todo entra, no se ve
    InvalidateRect(wnd_, nullptr, FALSE);
}

void LibraryView::ScrollTo(int y) {
    const int page = std::max(0, height_ - HeadH());
    y = std::clamp(y, 0, std::max(0, int(rows_.size()) * RowH() - page));
    if (y == scroll_) return;
    scroll_ = y;
    UpdateScrollBar();
}

void LibraryView::EnsureVisible(int i) {
    if (i < 0) return;
    const int page = std::max(0, height_ - HeadH()), top = i * RowH();
    if (top < scroll_)
        ScrollTo(top);
    else if (top + RowH() > scroll_ + page)
        ScrollTo(top + RowH() - page);
}

void LibraryView::Paint(HDC dc, const RECT& rc) {
    Fill(dc, rc, th_.bg);
    SetBkMode(dc, TRANSPARENT);
    const int right = rc.right - S(kPadRight);
    const int stateX = right - S(kStateW), langX = stateX - S(kLangW), durX = langX - S(kDurW);
    const int titleX = S(kBar + kPadLeft), titleR = std::max(titleX, durX - S(10));

    // Filas (debajo de la cabecera, que queda fija).
    const RECT body{0, HeadH(), rc.right, rc.bottom};
    HRGN clip = CreateRectRgnIndirect(&body);
    SelectClipRgn(dc, clip);
    if (rows_.empty()) {
        SelectObject(dc, meta_);
        SetTextColor(dc, th_.mute);
        RECT r{S(24), HeadH() + S(40), std::max(S(24), int(rc.right) - S(24)), rc.bottom};
        DrawTextW(dc, L"La biblioteca está vacía.\nPega un link arriba o importa un archivo.", -1, &r,
                  DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
    }
    for (int i = std::max(0, scroll_ / RowH()); i < int(rows_.size()); ++i) {
        const int top = HeadH() + i * RowH() - scroll_;
        if (top >= rc.bottom) break;
        const LibraryRow& r = rows_[size_t(i)];
        const RECT row{0, top, rc.right, top + RowH()};
        const bool sel = i == sel_;
        if (sel)
            Fill(dc, row, th_.hl);
        else if (i == hover_ && !r.pending)
            Fill(dc, row, th_.hover);
        if (r.playing) Fill(dc, RECT{0, row.top, S(kBar), row.bottom}, th_.accent);
        if (th_.style->rowLines) Fill(dc, RECT{0, row.bottom - 1, row.right, row.bottom}, th_.border);
        const COLORREF fg = sel ? th_.onHl : r.pending ? th_.mute : th_.text;
        const COLORREF side = sel ? th_.onHl : th_.mute;
        SelectObject(dc, font_);
        SetTextColor(dc, fg);
        Cell(dc, r.title, RECT{titleX, row.top, titleR, row.bottom}, DT_LEFT);
        SelectObject(dc, meta_);
        SetTextColor(dc, side);
        Cell(dc, r.duration, RECT{durX, row.top, langX - S(10), row.bottom}, DT_RIGHT);
        Cell(dc, r.lang, RECT{langX, row.top, stateX, row.bottom}, DT_LEFT);
        // El estado en curso (bajando, transcribiendo) va en acento para que se note que avanza.
        const bool active = r.pending || r.state.compare(0, 14, L"Transcribiendo") == 0;
        SetTextColor(dc, sel ? th_.onHl : active ? th_.accent : th_.mute);
        Cell(dc, r.state, RECT{stateX, row.top, right, row.bottom}, DT_LEFT);
    }
    SelectClipRgn(dc, nullptr);
    DeleteObject(clip);

    // Cabecera.
    SelectObject(dc, meta_);
    SetTextColor(dc, th_.mute);
    const RECT head{0, 0, rc.right, HeadH()};
    Fill(dc, head, th_.bg);
    Cell(dc, L"Título", RECT{titleX, 0, titleR, HeadH()}, DT_LEFT);
    Cell(dc, L"Duración", RECT{durX, 0, langX - S(10), HeadH()}, DT_RIGHT);
    Cell(dc, L"Idioma", RECT{langX, 0, stateX, HeadH()}, DT_LEFT);
    Cell(dc, L"Estado", RECT{stateX, 0, right, HeadH()}, DT_LEFT);
    Fill(dc, RECT{0, HeadH() - 1, rc.right, HeadH()}, th_.border);
    sb_.Paint(dc, th_);
}

LRESULT LibraryView::Handle(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_SIZE:
            height_ = HIWORD(lp);
            UpdateScrollBar();
            InvalidateRect(wnd_, nullptr, FALSE);
            return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(wnd_, &ps);
            RECT rc;
            GetClientRect(wnd_, &rc);
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, std::max(1L, rc.right), std::max(1L, rc.bottom));
            HGDIOBJ oldBmp = SelectObject(mem, bmp), oldFont = SelectObject(mem, font_);
            Paint(mem, rc);
            BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left,
                   ps.rcPaint.bottom - ps.rcPaint.top, mem, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
            SelectObject(mem, oldFont);
            SelectObject(mem, oldBmp);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(wnd_, &ps);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            wheel_ += GET_WHEEL_DELTA_WPARAM(wp);
            const int steps = wheel_ / WHEEL_DELTA;  // mouse de precisión: se acumulan los pasos chicos
            wheel_ -= steps * WHEEL_DELTA;
            if (steps) ScrollTo(scroll_ - steps * 3 * RowH());
            return 0;
        }
        case WM_GETDLGCODE: return DLGC_WANTARROWS;
        case WM_KEYDOWN: {
            const int n = int(rows_.size()), page = std::max(1, (height_ - HeadH()) / RowH());
            int i = sel_;
            switch (wp) {
                case VK_UP: i = sel_ < 0 ? 0 : sel_ - 1; break;
                case VK_DOWN: i = sel_ + 1; break;
                case VK_PRIOR: i = std::max(0, sel_ - page); break;
                case VK_NEXT: i = std::min(n - 1, sel_ + page); break;
                case VK_HOME: i = 0; break;
                case VK_END: i = n - 1; break;
                case VK_DELETE:
                    if (sel_ >= 0 && onDelete) onDelete(sel_);
                    return 0;
                default: return 0;
            }
            UserSelect(i);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!tracking_) {
                TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, wnd_, 0};
                tracking_ = TrackMouseEvent(&t) != 0;
            }
            const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int y = 0;
            if (sb_.OnMove(p, y)) {
                ScrollTo(y);
                return 0;
            }
            const bool onBar = sb_.Contains(p);
            if (sb_.SetHot(onBar)) InvalidateRect(wnd_, nullptr, FALSE);
            const int row = onBar ? -1 : RowAt(p.y);
            if (row != hover_) {
                hover_ = row;
                InvalidateRect(wnd_, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            tracking_ = false;
            sb_.SetHot(false);
            hover_ = -1;
            InvalidateRect(wnd_, nullptr, FALSE);
            return 0;
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN: {
            SetFocus(wnd_);
            const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int y = 0;
            if (msg == WM_LBUTTONDOWN && sb_.OnDown(wnd_, p, y)) {
                ScrollTo(y);
                InvalidateRect(wnd_, nullptr, FALSE);
            } else if (!sb_.Contains(p)) {
                UserSelect(RowAt(p.y));
            }
            return 0;
        }
        case WM_LBUTTONUP:
            if (sb_.OnUp()) InvalidateRect(wnd_, nullptr, FALSE);
            return 0;
        case WM_CAPTURECHANGED:
            sb_.Cancel();
            InvalidateRect(wnd_, nullptr, FALSE);
            return 0;
        case WM_LBUTTONDBLCLK: {
            const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            const int row = sb_.Contains(p) ? -1 : RowAt(p.y);
            if (row >= 0 && row == sel_ && onActivate) onActivate(row);
            return 0;
        }
        case WM_CONTEXTMENU: {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int row = sel_;
            if (p.x == -1 && p.y == -1) {  // desde el teclado: sobre la fila elegida
                p = {S(40), row >= 0 ? HeadH() + (row + 1) * RowH() - scroll_ : HeadH()};
                ClientToScreen(wnd_, &p);
            } else {
                POINT c = p;
                ScreenToClient(wnd_, &c);
                row = RowAt(c.y);
            }
            if (row >= 0 && row == sel_ && onContext) onContext(row, p);
            return 0;
        }
    }
    return DefWindowProcW(wnd_, msg, wp, lp);
}
