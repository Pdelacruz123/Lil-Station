#include "transcript.h"

#include <windowsx.h>

#include <algorithm>
#include <cstdio>

#include "library.h"  // FormatTime
#include "popup.h"
#include "process.h"  // FromUtf8

namespace {

const wchar_t kClass[] = L"LilStationTranscript";

// Medidas a 96 DPI (mismas que .row de la galería): barra lateral, márgenes y alto mínimo.
constexpr int kBar = 3, kPadLeft = 10, kPadRight = 14, kPadY = 6, kTimeTop = 2;
constexpr int kScrollW = 10;  // barra de desplazamiento (dibujada), dentro del margen derecho

// Después de mover la lista a mano, el seguimiento vuelve solo pasado este tiempo sin moverla.
constexpr UINT_PTR kResumeTimer = 1;
constexpr UINT kResumeMs = 10000;

bool ParseTime(const std::string& s, double& out) {
    int h = 0, m = 0, sec = 0, ms = 0;
    char sep = 0;
    if (sscanf_s(s.c_str(), " %d:%d:%d%c%d", &h, &m, &sec, &sep, 1, &ms) != 5) return false;
    if (m < 0 || m > 59 || sec < 0 || sec > 59 || ms < 0 || ms > 999 || h < 0) return false;
    out = h * 3600.0 + m * 60.0 + sec + ms / 1000.0;
    return true;
}

bool Blank(const std::string& s) { return s.find_first_not_of(" \t\r") == std::string::npos; }

}  // namespace

std::vector<Cue> ParseSrt(const std::string& in, bool partial) {
    std::vector<Cue> out;
    std::vector<std::string> block;
    // Una entrada: número (opcional), "inicio --> fin" y una o más líneas de texto.
    auto flush = [&] {
        size_t t = 0;
        while (t < block.size() && block[t].find("-->") == std::string::npos) ++t;
        Cue c;
        if (t < block.size()) {
            const size_t arrow = block[t].find("-->");
            if (ParseTime(block[t].substr(0, arrow), c.start) && ParseTime(block[t].substr(arrow + 3), c.end)) {
                std::string text;
                for (size_t i = t + 1; i < block.size(); ++i) text += (text.empty() ? "" : " ") + block[i];
                c.text = FromUtf8(text);
                if (!c.text.empty()) out.push_back(std::move(c));
            }
        }
        block.clear();
    };
    size_t pos = in.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;  // BOM de UTF-8
    while (pos < in.size()) {
        size_t nl = in.find('\n', pos);
        const bool lastLine = nl == std::string::npos;
        if (lastLine) nl = in.size();
        std::string line = in.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        pos = nl + 1;
        if (Blank(line))
            flush();
        else
            block.push_back(std::move(line));
    }
    if (!partial) flush();  // un .srt completo puede no tener la línea en blanco final
    return out;
}

std::vector<Cue> LoadSrt(const std::wstring& path) {
    // FILE_SHARE_DELETE: el transcriptor renombra el .part a .srt al terminar, aunque lo estemos leyendo.
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER size{};
    std::string data;
    // Límite: 32 MB son muchas horas de subtítulos; algo más grande no es un .srt razonable.
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (32LL << 20)) {
        data.resize(size_t(size.QuadPart));
        DWORD read = 0;
        if (!ReadFile(h, data.data(), DWORD(data.size()), &read, nullptr)) read = 0;
        data.resize(read);
    }
    CloseHandle(h);
    const bool partial = path.size() > 5 && !_wcsicmp(path.c_str() + path.size() - 5, L".part");
    return ParseSrt(data, partial);
}

// ------------------------------------------------------------------ ventana
bool TranscriptView::Create(HWND parent, int id) {
    static bool registered = false;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = Proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClass;
        registered = RegisterClassExW(&wc) != 0;
    }
    wnd_ = CreateWindowExW(0, kClass, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 0, 0, parent,
                           HMENU(INT_PTR(id)), inst, this);
    return wnd_ != nullptr;
}

