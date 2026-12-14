#include "config.h"

#include <shlobj.h>

#include <algorithm>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <thread>
#include <vector>

#include "player.h"  // kSpeeds

namespace {

// Clave en config.ini y tecla por defecto de cada acción (mismo orden que enum Action).
struct ActionInfo {
    const wchar_t* iniKey;
    const wchar_t* defaultKey;
};
const ActionInfo kActions[ActCount] = {
    {L"PlayPausa", L"Ctrl+Alt+Space"},
    {L"RetrocederCorto", L"Ctrl+Alt+Left"},
    {L"AdelantarCorto", L"Ctrl+Alt+Right"},
    {L"RetrocederLargo", L"Ctrl+Alt+Shift+Left"},
    {L"AdelantarLargo", L"Ctrl+Alt+Shift+Right"},
    {L"BajarVelocidad", L"Ctrl+Alt+Down"},
    {L"SubirVelocidad", L"Ctrl+Alt+Up"},
    {L"Anterior", L"Ctrl+Alt+PageUp"},
    {L"Siguiente", L"Ctrl+Alt+PageDown"},
};

// Nombres de teclas especiales. Letras, números y F1-F24 se reconocen aparte.
struct KeyName {
    const wchar_t* name;
    UINT vk;
};
const KeyName kKeyNames[] = {
    {L"Space", VK_SPACE}, {L"Left", VK_LEFT},     {L"Right", VK_RIGHT},   {L"Up", VK_UP},
    {L"Down", VK_DOWN},   {L"PageUp", VK_PRIOR},  {L"PageDown", VK_NEXT}, {L"Home", VK_HOME},
    {L"End", VK_END},     {L"Insert", VK_INSERT}, {L"Delete", VK_DELETE},
};

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring s;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) s = p;
    CoTaskMemFree(p);
    return s;
}

std::wstring IniPath() {
    const std::wstring dir = KnownFolder(FOLDERID_RoamingAppData) + L"\\Lil Station";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\config.ini";
}

bool ValidSpeed(double s) {
    for (double k : kSpeeds)
        if (k == s) return true;
    return false;
}

int ReadInt(const std::wstring& path, const wchar_t* sec, const wchar_t* key, int def, int lo, int hi) {
    const int v = int(GetPrivateProfileIntW(sec, key, def, path.c_str()));
    return (v < lo || v > hi) ? def : v;
}

void WriteStr(const std::wstring& path, const wchar_t* sec, const wchar_t* key, const std::wstring& v) {
    WritePrivateProfileStringW(sec, key, v.c_str(), path.c_str());
}

}  // namespace

static std::wstring LocalDir(const wchar_t* sub) {
    const std::wstring dir = KnownFolder(FOLDERID_LocalAppData) + L"\\Lil Station\\" + sub;
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    return dir;
}

std::wstring ToolsDir() { return LocalDir(L"bin"); }
std::wstring ModelsDir() { return LocalDir(L"models"); }

static int DefaultThreads() {
    const int cores = int(std::thread::hardware_concurrency());
    return std::max(1, std::min(2, cores / 2));  // Claude.md: min(2, núcleos/2)
}

std::wstring ReadIni(const std::wstring& path, const wchar_t* section, const wchar_t* key) {
    std::vector<wchar_t> buf(4096);
    GetPrivateProfileStringW(section, key, L"", buf.data(), DWORD(buf.size()), path.c_str());
    return buf.data();
}

void EnsureUnicodeIni(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;  // ya existe (o no se puede crear: lo informará la escritura)
    const BYTE bom[2] = {0xFF, 0xFE};       // UTF-16 LE
    DWORD written = 0;
    WriteFile(h, bom, sizeof(bom), &written, nullptr);
    CloseHandle(h);
}

