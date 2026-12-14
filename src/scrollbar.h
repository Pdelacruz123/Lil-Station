#pragma once
#include <windows.h>

#include "theme.h"

// Barra de desplazamiento vertical dibujada con los colores del estilo: la de Windows queda
// clara aunque el estilo sea oscuro. La usan TranscriptView y LibraryView: cada una le pasa
// sus medidas, la pinta al final de su WM_PAINT y le reenvía el mouse.
// Clic en la pista: el pulgar salta ahí y se sigue arrastrando.
class ScrollBar {
public:
    // area: franja de la barra (coordenadas del cliente). total: alto del contenido;
    // page: alto visible; pos: desplazamiento actual.
    void Set(const RECT& area, int total, int page, int pos);
    bool Visible() const { return page_ > 0 && total_ > page_; }
    bool Contains(POINT p) const { return Visible() && PtInRect(&area_, p); }
    const RECT& Area() const { return area_; }
    void Paint(HDC dc, const Theme& t) const;

    // Devuelven true si el mouse es de la barra; pos queda con el desplazamiento nuevo.
    bool OnDown(HWND w, POINT p, int& pos);  // toma la captura del mouse
    bool OnMove(POINT p, int& pos);          // solo mientras se arrastra
    bool OnUp();                             // suelta la captura
    void Cancel() { drag_ = -1; }            // WM_CAPTURECHANGED
    bool SetHot(bool hot);                   // true si cambió (hay que repintar)

private:
    RECT Thumb() const;
    int PosFromThumbTop(int top) const;

    RECT area_{};
    int total_ = 0, page_ = 0, pos_ = 0;
    int drag_ = -1;  // distancia del clic al borde de arriba del pulgar; -1 = no se arrastra
    bool hot_ = false;
};
