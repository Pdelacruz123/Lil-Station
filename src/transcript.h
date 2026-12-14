#pragma once
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

#include "scrollbar.h"
#include "theme.h"

struct Cue {
    double start = 0, end = 0;  // segundos
    std::wstring text;
};

// Lee un .srt en UTF-8. En un ".srt.part" se descarta la última entrada si no terminó (sin la
// línea en blanco final): el transcriptor la puede estar escribiendo en ese momento.
std::vector<Cue> LoadSrt(const std::wstring& path);
std::vector<Cue> ParseSrt(const std::string& utf8, bool partial);  // aparte, para probarlo

// La transcripción: una ventana propia que dibuja las líneas como filas (tiempo + texto).
// Es el dibujante "de filas" de la sección 2.2 de dudas-interfaz-respuestas.txt. La misma
// clase va a servir para la vista previa de Opciones > Apariencia (con otra paleta y datos falsos).
//
// - La línea que suena se pinta con el color Resaltado; las ya dichas, con Apagado.
// - Clic en una línea: onSeek(inicio). Por eso no hay selección de filas.
// - Mover la lista (ruedita o barra) pausa el seguimiento del audio y avisa con onUnfollow; a los
//   10 s sin moverla vuelve solo y avisa con onRefollow. SetFollow(false) lo apaga sin volver.
class TranscriptView {
public:
    bool Create(HWND parent, int id);
    HWND Hwnd() const { return wnd_; }

    // timeFont: la de la columna de tiempos; font/bold: la del estilo (normal y negrita).
    void SetTheme(const Theme& t, HFONT font, HFONT timeFont, HFONT timeBold, int dpi);
    void SetCues(std::vector<Cue> cues, bool keepScroll);
    void SetEmptyText(const std::wstring& text);
    void SetTime(double seconds);
    void SetFollow(bool follow);  // true: vuelve a la línea actual

    const Cue* Current() const { return cur_ >= 0 ? &cues_[size_t(cur_)] : nullptr; }
    const std::vector<Cue>& Cues() const { return cues_; }

    std::function<void(double)> onSeek;
    std::function<void()> onUnfollow;
    std::function<void()> onRefollow;

private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT, WPARAM, LPARAM);
    int S(int v) const { return MulDiv(v, dpi_, 96); }
    void Measure();             // alto de cada fila para el ancho actual
    void ScrollTo(int y, bool byUser);
    void UpdateScrollBar();
    void ShowCurrent(bool force);
    int RowAt(int y) const;     // fila bajo la coordenada y del cliente, o -1
    void InvalidateRow(int i);
    void Paint(HDC dc, const RECT& rc);
    void CopyText(int row);     // row < 0: todo

    HWND wnd_ = nullptr;
    Theme th_{};
    HFONT font_ = nullptr, timeFont_ = nullptr, timeBold_ = nullptr;
    int dpi_ = 96;
    std::vector<Cue> cues_;
    std::vector<int> tops_;     // tops_[i] = y de la fila i dentro del contenido; tops_[n] = alto total
    std::wstring empty_;
    int width_ = -1, height_ = 0, scroll_ = 0, cur_ = -1, hover_ = -1, wheel_ = 0;
    bool follow_ = true, tracking_ = false;
    bool paused_ = false;  // el seguimiento se pausó por mover la lista (vuelve solo)
    ScrollBar sb_;
};