void LoadConfig(Config& c) {
    const std::wstring ini = IniPath();
    const bool exists = GetFileAttributesW(ini.c_str()) != INVALID_FILE_ATTRIBUTES;

    c.library = ReadIni(ini, L"General", L"Biblioteca");
    if (c.library.empty()) c.library = KnownFolder(FOLDERID_Music) + L"\\Lil Station";
    SHCreateDirectoryExW(nullptr, c.library.c_str(), nullptr);  // crea también las carpetas intermedias

    c.shortJump = ReadInt(ini, L"Reproduccion", L"SaltoCorto", 10, 1, 3600);
    c.longJump = ReadInt(ini, L"Reproduccion", L"SaltoLargo", 60, 1, 3600);
    const double speed = _wtof(ReadIni(ini, L"Reproduccion", L"Velocidad").c_str());
    c.speed = ValidSpeed(speed) ? speed : 1.0;
    c.voiceQuality = _wcsicmp(ReadIni(ini, L"Descarga", L"Calidad").c_str(), L"Normal") != 0;
    c.threads = ReadInt(ini, L"Transcripcion", L"Hilos", DefaultThreads(), 1, 64);
    c.ytdlpChecked = ReadIni(ini, L"Descarga", L"UltimoChequeo");

    for (int a = 0; a < ActCount; ++a) {
        const std::wstring text = ReadIni(ini, L"Teclas", kActions[a].iniKey);
        if (text.empty() || !HotkeyFromText(text, c.keys[a])) HotkeyFromText(kActions[a].defaultKey, c.keys[a]);
    }

    // Apariencia: [Apariencia] Estilo=<key> y Personalizado=1|0, y un bloque [Personalizado.<key>]
    // por cada estilo con colores propios (se comparten copiando el bloque). Un color inválido o
    // ausente toma el de fábrica.
    Appearance& a = c.look;
    const std::wstring style = ReadIni(ini, L"Apariencia", L"Estilo");
    a = Appearance{};
    bool migrated = false;
    for (int s = 0; s < StyleCount; ++s) {
        if (!_wcsicmp(style.c_str(), kStyles[s].key)) a.style = s;
        auto read = [&](const std::wstring& sec) {
            bool any = false;
            for (int k = 0; k < ColCount; ++k) {
                COLORREF v;
                const bool ok = ParseColor(ReadIni(ini, sec.c_str(), kColorKeys[k]).c_str(), v);
                a.colors[s].c[k] = ok ? v : kStyles[s].factory.c[k];
                any = any || ok;
            }
            return any;
        };
        a.has[s] = read(std::wstring(L"Personalizado.") + kStyles[s].key);
        // Versiones anteriores guardaban [Colores.<key>] para todos los estilos y lo editado
        // reemplazaba lo de fábrica. Si difiere de fábrica, pasa a ser la versión personalizada.
        const std::wstring old = std::wstring(L"Colores.") + kStyles[s].key;
        if (!ReadIni(ini, old.c_str(), kColorKeys[0]).empty()) {
            if (!a.has[s] && read(old) && memcmp(&a.colors[s], &kStyles[s].factory, sizeof(Palette)) != 0) {
                a.has[s] = true;
                if (!_wcsicmp(style.c_str(), kStyles[s].key)) a.custom = true;  // era lo que se veía
            }
            WritePrivateProfileStringW(old.c_str(), nullptr, nullptr, ini.c_str());  // borra el bloque viejo
            migrated = true;
        }
    }
    if (ReadIni(ini, L"Apariencia", L"Personalizado") == L"1") a.custom = true;
    if (!a.has[a.style]) a.custom = false;
    if (!exists || migrated) SaveConfig(c);
}

void SaveConfig(const Config& c) {
    const std::wstring ini = IniPath();
    EnsureUnicodeIni(ini);
    WriteStr(ini, L"General", L"Biblioteca", c.library);
    WriteStr(ini, L"Reproduccion", L"SaltoCorto", std::to_wstring(c.shortJump));
    WriteStr(ini, L"Reproduccion", L"SaltoLargo", std::to_wstring(c.longJump));
    wchar_t speed[16];
    swprintf_s(speed, L"%.1f", c.speed);
    WriteStr(ini, L"Reproduccion", L"Velocidad", speed);
    WriteStr(ini, L"Descarga", L"Calidad", c.voiceQuality ? L"Voz" : L"Normal");
    WriteStr(ini, L"Descarga", L"UltimoChequeo", c.ytdlpChecked);
    WriteStr(ini, L"Transcripcion", L"Hilos", std::to_wstring(c.threads));
    for (int a = 0; a < ActCount; ++a) WriteStr(ini, L"Teclas", kActions[a].iniKey, HotkeyToText(c.keys[a]));
    const Appearance& a = c.look;
    WriteStr(ini, L"Apariencia", L"Estilo", kStyles[a.style].key);
    WriteStr(ini, L"Apariencia", L"Personalizado", a.custom && a.has[a.style] ? L"1" : L"0");
    for (int s = 0; s < StyleCount; ++s) {
        const std::wstring sec = std::wstring(L"Personalizado.") + kStyles[s].key;
        if (!a.has[s]) {
            WritePrivateProfileStringW(sec.c_str(), nullptr, nullptr, ini.c_str());  // se borró la versión personalizada
            continue;
        }
        for (int k = 0; k < ColCount; ++k) {
            wchar_t hex[8];
            FormatColor(a.colors[s].c[k], hex);
            WriteStr(ini, sec.c_str(), kColorKeys[k], hex);
        }
    }
}

