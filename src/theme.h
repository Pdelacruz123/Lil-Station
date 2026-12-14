#pragma once
#include <windows.h>

// Apariencia (dudas-interfaz-respuestas.txt, sección 2): ESTILO (la forma: fuente, adornos) y
// COLORES (5 editables) son ejes independientes. El resto de los colores (bordes, hover, pista
// de la barra...) se calcula mezclando esos 5, igual que el color-mix de la galería HTML.
enum Style { StyleLectura, StyleEditor, StyleBrut, StyleClassic, StyleFui, StyleSpace, StyleCount };

// shortcut: el predeterminado decidido es Lectura, pero su dibujante (texto corrido) todavía no
// existe; mientras tanto se usa Alto contraste. Cambiar a StyleLectura cuando esté.
constexpr int kDefaultStyle = StyleBrut;

enum ColorSlot { ColBg, ColText, ColAccent, ColHl, ColMute, ColCount };

struct Palette {
    COLORREF c[ColCount];
};

struct StyleDef {
    const wchar_t* key;       // nombre en config.ini: [Apariencia] Estilo=<key>, [Colores.<key>]
    const wchar_t* name;      // nombre visible
    Palette factory;          // colores de fábrica (tabla STY de lil-station-galeria-final.html)
    int onHl;                 // color del texto sobre Resaltado: ColText, ColBg o -1 = blanco
    const wchar_t* font;      // fuente de la transcripción...
    const wchar_t* fontAlt;   // ...y la de respaldo si la primera no está instalada
    int fontPx;               // tamaño de la transcripción en píxeles a 96 DPI
    int timeCol;              // ancho de la columna de tiempos a 96 DPI
    bool rowLines;            // filas separadas por líneas (Alto contraste)
};

extern const StyleDef kStyles[StyleCount];
extern const wchar_t* const kColorKeys[ColCount];  // claves en config.ini: Fondo, Texto...

// Estilo elegido y colores personalizados. Los colores de fábrica de un estilo nunca cambian:
// al editar uno se crea la versión personalizada de ese estilo (una por estilo), que se elige
// aparte ("Lectura · personalizado") y se puede borrar.
struct Appearance {
    int style = kDefaultStyle;
    bool custom = false;         // se usa la versión personalizada de style
    bool has[StyleCount] = {};   // el estilo tiene versión personalizada
    Palette colors[StyleCount];  // las versiones personalizadas (valen si has[s])
    const Palette& Current() const { return custom && has[style] ? colors[style] : kStyles[style].factory; }
};

// Colores listos para dibujar. Sin transparencias: los derivados ya vienen mezclados sobre el fondo.
struct Theme {
    const StyleDef* style;
    COLORREF bg, text, accent, hl, mute;
    COLORREF border, hover, track, onHl, onAccent;
};

Theme MakeTheme(int style, const Palette& p);

// a * pct% + b * (100 - pct)%, por canal.
COLORREF Mix(COLORREF a, COLORREF b, int pct);
bool IsDark(COLORREF c);

// "#rrggbb" <-> COLORREF.
bool ParseColor(const wchar_t* s, COLORREF& out);
void FormatColor(COLORREF c, wchar_t (&buf)[8]);

// true si la fuente está instalada (CreateFont nunca falla: sustituye en silencio).
bool FontExists(const wchar_t* face);