LRESULT CALLBACK TranscriptView::Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* self = static_cast<TranscriptView*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->wnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, LONG_PTR(self));
    }
    auto* self = reinterpret_cast<TranscriptView*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (msg == WM_NCDESTROY) SetWindowLongPtrW(h, GWLP_USERDATA, 0);
    return self ? self->Handle(msg, wp, lp) : DefWindowProcW(h, msg, wp, lp);
}

void TranscriptView::SetTheme(const Theme& t, HFONT font, HFONT timeFont, HFONT timeBold, int dpi) {
    th_ = t;
    font_ = font;
    timeFont_ = timeFont;
    timeBold_ = timeBold;
    dpi_ = dpi;
    Measure();
    UpdateScrollBar();
    InvalidateRect(wnd_, nullptr, FALSE);
}

void TranscriptView::SetCues(std::vector<Cue> cues, bool keepScroll) {
    cues_ = std::move(cues);
    cur_ = hover_ = -1;
    if (!keepScroll) scroll_ = 0;
    Measure();
    UpdateScrollBar();
    InvalidateRect(wnd_, nullptr, FALSE);
}

void TranscriptView::SetEmptyText(const std::wstring& text) {
    empty_ = text;
    if (cues_.empty()) InvalidateRect(wnd_, nullptr, FALSE);
}

void TranscriptView::SetTime(double t) {
    // Última línea que ya empezó; entre dos líneas sigue resaltada la anterior.
    const auto it = std::upper_bound(cues_.begin(), cues_.end(), t, [](double v, const Cue& c) { return v < c.start; });
    const int cur = int(it - cues_.begin()) - 1;
    if (cur == cur_) return;
    cur_ = cur;
    InvalidateRect(wnd_, nullptr, FALSE);  // cambian también los colores de "ya dicho" entre medio
    if (follow_) ShowCurrent(false);
}

void TranscriptView::SetFollow(bool follow) {
    KillTimer(wnd_, kResumeTimer);
    paused_ = false;
    follow_ = follow;
    if (follow_) ShowCurrent(true);
}