std::wstring ActionName(Action a, const Config& c) {
    switch (a) {
        case ActPlayPause: return L"Play / Pausa";
        case ActBackShort: return L"Retroceder " + std::to_wstring(c.shortJump) + L" s";
        case ActFwdShort: return L"Adelantar " + std::to_wstring(c.shortJump) + L" s";
        case ActBackLong: return L"Retroceder " + std::to_wstring(c.longJump) + L" s";
        case ActFwdLong: return L"Adelantar " + std::to_wstring(c.longJump) + L" s";
        case ActSpeedDown: return L"Bajar velocidad";
        case ActSpeedUp: return L"Subir velocidad";
        case ActPrev: return L"Anterior";
        case ActNext: return L"Siguiente";
        default: return L"";
    }
}

std::wstring HotkeyToText(const Hotkey& h) {
    if (!h.vk) return L"";
    std::wstring s;
    if (h.mods & MOD_CONTROL) s += L"Ctrl+";
    if (h.mods & MOD_ALT) s += L"Alt+";
    if (h.mods & MOD_SHIFT) s += L"Shift+";
    if (h.mods & MOD_WIN) s += L"Win+";
    for (const auto& k : kKeyNames)
        if (k.vk == h.vk) return s + k.name;
    if ((h.vk >= 'A' && h.vk <= 'Z') || (h.vk >= '0' && h.vk <= '9')) return s + wchar_t(h.vk);
    if (h.vk >= VK_F1 && h.vk <= VK_F24) return s + L"F" + std::to_wstring(h.vk - VK_F1 + 1);
    wchar_t hex[8];
    swprintf_s(hex, L"0x%02X", h.vk);  // cualquier otra tecla, por su código virtual
    return s + hex;
}

bool HotkeyFromText(const std::wstring& text, Hotkey& out) {
    Hotkey h;
    size_t start = 0;
    while (start <= text.size()) {
        size_t plus = text.find(L'+', start);
        if (plus == std::wstring::npos) plus = text.size();
        std::wstring part = text.substr(start, plus - start);
        while (!part.empty() && iswspace(part.front())) part.erase(part.begin());
        while (!part.empty() && iswspace(part.back())) part.pop_back();
        const bool last = plus == text.size();
        const wchar_t* p = part.c_str();

        if (!last) {  // todo lo anterior al último "+" son modificadores
            if (!_wcsicmp(p, L"Ctrl")) h.mods |= MOD_CONTROL;
            else if (!_wcsicmp(p, L"Alt")) h.mods |= MOD_ALT;
            else if (!_wcsicmp(p, L"Shift")) h.mods |= MOD_SHIFT;
            else if (!_wcsicmp(p, L"Win")) h.mods |= MOD_WIN;
            else return false;
        } else {
            for (const auto& k : kKeyNames)
                if (!_wcsicmp(p, k.name)) h.vk = k.vk;
            if (!h.vk && part.size() == 1 && iswalnum(part[0])) h.vk = UINT(towupper(part[0]));
            if (!h.vk && (p[0] == L'F' || p[0] == L'f') && part.size() <= 3) {
                const int n = _wtoi(p + 1);
                if (n >= 1 && n <= 24) h.vk = VK_F1 + n - 1;
            }
            if (!h.vk && !_wcsnicmp(p, L"0x", 2)) h.vk = UINT(wcstoul(p, nullptr, 16) & 0xFF);
        }
        start = plus + 1;
    }
    // F12 está reservada para el depurador (documentación de RegisterHotKey).
    if (!h.vk || h.vk == VK_F12) return false;
    out = h;
    return true;
}
