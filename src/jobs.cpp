#include "jobs.h"

#include <bcrypt.h>

#include <algorithm>
#include <cstdlib>

#include "config.h"  // ToolsDir, ModelsDir
#include "process.h"

namespace {

// Releases oficiales. "latest/download" redirige al último tag (verificado).
const wchar_t kYtDlpBase[] = L"https://github.com/yt-dlp/yt-dlp/releases/latest/download/";
const wchar_t kDenoBase[] = L"https://github.com/denoland/deno/releases/latest/download/";
const wchar_t kDenoZip[] = L"deno-x86_64-pc-windows-msvc.zip";

// Modelo de Parakeet desde una revisión fija del repo, con su SHA-256 (Claude.md, "Entorno del
// usuario"). Para cambiar de modelo: actualizar las cuatro constantes juntas.
const wchar_t kModelFile[] = L"ggml-parakeet-tdt-0.6b-v3-q8_0.bin";
const wchar_t kModelUrl[] =
    L"https://huggingface.co/ggml-org/parakeet-GGUF/resolve/35156454d1a39de06863303dd209fd2bed6ee079/"
    L"ggml-parakeet-tdt-0.6b-v3-q8_0.bin";
const char kModelSha256[] = "4d64e9e96c2792186d072fde0034df0ad670cf680a2f53069052ead827fd600e";
const unsigned long long kModelBytes = 668757119;

const wchar_t kTranscriberExe[] = L"lilstation-parakeet.exe";

// Formatos de descarga (Claude.md, "Flujo"). Voz suele ser AAC de 48 kbps.
// Nunca "worstaudio": invierte todo el orden de yt-dlp, también el idioma, y elige un doblaje
// sintético en otro idioma (pasó con una clase en inglés). "-S lang" pone primero la pista
// original; "+abr" elige después la de menos kbps (comprobado con -F y --simulate).
const wchar_t kFormat[] = L"bestaudio[ext=m4a]";
const wchar_t kSortVoice[] = L"lang,+abr";
const wchar_t kSortNormal[] = L"lang";

// Líneas que yt-dlp imprime para nosotros (con prefijo, para no confundirlas con otros mensajes).
// Progreso: bajados, total, total estimado, índice en la playlist, cantidad (o "NA") y, al
// final porque puede tener espacios, el título.
const wchar_t kProgressTemplate[] =
    L"download:LSPROG %(progress.downloaded_bytes)s %(progress.total_bytes)s "
    L"%(progress.total_bytes_estimate)s %(info.playlist_index)s %(info.n_entries)s %(info.title)s";
// Al terminar cada audio. Separado por "|", que Windows no permite en nombres de archivo.
const wchar_t kFinishedTemplate[] = L"after_move:LSFILE %(filepath)s|%(webpage_url)s|%(duration)s|%(language)s";

std::wstring SystemTool(const wchar_t* name) {
    wchar_t dir[MAX_PATH];
    const UINT n = GetSystemDirectoryW(dir, MAX_PATH);
    return n && n < MAX_PATH ? std::wstring(dir) + L"\\" + name : std::wstring();
}

std::wstring Mb(unsigned long long bytes) {
    wchar_t b[32];
    swprintf_s(b, L"%.1f MB", bytes / (1024.0 * 1024.0));
    return b;
}

// "45 % · 12.0 de 27.0 MB"
std::wstring PercentOf(double got, double total) {
    wchar_t b[64];
    swprintf_s(b, L"%d %% · %.1f de %.1f MB", int(got * 100 / total), got / (1024.0 * 1024.0), total / (1024.0 * 1024.0));
    return b;
}

FILETIME WriteTime(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a);
    return a.ftLastWriteTime;
}

