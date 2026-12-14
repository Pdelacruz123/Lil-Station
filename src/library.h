#pragma once
#include <string>
#include <vector>

// Un elemento de la biblioteca: el archivo de audio y lo que se sabe de él por su ficha .ini.
// Cada elemento son archivos con el mismo nombre base en la carpeta de la biblioteca:
//   "Titulo [id].m4a"       el audio
//   "Titulo [id].ini"       la ficha (duración, idioma, estado...)
//   "Titulo [id].es.srt"    subtítulos (hito 3 en adelante)
//   "Titulo [id].jpg"       miniatura (yt-dlp: .jpg o .webp; puede faltar)
struct LibraryItem {
    std::wstring path;   // ruta completa del audio
    std::wstring title;  // nombre del archivo sin extensión
    double duration = 0; // segundos; 0 = todavía no se conoce
    std::wstring lang;   // idioma original, si se conoce
    std::wstring state;  // estado guardado en la ficha
    std::wstring url;    // de dónde se bajó; vacío = archivo local
};

bool IsSupportedAudio(const std::wstring& path);

// Lista los audios de la carpeta (sin subcarpetas), ordenados por título.
std::vector<LibraryItem> ScanLibrary(const std::wstring& folder);

// Escribe un valor en la sección [Ficha] del .ini del elemento (lo crea en Unicode si falta).
void SaveFicha(const std::wstring& audioPath, const wchar_t* key, const std::wstring& value);

// Guarda la duración en la ficha, para mostrarla sin abrir el audio la próxima vez.
void SaveDuration(const std::wstring& audioPath, double seconds);

// Archivos de un elemento que existen en disco (audio, ficha, subtítulos y miniatura), para borrarlos juntos.
// Lista explícita: nunca se borra algo que no sea de este elemento.
std::vector<std::wstring> ItemFiles(const std::wstring& audioPath);

// Subtítulos del idioma original: "<stem>.<lang>.srt" o, si todavía se está transcribiendo, su
// ".srt.part". Con el idioma desconocido prueba "es" y después "en". Vacío si no hay ninguno.
std::wstring SubtitlePath(const std::wstring& audioPath, const std::wstring& lang);

// Miniatura del elemento ("<stem>.jpg", ".webp" o ".png"). Vacío si no hay.
std::wstring ThumbnailPath(const std::wstring& audioPath);

// "m:ss" o "h:mm:ss".
std::wstring FormatTime(double seconds);
