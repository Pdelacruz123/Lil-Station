#pragma once
#include <functional>
#include <string>
#include <vector>

// Corre un programa externo sin ventana y con prioridad baja, dentro de un "job object": al
// cancelar, o si Lil Station se cierra de golpe, Windows termina también sus procesos hijos.
// onLine recibe cada línea de stdout y stderr (UTF-8); onTick se llama ~5 veces por segundo.
// Devuelve el código de salida, o -1 si no arrancó o se canceló.
int RunProcess(const std::wstring& exe, const std::vector<std::wstring>& args,
               const std::function<void(const std::string&)>& onLine, const std::function<bool()>& cancelled,
               const std::function<void()>& onTick);

// Arma un argumento de línea de comandos según las reglas de Windows (comillas y barras
// invertidas), para que el programa reciba exactamente el texto original.
std::wstring QuoteArg(const std::wstring& arg);

bool FileExists(const std::wstring& path);
unsigned long long FileSize(const std::wstring& path);
std::wstring FromUtf8(const std::string& s);
std::string ToUtf8(const std::wstring& s);
std::wstring ExeDir();  // carpeta de LilStation.exe