bool SameTarget(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

std::wstring FileTitle(const std::wstring& path) {
    std::wstring name = path.substr(path.find_last_of(L"\\/") + 1);
    return name.substr(0, name.find_last_of(L'.'));
}

// Deno que el usuario ya tenga en el PATH: yt-dlp también lo busca ahí.
bool DenoInPath() {
    const DWORD n = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    if (!n) return false;
    std::wstring path(n, L'\0');
    GetEnvironmentVariableW(L"PATH", path.data(), n);
    wchar_t found[MAX_PATH];
    return SearchPathW(path.c_str(), L"deno.exe", nullptr, MAX_PATH, found, nullptr) != 0;
}

// SHA-256 de un archivo, en hex minúscula (vacío si falla). BCrypt viene con Windows.
std::string Sha256(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    std::string hex;
    if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) &&
        BCRYPT_SUCCESS(BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0))) {
        std::vector<UCHAR> buf(1 << 16);
        DWORD got = 0;
        bool ok = true;
        while (ok && ReadFile(f, buf.data(), DWORD(buf.size()), &got, nullptr) && got)
            ok = BCRYPT_SUCCESS(BCryptHashData(h, buf.data(), got, 0));
        UCHAR digest[32];
        if (ok && BCRYPT_SUCCESS(BCryptFinishHash(h, digest, sizeof(digest), 0))) {
            static const char kHex[] = "0123456789abcdef";
            for (UCHAR b : digest) {
                hex += kHex[b >> 4];
                hex += kHex[b & 15];
            }
        }
    }
    if (h) BCryptDestroyHash(h);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(f);
    return hex;
}

// Hash esperado según el archivo de sumas publicado en el release. Se buscan 64 caracteres hex
// por línea, sin depender del formato exacto: yt-dlp usa "hash  nombre" con una línea por
// archivo; Deno usa la salida de Get-FileHash de PowerShell (un solo hash, en mayúsculas).
std::string ExpectedHash(const std::wstring& sumsFile, const std::string& name) {
    std::string text;
    HANDLE f = CreateFileW(sumsFile.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return {};
    char buf[4096];
    DWORD got = 0;
    while (text.size() < 65536 && ReadFile(f, buf, sizeof(buf), &got, nullptr) && got) text.append(buf, got);
    CloseHandle(f);

    std::string only;  // si el archivo trae un solo hash, es ese
    int count = 0;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(start, end - start);
        start = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        for (size_t i = 0; i + 64 <= line.size(); ++i) {
            size_t n = 0;
            while (i + n < line.size() && isxdigit((unsigned char)line[i + n])) ++n;
            if (n == 64 && (i == 0 || !isxdigit((unsigned char)line[i - 1]))) {
                std::string hash = line.substr(i, 64);
                for (char& c : hash) c = char(tolower((unsigned char)c));
                const std::string tail = " " + name;
                if (line.size() >= tail.size() && line.compare(line.size() - tail.size(), tail.size(), tail) == 0)
                    return hash;
                only = hash;
                ++count;
                break;
            }
            i += n;
        }
    }
    return count == 1 ? only : std::string();
}

double ParseNumber(const std::string& s) { return s == "NA" ? 0 : atof(s.c_str()); }

}  // namespace

bool Jobs::ToolsReady() {
    const std::wstring dir = ToolsDir();
    return FileExists(dir + L"\\yt-dlp.exe") && (FileExists(dir + L"\\deno.exe") || DenoInPath());
}

bool Jobs::IsValidUrl(const std::wstring& url) {
    if (url.size() > 2048) return false;
    if (_wcsnicmp(url.c_str(), L"https://", 8) != 0 && _wcsnicmp(url.c_str(), L"http://", 7) != 0) return false;
    for (wchar_t c : url)
        if (c <= L' ' || c == L'"' || c == 0x7F) return false;
    return true;
}

std::wstring Jobs::ModelPath() {
    const std::wstring dir = ModelsDir();
    if (FileExists(dir + L"\\" + kModelFile)) return dir + L"\\" + kModelFile;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*.bin").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return {};
    FindClose(h);
    return dir + L"\\" + fd.cFileName;
}

bool Jobs::CpuCanTranscribe() { return IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE) != 0; }

bool Jobs::Start(HWND notifyWnd, UINT notifyMsg) {
    if (thread_.joinable()) return true;
    wnd_ = notifyWnd;
    msg_ = notifyMsg;
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!wake_) return false;
    thread_ = std::thread(&Jobs::ThreadMain, this);
    return true;
}

bool Jobs::Shutdown() {
    if (!thread_.joinable()) return true;
    quit_ = true;
    SetEvent(wake_);
    // RunProcess revisa la cancelación cada 200 ms, así que el hilo termina enseguida.
    if (WaitForSingleObject(thread_.native_handle(), 5000) != WAIT_OBJECT_0) {
        thread_.detach();
        return false;
    }
    thread_.join();
    CloseHandle(wake_);
    wake_ = nullptr;
    return true;
}

