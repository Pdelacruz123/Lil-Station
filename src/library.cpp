#include "library.h"

#include <windows.h>

#include <algorithm>
#include <cwchar>

#include "config.h"  // ReadIni, EnsureUnicodeIni

namespace {

const wchar_t* const kAudioExts[] = {L".m4a", L".mp4", L".mp3", L".wav"};

// Ruta sin la extensión: "C:\...\Titulo [id].m4a" -> "C:\...\Titulo [id]".
std::wstring Stem(const std::wstring& path) {
    const size_t dot = path.find_last_of(L'.');
    const size_t slash = path.find_last_of(L"\\/");
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return path;
    return path.substr(0, dot);
}

std::wstring FichaPath(const std::wstring& audioPath) { return Stem(audioPath) + L".ini"; }

}  // namespace

bool IsSupportedAudio(const std::wstring& path) {
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    for (const wchar_t* ext : kAudioExts)
        if (!_wcsicmp(path.c_str() + dot, ext)) return true;
    return false;
}

std::vector<LibraryItem> ScanLibrary(const std::wstring& folder) {
    std::vector<LibraryItem> items;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr,
                                FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return items;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const std::wstring path = folder + L"\\" + fd.cFileName;
        if (!IsSupportedAudio(path)) continue;
        LibraryItem it;
        it.path = path;
        const std::wstring name = fd.cFileName;
        it.title = Stem(name);
        const std::wstring ficha = FichaPath(path);
        it.duration = _wtof(ReadIni(ficha, L"Ficha", L"Duracion").c_str());
        it.lang = ReadIni(ficha, L"Ficha", L"Idioma");
        it.state = ReadIni(ficha, L"Ficha", L"Estado");
        it.url = ReadIni(ficha, L"Ficha", L"Url");
        items.push_back(std::move(it));
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    // Orden "natural" como el Explorador: sin distinguir mayúsculas y "Clase 2" antes que "Clase 10".
    std::sort(items.begin(), items.end(), [](const LibraryItem& a, const LibraryItem& b) {
        return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS, a.title.c_str(), -1,
                               b.title.c_str(), -1, nullptr, nullptr, 0) == CSTR_LESS_THAN;
    });
    return items;
}

void SaveFicha(const std::wstring& audioPath, const wchar_t* key, const std::wstring& value) {
    const std::wstring ficha = FichaPath(audioPath);
    EnsureUnicodeIni(ficha);
    WritePrivateProfileStringW(L"Ficha", key, value.c_str(), ficha.c_str());
}

void SaveDuration(const std::wstring& audioPath, double seconds) {
    wchar_t v[32];
    swprintf_s(v, L"%.2f", seconds);
    SaveFicha(audioPath, L"Duracion", v);
}

std::vector<std::wstring> ItemFiles(const std::wstring& audioPath) {
    const std::wstring stem = Stem(audioPath);
    const std::wstring candidates[] = {
        audioPath,         stem + L".ini",        stem + L".es.srt",
        stem + L".en.srt", stem + L".es.srt.part", stem + L".en.srt.part",
        stem + L".jpg",    stem + L".webp",       stem + L".png",
    };
    std::vector<std::wstring> files;
    for (const auto& f : candidates)
        if (GetFileAttributesW(f.c_str()) != INVALID_FILE_ATTRIBUTES) files.push_back(f);
    return files;
}

std::wstring SubtitlePath(const std::wstring& audioPath, const std::wstring& lang) {
    const std::wstring stem = Stem(audioPath);
    // "es-419" o "en-US" (metadatos de yt-dlp) -> "es" / "en".
    const std::wstring code = lang.size() >= 2 ? lang.substr(0, 2) : L"";
    std::wstring langs[2] = {L"es", L"en"};
    if (!_wcsicmp(code.c_str(), L"en")) std::swap(langs[0], langs[1]);
    for (const std::wstring& l : langs)
        for (const wchar_t* ext : {L".srt", L".srt.part"}) {
            const std::wstring p = stem + L"." + l + ext;
            if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) return p;
        }
    return L"";
}

std::wstring ThumbnailPath(const std::wstring& audioPath) {
    const std::wstring stem = Stem(audioPath);
    for (const wchar_t* ext : {L".jpg", L".webp", L".png"})
        if (GetFileAttributesW((stem + ext).c_str()) != INVALID_FILE_ATTRIBUTES) return stem + ext;
    return L"";
}

std::wstring FormatTime(double seconds) {
    if (!(seconds > 0)) seconds = 0;  // también descarta NaN
    const long long t = (long long)seconds;
    wchar_t buf[32];
    if (t >= 3600)
        swprintf_s(buf, L"%lld:%02lld:%02lld", t / 3600, (t / 60) % 60, t % 60);
    else
        swprintf_s(buf, L"%lld:%02lld", t / 60, t % 60);
    return buf;
}
