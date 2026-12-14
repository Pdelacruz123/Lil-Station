#pragma once
#include <windows.h>

#include <functional>

#include "theme.h"  // Appearance

// Ventana "Apariencia" (dudas-interfaz-respuestas.txt, sección 11): el estilo arriba, los 5
// colores a la izquierda y una vista previa en vivo a la derecha. Nada cambia en la ventana
// principal hasta Aceptar o Aplicar, que llaman a apply; Cancelar deshace también lo aplicado
// mientras estuvo abierta. Es modal: vuelve al cerrarse.
// current: lo que está aplicado ahora (también da los colores de esta ventana).
void ShowAppearance(HWND owner, const Appearance& current, int dpi, const std::function<void(const Appearance&)>& apply);

// Contraste WCAG entre dos colores: de 1 (iguales) a 21 (negro sobre blanco).
double ContrastRatio(COLORREF a, COLORREF b);