void Jobs::Push(Job j) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        j.gen = gen_.load();
        queue_.push_back(std::move(j));
    }
    busy_ = true;
    SetEvent(wake_);
}

void Jobs::InstallTools() { Push({JobType::InstallTools}); }
void Jobs::InstallModel() { Push({JobType::InstallModel}); }
void Jobs::UpdateYtDlp() { Push({JobType::Update}); }
void Jobs::Add(const std::wstring& url, const std::wstring& folder, bool voiceQuality) {
    Push({JobType::Download, url, folder, L"", voiceQuality});
}
void Jobs::Transcribe(const std::wstring& audio, const std::wstring& langHint, int threads) {
    Push({JobType::Transcribe, audio, L"", langHint, true, threads});
}

void Jobs::Cancel() {
    std::lock_guard<std::mutex> lk(mtx_);
    queue_.clear();
    ++gen_;
}

std::wstring Jobs::CurrentItem() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return current_;
}

bool Jobs::Queued(const std::wstring& target) const {
    std::lock_guard<std::mutex> lk(mtx_);
    for (const Job& j : queue_)
        if (SameTarget(j.target, target)) return true;
    return false;
}

JobProgress Jobs::Progress() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return progress_;
}

std::wstring Jobs::Message() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return message_;
}

std::vector<JobResult> Jobs::TakeFinished() {
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<JobResult> out;
    out.swap(finished_);
    return out;
}

void Jobs::SetStatus(const std::wstring& text, double fraction, bool searching) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!searching) progress_.since = 0;
        else if (!progress_.since) progress_.since = GetTickCount64();
        if (progress_.text == text && progress_.fraction == fraction) return;
        progress_.text = text;
        progress_.fraction = fraction;
    }
    Notify(JobStatus);
}

void Jobs::SetTitle(const std::wstring& title, bool link) {
    std::lock_guard<std::mutex> lk(mtx_);
    progress_.title = title;
    progress_.link = link;
}

void Jobs::Report(const std::wstring& s) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        message_ = s;
    }
    Notify(JobMessage);
}

void Jobs::ThreadMain() {
    for (;;) {
        WaitForSingleObject(wake_, INFINITE);
        {
            std::lock_guard<std::mutex> lk(mtx_);
            message_.clear();  // empieza una tanda nueva
        }
        for (;;) {
            Job job;
            {
                std::lock_guard<std::mutex> lk(mtx_);
                if (quit_ || queue_.empty()) break;
                job = queue_.front();
                queue_.pop_front();
                progress_ = {};
            }
            busy_ = true;
            bool ok = false;
            switch (job.type) {
                case JobType::InstallTools: ok = RunInstallTools(job); break;
                case JobType::InstallModel: ok = RunInstallModel(job); break;
                case JobType::Download: ok = RunDownload(job); break;
                case JobType::Update:  // si falla (p. ej. GitHub bloqueado), la descarga se intenta igual
                    RunUpdate(job);
                    ok = !Cancelled(job);
                    break;
                case JobType::Transcribe: ok = RunTranscribe(job); break;
            }
            // Un paso que falla deja sin sentido lo que sigue (p. ej. bajar sin yt-dlp).
            if (!ok) {
                std::lock_guard<std::mutex> lk(mtx_);
                queue_.clear();
            }
        }
        if (quit_) return;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            progress_ = {};
            busy_ = queue_.size() > 0;  // Push() pudo agregar algo justo ahora: el evento ya está señalado
        }
        if (!busy_) Notify(JobIdle);
    }
}

// curl solo por HTTPS, también en las redirecciones; -f: un error HTTP no se guarda como archivo.
bool Jobs::Fetch(const Job& j, const std::wstring& url, const std::wstring& dest, const std::wstring& label,
                 unsigned long long total) {
    const std::wstring curl = SystemTool(L"curl.exe");
    if (!FileExists(curl)) return false;
    DeleteFileW(dest.c_str());
    unsigned long long shown = ~0ull;
    const int code = RunProcess(
        curl, {L"-fsSL", L"--proto", L"=https", L"--proto-redir", L"=https", L"--retry", L"2", L"-o", dest, url},
        [](const std::string&) {}, [&] { return Cancelled(j); },
        [&] {
            const unsigned long long size = FileSize(dest);
            if ((size >> 20) != shown) {
                if (total)
                    SetStatus(L"Bajando " + label + L" · " + PercentOf(double(size), double(total)),
                              std::min(1.0, double(size) / double(total)));
                else
                    SetStatus(L"Bajando " + label + L" · " + Mb(size));
            }
            shown = size >> 20;
        });
    return code == 0;
}

