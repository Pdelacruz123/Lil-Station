#include "scrollbar.h"

#include <algorithm>

void ScrollBar::Set(const RECT& area, int total, int page, int pos) {
    area_ = area;
    total_ = total;
    page_ = page;
    pos_ = pos;
}

RECT ScrollBar::Thumb() const {
    const int track = area_.bottom - area_.top;
    const int minH = std::min(track, int(area_.right - area_.left) * 3);
    const int h = std::max(minH, int(1LL * track * page_ / std::max(1, total_)));
    const int range = total_ - page_;
    const int top = area_.top + (range > 0 ? int(1LL * (track - h) * pos_ / range) : 0);
    return {area_.left, top, area_.right, top + h};
}

int ScrollBar::PosFromThumbTop(int top) const {
    const RECT t = Thumb();
    const int free = (area_.bottom - area_.top) - (t.bottom - t.top), range = std::max(0, total_ - page_);
    if (free <= 0) return 0;
    return std::clamp(int(1LL * (top - area_.top) * range / free), 0, range);
}

void ScrollBar::Paint(HDC dc, const Theme& t) const {
    if (!Visible()) return;
    RECT r = Thumb();
    // Fina y discreta; más ancha y marcada con el mouse encima o al arrastrar.
    const bool active = hot_ || drag_ >= 0;
    const int w = area_.right - area_.left, inset = active ? w / 5 : w * 3 / 10;
    r.left += inset;
    r.right -= inset;
    r.top += inset;
    r.bottom -= inset;
    const COLORREF c = active ? t.mute : t.track;
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(DC_BRUSH)), oldPen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, c);
    SetDCPenColor(dc, c);
    const int round = r.right - r.left;
    RoundRect(dc, r.left, r.top, r.right, r.bottom, round, round);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
}

bool ScrollBar::OnDown(HWND w, POINT p, int& pos) {
    if (!Contains(p)) return false;
    RECT t = Thumb();
    if (p.y < t.top || p.y >= t.bottom) {  // en la pista: el pulgar queda centrado en el clic
        pos_ = PosFromThumbTop(p.y - (t.bottom - t.top) / 2);
        t = Thumb();
    }
    drag_ = p.y - t.top;
    SetCapture(w);
    pos = pos_;
    return true;
}

bool ScrollBar::OnMove(POINT p, int& pos) {
    if (drag_ < 0) return false;
    pos_ = PosFromThumbTop(p.y - drag_);
    pos = pos_;
    return true;
}

bool ScrollBar::OnUp() {
    if (drag_ < 0) return false;
    drag_ = -1;  // antes de soltar: ReleaseCapture manda WM_CAPTURECHANGED
    ReleaseCapture();
    return true;
}

bool ScrollBar::SetHot(bool hot) {
    if (hot == hot_) return false;
    hot_ = hot;
    return true;
}
