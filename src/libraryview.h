#pragma once
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

#include "scrollbar.h"
#include "theme.h"

struct LibraryRow {
    std::wstring title, duration, lang, state;
    bool playing = false;  // marca de acento a la izquierda
    bool pending = false;  // se está bajando: en Apagado y no se puede elegir
};

// La lista de la Biblioteca, dibujada con los colores del estilo (el ListView de Windows deja
// la cabecera y el marco claros). Filas de una línea: Título, Duración, Idioma y Estado.
class LibraryView {
public:
    bool Create(HWND parent, int id);
    HWND Hwnd() const { return wnd_; }

    void SetTheme(const Theme& t, HFONT font, HFONT meta, int dpi);
    void SetRows(std::vector<LibraryRow> rows);  // conserva el índice elegido si sigue en rango
    int Selected() const { return sel_; }
    void Select(int i);  // -1 = ninguna; no avisa por onSelect

    std::function<void(int)> onSelect;          // el usuario eligió otra fila
    std::function<void(int)> onActivate;        // doble clic
    std::function<void(int)> onDelete;          // tecla Supr
    std::function<void(int, POINT)> onContext;  // clic derecho o tecla de menú (punto en pantalla)

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT, WPARAM, LPARAM);
    int S(int v) const { return MulDiv(v, dpi_, 96); }
    int RowH() const { return S(30); }
    int HeadH() const { return S(26); }
    int RowAt(int y) const;  // fila bajo la coordenada y del cliente, o -1
    void ScrollTo(int y);
    void EnsureVisible(int i);
    void UpdateScrollBar();
    void UserSelect(int i);
    void Paint(HDC dc, const RECT& rc);

    HWND wnd_ = nullptr;
    Theme th_{};
    HFONT font_ = nullptr, meta_ = nullptr;
    int dpi_ = 96;
    std::vector<LibraryRow> rows_;
    int height_ = 0, scroll_ = 0, sel_ = -1, hover_ = -1, wheel_ = 0;
    bool tracking_ = false;
    ScrollBar sb_;
};