void TranscriptView::Measure() {
    tops_.assign(cues_.size() + 1, 0);
    if (!font_ || width_ <= 0) return;
    const int textW = std::max(S(20), width_ - S(kBar + kPadLeft + th_.style->timeCol + kPadRight));
    HDC dc = GetDC(wnd_);
    HGDIOBJ old = SelectObject(dc, font_);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    for (size_t i = 0; i < cues_.size(); ++i) {
        RECT r{0, 0, textW, 0};
        DrawTextW(dc, cues_[i].text.c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
        tops_[i + 1] = tops_[i] + std::max(int(r.bottom), int(tm.tmHeight)) + 2 * S(kPadY);
    }
    SelectObject(dc, old);
    ReleaseDC(wnd_, dc);
}

void TranscriptView::UpdateScrollBar() {
    const int total = tops_.empty() ? 0 : tops_.back();
    scroll_ = std::clamp(scroll_, 0, std::max(0, total - height_));
    sb_.Set(RECT{width_ - S(kScrollW), 0, width_, height_}, total, height_, scroll_);  // si todo entra, no se ve
    InvalidateRect(wnd_, nullptr, FALSE);
}

void TranscriptView::ScrollTo(int y, bool byUser) {
    const int total = tops_.empty() ? 0 : tops_.back();
    y = std::clamp(y, 0, std::max(0, total - height_));
    if (y == scroll_) return;
    scroll_ = y;
    UpdateScrollBar();
    if (byUser && (follow_ || paused_)) {
        if (follow_) {
            follow_ = false;
            if (onUnfollow) onUnfollow();
        }
        paused_ = true;
        SetTimer(wnd_, kResumeTimer, kResumeMs, nullptr);  // cada movimiento reinicia la cuenta
    }
}

// Mantiene la línea actual a la vista. Solo mueve la lista si la línea se va de la franja
// central, para que no salte con cada línea nueva.
void TranscriptView::ShowCurrent(bool force) {
    if (cur_ < 0 || height_ <= 0) return;
    const int top = tops_[size_t(cur_)] - scroll_, bottom = tops_[size_t(cur_) + 1] - scroll_;
    if (force || top < height_ * 15 / 100 || bottom > height_ * 85 / 100) ScrollTo(tops_[size_t(cur_)] - height_ / 3, false);
}

int TranscriptView::RowAt(int y) const {
    if (cues_.empty()) return -1;
    const int yy = y + scroll_;
    if (yy < 0 || yy >= tops_.back()) return -1;
    return int(std::upper_bound(tops_.begin(), tops_.end(), yy) - tops_.begin()) - 1;
}

void TranscriptView::InvalidateRow(int i) {
    if (i < 0 || i >= int(cues_.size())) return;
    RECT r{0, tops_[size_t(i)] - scroll_, width_, tops_[size_t(i) + 1] - scroll_};
    InvalidateRect(wnd_, &r, FALSE);
}

static void Fill(HDC dc, const RECT& r, COLORREF c) {
    SetDCBrushColor(dc, c);
    FillRect(dc, &r, HBRUSH(GetStockObject(DC_BRUSH)));
}

void TranscriptView::Paint(HDC dc, const RECT& rc) {
    Fill(dc, rc, th_.bg);
    SetBkMode(dc, TRANSPARENT);
    if (cues_.empty()) {
        SelectObject(dc, timeFont_);
        SetTextColor(dc, th_.mute);
        RECT r{S(24), rc.bottom / 4, std::max(S(24), int(rc.right) - S(24)), rc.bottom};
        DrawTextW(dc, empty_.c_str(), -1, &r, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
        return;
    }
    const int timeX = S(kBar + kPadLeft), textX = timeX + S(th_.style->timeCol);
    int i = std::max(0, RowAt(0));
    for (; i < int(cues_.size()) && tops_[size_t(i)] - scroll_ < rc.bottom; ++i) {
        const Cue& c = cues_[size_t(i)];
        const RECT row{0, tops_[size_t(i)] - scroll_, rc.right, tops_[size_t(i) + 1] - scroll_};
        const bool cur = i == cur_, hover = i == hover_;
        if (cur)
            Fill(dc, row, th_.hl);
        else if (hover)
            Fill(dc, row, th_.hover);
        if (cur) Fill(dc, RECT{0, row.top, S(kBar), row.bottom}, th_.accent);
        if (th_.style->rowLines) Fill(dc, RECT{0, row.bottom - 1, row.right, row.bottom}, th_.border);

        SelectObject(dc, cur ? timeBold_ : timeFont_);
        // Con Resaltado = Acento (Clásico, Retro) el acento no se vería sobre el resaltado.
        SetTextColor(dc, cur ? (th_.hl == th_.accent ? th_.onHl : th_.accent) : hover ? th_.accent : th_.mute);
        RECT tr{timeX, row.top + S(kPadY + kTimeTop), textX, row.bottom};
        DrawTextW(dc, FormatTime(c.start).c_str(), -1, &tr, DT_SINGLELINE | DT_NOPREFIX);

        SelectObject(dc, font_);
        SetTextColor(dc, cur ? th_.onHl : i < cur_ ? th_.mute : th_.text);
        RECT xr{textX, row.top + S(kPadY), std::max(textX + S(20), int(rc.right) - S(kPadRight)), row.bottom};
        DrawTextW(dc, c.text.c_str(), -1, &xr, DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
    }
    sb_.Paint(dc, th_);
}

void TranscriptView::CopyText(int row) {
    std::wstring text;
    for (int i = 0; i < int(cues_.size()); ++i)
        if (row < 0 || i == row) text += FormatTime(cues_[size_t(i)].start) + L"  " + cues_[size_t(i)].text + L"\r\n";
    if (text.empty() || !OpenClipboard(wnd_)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        memcpy(GlobalLock(mem), text.c_str(), bytes);
        GlobalUnlock(mem);
        if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);  // si se aceptó, ahora es del sistema
    }
    CloseClipboard();
}

LRESULT TranscriptView::Handle(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_SIZE: {
            height_ = HIWORD(lp);
            if (LOWORD(lp) != width_) {
                width_ = LOWORD(lp);
                Measure();
            }
            UpdateScrollBar();
            if (follow_) ShowCurrent(false);
            InvalidateRect(wnd_, nullptr, FALSE);
            return 0;
        }
        case WM_TIMER:
            if (wp == kResumeTimer) {
                SetFollow(true);
                if (onRefollow) onRefollow();
            }
            return 0;
        case WM_ERASEBKGND: return 1;  // se pinta todo en WM_PAINT, con doble buffer (sin parpadeo)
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
            if (steps) ScrollTo(scroll_ - steps * 3 * S(20), true);
            return 0;
        }
        case WM_GETDLGCODE: return DLGC_WANTARROWS;
        case WM_KEYDOWN: {
            const int total = tops_.empty() ? 0 : tops_.back();
            int y = scroll_;
            switch (wp) {
                case VK_UP: y -= S(20); break;
                case VK_DOWN: y += S(20); break;
                case VK_PRIOR: y -= height_ * 9 / 10; break;
                case VK_NEXT: y += height_ * 9 / 10; break;
                case VK_HOME: y = 0; break;
                case VK_END: y = total; break;
                default: return 0;
            }
            ScrollTo(y, true);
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
                ScrollTo(y, true);
                return 0;
            }
            const bool onBar = sb_.Contains(p);
            if (sb_.SetHot(onBar)) InvalidateRect(wnd_, &sb_.Area(), FALSE);
            const int row = onBar ? -1 : RowAt(p.y);
            if (row != hover_) {
                InvalidateRow(hover_);
                hover_ = row;
                InvalidateRow(hover_);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            tracking_ = false;
            if (sb_.SetHot(false)) InvalidateRect(wnd_, &sb_.Area(), FALSE);
            InvalidateRow(hover_);
            hover_ = -1;
            return 0;
        case WM_LBUTTONDOWN: {
            SetFocus(wnd_);
            int y = 0;
            if (sb_.OnDown(wnd_, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, y)) {
                ScrollTo(y, true);
                InvalidateRect(wnd_, &sb_.Area(), FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (sb_.OnUp()) {  // se soltó la barra: no es un clic en una línea
                InvalidateRect(wnd_, &sb_.Area(), FALSE);
                return 0;
            }
            const int row = sb_.Contains(p) ? -1 : RowAt(p.y);
            if (row >= 0 && onSeek) onSeek(cues_[size_t(row)].start);
            return 0;
        }
        case WM_CAPTURECHANGED:
            sb_.Cancel();
            InvalidateRect(wnd_, &sb_.Area(), FALSE);
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                POINT p;
                GetCursorPos(&p);
                ScreenToClient(wnd_, &p);
                SetCursor(LoadCursorW(nullptr, RowAt(p.y) >= 0 && !sb_.Contains(p) ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_CONTEXTMENU: {
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int row = cur_;
            if (p.x == -1 && p.y == -1) {  // desde el teclado (Shift+F10): sobre la línea actual
                RECT r{0, 0, 0, 0};
                if (cur_ >= 0) r.top = tops_[size_t(cur_)] - scroll_;
                p = {S(20), r.top};
                ClientToScreen(wnd_, &p);
            } else {
                POINT c = p;
                ScreenToClient(wnd_, &c);
                row = RowAt(c.y);
            }
            std::vector<PopupItem> items(2);
            items[0] = {1, L"Copiar línea", false, row < 0};
            items[1] = {2, L"Copiar todo", false, cues_.empty()};
            const int cmd = ShowPopup(wnd_, RECT{p.x, p.y, p.x, p.y}, items, th_, dpi_);
            if (cmd == 1) CopyText(row);
            if (cmd == 2) CopyText(-1);
            return 0;
        }
    }
    return DefWindowProcW(wnd_, msg, wp, lp);
}