// Baja yt-dlp y, si no está en el PATH, Deno. Cada archivo se comprueba con el SHA-256 que
// publica su release antes de usarlo; si no coincide, se borra.
bool Jobs::RunInstallTools(const Job& j) {
    SetTitle(L"Preparando las descargas (solo la primera vez)");
    const std::wstring dir = ToolsDir();
    const std::wstring tar = SystemTool(L"tar.exe");
    if (!FileExists(SystemTool(L"curl.exe")) || !FileExists(tar)) {
        Report(L"Falta curl.exe o tar.exe en System32 (vienen con Windows 10 desde la versión 1803).");
        return false;
    }
    auto verify = [&](const std::wstring& file, const std::wstring& sums, const std::string& name) {
        const std::string want = ExpectedHash(sums, name);
        return !want.empty() && Sha256(file) == want;
    };
    auto cleanup = [](std::initializer_list<std::wstring> files) {
        for (const auto& f : files) DeleteFileW(f.c_str());
    };

    const std::wstring yt = dir + L"\\yt-dlp.exe";
    if (!FileExists(yt)) {
        const std::wstring part = yt + L".part", sums = dir + L"\\yt-dlp.SHA2-256SUMS";
        const bool ok = Fetch(j, std::wstring(kYtDlpBase) + L"SHA2-256SUMS", sums, L"yt-dlp") &&
                        Fetch(j, std::wstring(kYtDlpBase) + L"yt-dlp.exe", part, L"yt-dlp") &&
                        verify(part, sums, "yt-dlp.exe") &&
                        MoveFileExW(part.c_str(), yt.c_str(), MOVEFILE_REPLACE_EXISTING);
        cleanup({part, sums});
        if (!ok) {
            if (!Cancelled(j))
                Report(L"No se pudo bajar yt-dlp o su verificación falló. Revisa la conexión y prueba de nuevo.");
            return false;
        }
    }

    const std::wstring deno = dir + L"\\deno.exe";
    if (!FileExists(deno) && !DenoInPath()) {
        const std::wstring zip = dir + L"\\deno.zip", sums = dir + L"\\deno.zip.sha256sum";
        const std::wstring tmp = dir + L"\\deno-tmp", extracted = tmp + L"\\deno.exe";
        CreateDirectoryW(tmp.c_str(), nullptr);
        bool ok = Fetch(j, std::wstring(kDenoBase) + kDenoZip + L".sha256sum", sums, L"Deno") &&
                  Fetch(j, std::wstring(kDenoBase) + kDenoZip, zip, L"Deno") &&
                  verify(zip, sums, "deno-x86_64-pc-windows-msvc.zip");
        if (ok) {
            SetStatus(L"Descomprimiendo Deno...");
            // tar de Windows (bsdtar) abre zip y no extrae rutas absolutas ni con "..".
            ok = RunProcess(tar, {L"-xf", zip, L"-C", tmp}, [](const std::string&) {}, [&] { return Cancelled(j); },
                            [] {}) == 0 &&
                 MoveFileExW(extracted.c_str(), deno.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
        cleanup({zip, sums, extracted});
        RemoveDirectoryW(tmp.c_str());
        if (!ok) {
            if (!Cancelled(j))
                Report(L"No se pudo bajar Deno o su verificación falló. Revisa la conexión y prueba de nuevo.");
            return false;
        }
    }
    return true;
}

bool Jobs::RunInstallModel(const Job& j) {
    const std::wstring model = ModelsDir() + L"\\" + kModelFile;
    if (FileExists(model)) return true;
    if (!FileExists(SystemTool(L"curl.exe"))) {
        Report(L"Falta curl.exe en System32 (viene con Windows 10 desde la versión 1803).");
        return false;
    }
    const std::wstring part = model + L".part";
    SetTitle(L"Modelo de transcripción (solo la primera vez)");
    bool ok = Fetch(j, kModelUrl, part, L"el modelo", kModelBytes);
    if (ok) {
        SetStatus(L"Comprobando el modelo...");
        ok = Sha256(part) == kModelSha256 && MoveFileExW(part.c_str(), model.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    DeleteFileW(part.c_str());
    if (!ok && !Cancelled(j))
        Report(L"No se pudo bajar el modelo o su verificación falló. Revisa la conexión y prueba de nuevo.");
    return ok;
}

bool Jobs::RunDownload(const Job& j) {
    const std::wstring yt = ToolsDir() + L"\\yt-dlp.exe";
    const std::vector<std::wstring> args = {
        L"--ignore-config",       // un yt-dlp.conf del usuario no cambia lo que hace la app
        L"--encoding", L"utf-8",  // sin esto, los títulos con ñ o kanji llegan mal por el pipe (probado)
        L"--no-playlist",  // un link de video dentro de una lista baja solo el video; un link de lista, la lista
        L"--newline", L"--progress", L"--progress-delta", L"0.5", L"--progress-template", kProgressTemplate,
        L"--print", kFinishedTemplate,
        L"--write-thumbnail",  // para la cabecera; sin ffmpeg queda como viene: .jpg o .webp (probado)
        L"-f", kFormat,
        L"-S", j.voice ? kSortVoice : kSortNormal,
        L"-P", j.folder,
        L"-o", L"%(title).120B [%(id)s].%(ext)s",  // "Titulo [id].m4a"; título acotado por el largo de ruta
        L"--", j.target,  // "--": un link que empiece con "-" no se toma como opción (probado)
    };
    std::wstring lastError;
    int done = 0;
    auto run = [&] {
        SetTitle(j.target, true);
        SetStatus(L"Buscando el audio…", -1, true);
        lastError.clear();
        return RunProcess(
            yt, args,
            [&](const std::string& raw) {
                const std::wstring line = FromUtf8(raw);
                if (!line.compare(0, 7, L"LSPROG ")) {
                    std::string tok[5];
                    size_t p = 7;
                    for (std::string& t : tok) {
                        const size_t sp = raw.find(' ', p);
                        t = raw.substr(p, sp == std::string::npos ? std::string::npos : sp - p);
                        p = sp == std::string::npos ? raw.size() : sp + 1;
                    }
                    const std::string title = raw.substr(p);
                    if (!title.empty() && title != "NA") SetTitle(FromUtf8(title), true);
                    const double got = ParseNumber(tok[0]);
                    const double total = ParseNumber(tok[1]) > 0 ? ParseNumber(tok[1]) : ParseNumber(tok[2]);
                    const int idx = int(ParseNumber(tok[3])), count = int(ParseNumber(tok[4]));
                    std::wstring s;
                    if (count > 1) s = L"Audio " + std::to_wstring(idx) + L" de " + std::to_wstring(count) + L" · ";
                    s += L"Bajando " + (total > 0 ? PercentOf(got, total) : Mb((unsigned long long)got));
                    SetStatus(s, total > 0 ? std::min(1.0, got / total) : -1);
                } else if (!line.compare(0, 7, L"LSFILE ")) {
                    // ruta|url|duración|idioma. La ruta no puede tener "|"; la URL podría, por eso
                    // duración e idioma se toman desde el final.
                    const std::wstring rest = line.substr(7);
                    const size_t a = rest.find(L'|'), c = rest.rfind(L'|');
                    const size_t b = c == std::wstring::npos || c == 0 ? std::wstring::npos : rest.rfind(L'|', c - 1);
                    if (a == std::wstring::npos || b == std::wstring::npos || b <= a) return;
                    JobResult it;
                    it.path = rest.substr(0, a);
                    it.url = rest.substr(a + 1, b - a - 1);
                    it.duration = _wtof(rest.substr(b + 1, c - b - 1).c_str());
                    it.language = rest.substr(c + 1);
                    if (it.language == L"NA") it.language.clear();
                    {
                        std::lock_guard<std::mutex> lk(mtx_);
                        finished_.push_back(std::move(it));
                    }
                    ++done;
                    Notify(JobFinished);
                } else if (!line.compare(0, 6, L"ERROR:")) {
                    lastError = line.substr(6);
                }
            },
            [&] { return Cancelled(j); }, [] {});
    };

    int code = run();
    // Si falla sin haber bajado nada, puede ser que YouTube cambió algo: se actualiza yt-dlp y,
    // solo si de verdad cambió, se intenta una vez más.
    if (code > 0 && !done && !Cancelled(j)) {
        const FILETIME before = WriteTime(yt);
        RunUpdate(j);
        const FILETIME after = WriteTime(yt);
        if (!Cancelled(j) && CompareFileTime(&before, &after) != 0) code = run();
    }

    if (Cancelled(j)) return false;
    if (code == -1) {
        Report(L"No se pudo ejecutar yt-dlp.");
        return false;
    }
    if (code != 0) {  // en una playlist puede fallar un video y bajar el resto
        Report(lastError.empty() ? L"No se pudo bajar el link." : L"No se pudo bajar el link:" + lastError);
        return done > 0;
    }
    return true;
}

// yt-dlp -U se actualiza solo desde su release oficial. Sin mensajes: al usuario no le
// interesa (dudas-interfaz-respuestas.txt); si falla, se sigue con la versión que hay.
bool Jobs::RunUpdate(const Job& j) {
    SetStatus(L"Buscando una versión nueva del descargador…", -1, true);
    const int code = RunProcess(
        ToolsDir() + L"\\yt-dlp.exe", {L"--ignore-config", L"--encoding", L"utf-8", L"-U"},
        [](const std::string&) {}, [&] { return Cancelled(j); }, [] {});
    return code == 0;
}

// Corre lilstation-parakeet.exe (parakeet_main.cpp), que escribe el .srt junto al audio.
// Cancelar lo termina: el .srt.part queda y la próxima vez sigue desde ahí.
bool Jobs::RunTranscribe(const Job& j) {
    const std::wstring exe = ExeDir() + L"\\" + kTranscriberExe, model = ModelPath();
    if (!FileExists(exe)) {
        Report(std::wstring(L"Falta ") + kTranscriberExe + L" junto a LilStation.exe.");
        return false;
    }
    if (model.empty()) {
        Report(L"No hay modelo de transcripción.");
        return false;
    }
    {
        std::lock_guard<std::mutex> lk(mtx_);
        current_ = j.target;
    }
    const std::wstring title = FileTitle(j.target);
    SetTitle(title);
    SetStatus(L"Transcribiendo \"" + title + L"\": cargando el modelo...");
    JobResult result;
    result.path = j.target;
    std::wstring error, lastOther;
    bool done = false;
    const int code = RunProcess(
        exe, {model, j.target, std::to_wstring(j.threads), j.lang.empty() ? L"auto" : j.lang},
        [&](const std::string& raw) {
            const std::wstring line = FromUtf8(raw);
            if (!line.compare(0, 7, L"LSPROG "))
                SetStatus(L"Transcribiendo \"" + title + L"\": " + line.substr(7) + L" %",
                          std::clamp(_wtoi(line.c_str() + 7) / 100.0, 0.0, 1.0));
            else if (!line.compare(0, 7, L"LSLANG "))
                result.language = line.substr(7);
            else if (!line.compare(0, 7, L"LSDONE "))
                done = true;
            else if (!line.compare(0, 6, L"LSERR "))
                error = line.substr(6);
            else if (!line.empty())
                lastOther = line;  // mensajes de ggml, por si algo falla
        },
        [&] { return Cancelled(j); }, [] {});
    {
        std::lock_guard<std::mutex> lk(mtx_);
        current_.clear();
    }
    if (Cancelled(j)) return false;
    if (code == 0 && done) {
        {
            std::lock_guard<std::mutex> lk(mtx_);
            finished_.push_back(result);
        }
        Notify(JobFinished);
        return true;
    }
    if (DWORD(code) == DWORD(STATUS_ILLEGAL_INSTRUCTION))
        Report(L"Este procesador no puede ejecutar la transcripción (necesita AVX2).");
    else
        Report(L"La transcripción falló: " + (!error.empty() ? error : !lastOther.empty() ? lastOther : L"código " + std::to_wstring(code)));
    return false;
}
