#pragma once
#include <windows.h>

#include <string>
#include <vector>

#include "theme.h"

// Menú emergente dibujado con los colores del estilo. El menú de Windows sale siempre claro,
// con su propio borde, aunque el estilo sea oscuro (dudas-interfaz-respuestas.txt).
struct PopupItem {
    int id = 0;            // texto vacío: separador
    std::wstring text;
    bool checked = false;  // punto a la izquierda: la opción elegida
    bool disabled = false;
    bool header = false;   // título de una sección: no se elige
};

// Muestra el menú debajo de anchor (coordenadas de pantalla) o, con up, encima; si no entra
// en el monitor, del otro lado. Después espera la elección.
// rightAlign: el borde derecho del menú coincide con el de anchor.
// Devuelve el id elegido, o 0 si se cerró sin elegir (Esc, clic afuera, cambio de ventana).
int ShowPopup(HWND owner, const RECT& anchor, const std::vector<PopupItem>& items, const Theme& t, int dpi,
              bool rightAlign = false, bool up = false);
