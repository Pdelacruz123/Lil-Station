#pragma once
#include <windows.h>

#include <string>

#include "theme.h"

// Acciones de reproducción: se disparan con teclas globales y desde el menú Reproducción.
// Para agregar una: sumarla acá (antes de ActCount) y en kActions de config.cpp.
enum Action {
    ActPlayPause,
    ActBackShort,
    ActFwdShort,
    ActBackLong,
    ActFwdLong,
    ActSpeedDown,
    ActSpeedUp,
    ActPrev,
    ActNext,
    ActCount
};

struct Hotkey {
    UINT mods = 0;  // MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN
    UINT vk = 0;    // 0 = sin tecla asignada
};

struct Config {
    std::wstring library;  // carpeta de la biblioteca
    int shortJump = 10;    // segundos del salto corto
    int longJump = 60;     // segundos del salto largo
    double speed = 1.0;
    bool voiceQuality = true;  // descarga: Voz (~22 MB/h) o Normal (~58 MB/h)
    int threads = 1;           // hilos de la transcripción
    std::wstring ytdlpChecked; // "AAAA-MM-DD" del último chequeo de versión de yt-dlp (uno por día)
    Hotkey keys[ActCount];
    Appearance look;  // estilo y colores personalizados
};

// Lee %APPDATA%\Lil Station\config.ini. Lo que falte o sea inválido toma el valor por defecto.
// Si el archivo no existe lo crea, así el usuario puede ver y editar los valores.
void LoadConfig(Config& c);
void SaveConfig(const Config& c);

// Carpeta de yt-dlp.exe y deno.exe: %LOCALAPPDATA%\Lil Station\bin (la crea si falta).
// Fuera de la carpeta del .exe, que puede ser de solo lectura o estar en Descargas.
std::wstring ToolsDir();
// Carpeta de los modelos de transcripción: %LOCALAPPDATA%\Lil Station\models (la crea si falta).
std::wstring ModelsDir();

// Nombre visible de la acción ("Retroceder 10 s"), para menús y mensajes.
std::wstring ActionName(Action a, const Config& c);

// Teclas en texto legible, el mismo formato que en config.ini: "Ctrl+Alt+Shift+Left".
std::wstring HotkeyToText(const Hotkey& h);
bool HotkeyFromText(const std::wstring& text, Hotkey& h);

// WritePrivateProfileStringW solo escribe Unicode si el archivo ya existe en Unicode; si no,
// usa ANSI y se pierden caracteres como la "ú" de "Música". Esto crea el .ini vacío en
// UTF-16 (con BOM) si todavía no existe. Llamar antes de la primera escritura.
void EnsureUnicodeIni(const std::wstring& path);

// Lectura de un valor de un .ini (cadena vacía si no está).
std::wstring ReadIni(const std::wstring& path, const wchar_t* section, const wchar_t* key);
