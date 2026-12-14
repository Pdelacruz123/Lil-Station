#pragma once
#include <windows.h>

#include <string>
#include <utility>
#include <vector>

#include "theme.h"

// Ventana "Acerca de": qué es Lil Station, invitación a colaborar, teclas globales y créditos.
// Dibujada con los colores del estilo. keys: pares (acción, tecla) de las teclas globales.
void ShowAbout(HWND owner, const Theme& t, int dpi, const std::vector<std::pair<std::wstring, std::wstring>>& keys);
