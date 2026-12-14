// lilstation-parakeet.exe: transcribe un audio con Parakeet y escribe el .srt junto al audio.
// Corre aparte de la app (Claude.md, "Transcripción"): así la prioridad baja y EcoQoS alcanzan
// a todos los hilos que crea ggml, y al terminar se libera toda la RAM del modelo.
//
// Uso: lilstation-parakeet <modelo> <audio> <hilos> <es|en|auto>
// Salida (una línea por mensaje, UTF-8), que lee jobs.cpp:
//   LSLANG <es|en>    idioma elegido para el archivo
//   LSPROG <0-100>    porcentaje del audio procesado
//   LSDONE <ruta>     .srt terminado
//   LSERR <mensaje>   error para mostrar al usuario
// Si se lo termina a mitad, el <audio>.<lang>.srt.part queda y la próxima vez sigue desde ahí.
#include <windows.h>
#include <mfapi.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <string>
#include <vector>

#include "decoder.h"
#include "parakeet.h"
#include "process.h"  // FileExists, ToUtf8
#include "resampler.h"

namespace {

const int kRate = PARAKEET_SAMPLE_RATE;  // Parakeet solo acepta 16 kHz mono
// parakeet_full no trocea: la memoria crece con la duración. Se le pasan trozos de ~30 s,
// cortados en el momento más silencioso de los últimos 3 s para no partir palabras.
const size_t kChunk = 30 * kRate;
const size_t kSearch = 3 * kRate;
const size_t kWindow = kRate / 10;  // ventanas de 100 ms

// Reglas para armar las líneas del .srt a partir de las palabras.
const long long kPauseMs = 800;  // una pausa así empieza otra línea
const size_t kMaxLine = 84;      // ~2 renglones de subtítulo
const size_t kMinSentence = 25;  // un punto final cierra la línea si ya tiene este largo

void Out(const std::string& s) {
    fwrite(s.data(), 1, s.size(), stdout);
    fputc('\n', stdout);
    fflush(stdout);  // stdout es un pipe: sin flush, la app no ve el progreso
}

int Fail(const std::wstring& msg, int code = 1) {
    Out("LSERR " + ToUtf8(msg));
    return code;
}

// Los errores de ggml/Parakeet llegan a la app como texto suelto (jobs.cpp muestra el último).
void OnLog(ggml_log_level level, const char* text, void*) {
    if (level == GGML_LOG_LEVEL_ERROR && text) {
        fputs(text, stdout);
        fflush(stdout);
    }
}

struct Word {
    std::string text;
    long long t0 = 0, t1 = 0;  // ms desde el inicio del audio
};

std::string SrtTime(long long ms) {
    char b[32];
    sprintf_s(b, "%02lld:%02lld:%02lld,%03lld", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms % 1000);
    return b;
}

long long ParseSrtTime(const std::string& s) {
    int h = 0, m = 0, sec = 0, ms = 0;
    if (sscanf_s(s.c_str(), "%d:%d:%d,%d", &h, &m, &sec, &ms) != 4) return -1;
    return ((h * 60LL + m) * 60 + sec) * 1000 + ms;
}

std::string LowerAscii(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

// "es-419", "en-US", "EN" -> "es"/"en"; cualquier otro -> "" (se detecta del texto).
std::wstring NormalizeLang(std::wstring s) {
    for (wchar_t& c : s) c = wchar_t(towlower(c));
    if (s.size() > 2 && s[2] != L'-' && s[2] != L'_') return {};
    s = s.substr(0, 2);
    return s == L"es" || s == L"en" ? s : std::wstring();
}

// Parakeet no devuelve el idioma (verificado): se cuentan palabras muy comunes de cada uno.
struct LangGuess {
    int es = 0, en = 0;
    void Add(const std::string& word) {
        static const char* kEs[] = {"que", "de", "el", "la", "los", "las", "y", "es", "por",
                                    "una", "del", "se", "con", "para", "pero", "como"};
        static const char* kEn[] = {"the", "and", "is", "of", "to", "that", "it", "you",
                                    "was", "for", "this", "are", "with", "have", "what"};
        std::string w = LowerAscii(word);
        while (!w.empty() && !isalpha((unsigned char)w.back())) w.pop_back();
        while (!w.empty() && !isalpha((unsigned char)w.front())) w.erase(0, 1);
        for (const char* k : kEs) es += w == k;
        for (const char* k : kEn) en += w == k;
    }
    bool Sure() const { return es + en >= 8; }
    std::wstring Result() const { return en > es ? L"en" : L"es"; }
};

// Punto de corte: el centro de la ventana de 100 ms con menos energía entre 27 y 30 s.
size_t FindCut(const std::vector<float>& pcm) {
    size_t best = kChunk;
    double bestEnergy = DBL_MAX;
    for (size_t s = kChunk - kSearch; s + kWindow <= kChunk; s += kWindow / 2) {
        double e = 0;
        for (size_t i = s; i < s + kWindow; ++i) e += double(pcm[i]) * pcm[i];
        if (e < bestEnergy) {
            bestEnergy = e;
            best = s + kWindow / 2;
        }
    }
    return best;
}

// .srt.part de una transcripción cortada: se descarta la última entrada si quedó a medias y se
// leen el número y el final de la última completa. Las entradas terminan en "\r\n\r\n".
bool LoadPart(const std::wstring& path, int& lastIndex, long long& lastEndMs) {
    lastIndex = 0;
    lastEndMs = 0;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0,
                           nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    std::string text;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(f, &size) && size.QuadPart < (64LL << 20);
    if (ok) {
        text.resize(size_t(size.QuadPart));
        DWORD got = 0;
        ok = text.empty() || (ReadFile(f, text.data(), DWORD(text.size()), &got, nullptr) && got == text.size());
    }
    if (ok) {
        const size_t end = text.rfind("\r\n\r\n");
        const size_t keep = end == std::string::npos ? 0 : end + 4;
        LARGE_INTEGER pos{};
        pos.QuadPart = LONGLONG(keep);
        ok = SetFilePointerEx(f, pos, nullptr, FILE_BEGIN) && SetEndOfFile(f);
        if (ok && keep) {
            const size_t prev = end == 0 ? std::string::npos : text.rfind("\r\n\r\n", end - 1);
            const size_t start = prev == std::string::npos ? 0 : prev + 4;
            const std::string entry = text.substr(start, end - start);
            lastIndex = atoi(entry.c_str());
            const size_t arrow = entry.find("--> ");
            lastEndMs = arrow == std::string::npos ? -1 : ParseSrtTime(entry.substr(arrow + 4, 12));
            if (lastIndex <= 0 || lastEndMs < 0) ok = false;  // no es un .srt nuestro
        }
    }
    CloseHandle(f);
    return ok;
}

// Arma las líneas a partir de las palabras y las escribe en el .srt.part. Mientras no se sabe
// el idioma (que define el nombre del archivo), las guarda en memoria.
class SrtOut {
public:
    int index = 0;

    bool Open(const std::wstring& path) {
        file_ = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, 0, nullptr);
        if (file_ == INVALID_HANDLE_VALUE) return false;
        for (const std::string& e : waiting_)
            if (!Write(e)) return false;
        waiting_.clear();
        return true;
    }
    bool IsOpen() const { return file_ != INVALID_HANDLE_VALUE; }
    void Close() {
        if (IsOpen()) CloseHandle(file_);
        file_ = INVALID_HANDLE_VALUE;
    }

    bool Add(const Word& w) {
        bool ok = true;
        if (!text_.empty() && (w.t0 - t1_ >= kPauseMs || text_.size() + 1 + w.text.size() > kMaxLine)) ok = EndLine();
        if (text_.empty()) t0_ = w.t0;
        text_ += (text_.empty() ? "" : " ") + w.text;
        t1_ = w.t1;
        const char last = w.text.back();
        if ((last == '.' || last == '?' || last == '!') && text_.size() >= kMinSentence) ok = EndLine() && ok;
        return ok;
    }

    bool EndLine() {
        if (text_.empty()) return true;
        if (t1_ <= t0_) t1_ = t0_ + 500;
        const std::string e =
            std::to_string(++index) + "\r\n" + SrtTime(t0_) + " --> " + SrtTime(t1_) + "\r\n" + text_ + "\r\n\r\n";
        text_.clear();
        if (!IsOpen()) {
            waiting_.push_back(e);
            return true;
        }
        return Write(e);
    }

private:
    // Una entrada por escritura: si el proceso se termina, como mucho queda una a medias, y
    // LoadPart la descarta.
    bool Write(const std::string& e) {
        DWORD written = 0;
        return WriteFile(file_, e.data(), DWORD(e.size()), &written, nullptr) && written == e.size();
    }

    HANDLE file_ = INVALID_HANDLE_VALUE;
    std::vector<std::string> waiting_;
    std::string text_;
    long long t0_ = 0, t1_ = 0;
};

}  // namespace

int wmain(int argc, wchar_t** argv) {
    // Como en la app: las DLL se buscan solo en System32 (Claude.md, "Seguridad").
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (argc != 5) return Fail(L"Uso: lilstation-parakeet <modelo> <audio> <hilos> <es|en|auto>", 2);
    // La app ya lo lanza con prioridad baja. EcoQoS hace que Windows prefiera núcleos y
    // frecuencias de bajo consumo; si el Windows es viejo y no lo tiene, se sigue igual.
    PROCESS_POWER_THROTTLING_STATE eco{};
    eco.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    eco.ControlMask = eco.StateMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &eco, sizeof(eco));
    // ggml está compilado para AVX2: sin esto el proceso cerraría con "instrucción ilegal".
    if (!IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE))
        return Fail(L"Este procesador no puede ejecutar la transcripción (necesita AVX2).", 3);

    const std::wstring model = argv[1], audio = argv[2];
    const int threads = std::max(1, std::min(64, _wtoi(argv[3])));
    std::wstring lang = NormalizeLang(argv[4]);
    const size_t dot = audio.find_last_of(L'.'), slash = audio.find_last_of(L"\\/");
    const std::wstring stem = dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash)
                                  ? audio.substr(0, dot)
                                  : audio;
    auto partPath = [&](const std::wstring& l) { return stem + L"." + l + L".srt.part"; };

    // ¿Hay una transcripción cortada? Su idioma manda.
    std::wstring part;
    for (const wchar_t* l : {L"es", L"en"})
        if ((lang.empty() || lang == l) && FileExists(partPath(l))) {
            lang = l;
            part = partPath(l);
            break;
        }

    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return Fail(L"No se pudo iniciar COM.");
    // LITE: no inicializa los sockets; solo se leen archivos locales.
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) return Fail(L"No se pudo iniciar Media Foundation.");
    int code = 0;
    {
        Decoder dec;
        std::wstring error;
        if (!dec.Open(audio, error)) {
            code = Fail(error);
        } else {
            SrtOut srt;
            long long startMs = 0;
            if (!part.empty()) {
                int lastIndex = 0;
                if (LoadPart(part, lastIndex, startMs) && startMs > 0 && dec.seekable && dec.Seek(startMs / 1000.0)) {
                    srt.index = lastIndex;
                } else {
                    DeleteFileW(part.c_str());  // no se puede continuar: se empieza de cero
                    startMs = 0;
                }
            }
            if (!lang.empty()) {
                Out("LSLANG " + ToUtf8(lang));
                if (!srt.Open(partPath(lang))) code = Fail(L"No se pudo escribir el archivo de subtítulos.");
            }

            parakeet_log_set(OnLog, nullptr);
            parakeet_context* ctx = nullptr;
            if (!code) {
                parakeet_context_params cp = parakeet_context_default_params();
                cp.use_gpu = false;
                ctx = parakeet_init_from_file_with_params(ToUtf8(model).c_str(), cp);
                if (!ctx) code = Fail(L"No se pudo cargar el modelo de transcripción.");
            }

            Resampler rs;
            rs.Init(int(dec.rate), kRate);
            LangGuess guess;
            std::vector<float> raw, mono, pcm;
            long long offset = startMs * kRate / 1000;  // en muestras de 16 kHz desde el inicio
            bool flushed = false;
            while (!code) {
                while (!dec.eof && pcm.size() < kChunk) {
                    raw.clear();
                    dec.Read(raw);
                    if (dec.channels == 2) {
                        mono.resize(raw.size() / 2);
                        for (size_t i = 0; i < mono.size(); ++i) mono[i] = 0.5f * (raw[2 * i] + raw[2 * i + 1]);
                        rs.Process(mono.data(), mono.size(), pcm);
                    } else {
                        rs.Process(raw.data(), raw.size(), pcm);
                    }
                }
                if (dec.failed) {
                    code = Fail(L"No se pudo leer el audio.");
                    break;
                }
                if (dec.eof && !flushed) {
                    rs.Flush(pcm);
                    flushed = true;
                }
                if (pcm.empty()) break;
                const size_t cut = pcm.size() > kChunk || !dec.eof ? FindCut(pcm) : pcm.size();

                // Un resto de menos de medio segundo al final no tiene habla útil.
                if (cut >= kRate / 2) {
                    parakeet_full_params fp = parakeet_full_default_params(PARAKEET_SAMPLING_GREEDY);
                    fp.n_threads = threads;
                    if (parakeet_full(ctx, fp, pcm.data(), int(cut)) != 0) {
                        code = Fail(L"La transcripción falló.");
                        break;
                    }
                    // Tokens -> palabras. t0/t1 vienen en unidades de 10 ms desde el inicio del
                    // trozo (frame del encoder × 8, con frames mel de 10 ms; verificado en v1.9.6).
                    const long long baseMs = offset * 1000 / kRate;
                    std::vector<Word> words;
                    // El "▁" de SentencePiece puede venir como token suelto (antes de un número:
                    // "▁al" "▁" "2"). Ese token no trae texto pero marca que lo siguiente es otra
                    // palabra; sin esto salía "al2".
                    bool newWord = true;
                    for (int s = 0; s < parakeet_full_n_segments(ctx); ++s)
                        for (int t = 0; t < parakeet_full_n_tokens(ctx, s); ++t) {
                            const parakeet_token_data d = parakeet_full_get_token_data(ctx, s, t);
                            char buf[256];
                            parakeet_token_to_text(parakeet_token_to_str(ctx, d.id), false, buf, sizeof(buf));
                            std::string piece = buf;
                            if (d.is_word_start) newWord = true;
                            if (!piece.empty() && piece[0] == ' ') piece.erase(0, 1);
                            if (piece.empty()) continue;
                            if (newWord || words.empty()) {
                                words.push_back({piece, baseMs + d.t0 * 10, baseMs + d.t1 * 10});
                            } else {
                                words.back().text += piece;
                                words.back().t1 = std::max(words.back().t1, baseMs + d.t1 * 10);
                            }
                            newWord = false;
                        }
                    bool ok = true;
                    for (const Word& w : words) {
                        if (lang.empty()) guess.Add(w.text);
                        ok = srt.Add(w) && ok;
                    }
                    ok = srt.EndLine() && ok;  // ninguna línea cruza el corte entre trozos
                    if (lang.empty() && (guess.Sure() || (dec.eof && pcm.size() == cut))) {
                        lang = guess.Result();
                        Out("LSLANG " + ToUtf8(lang));
                        ok = srt.Open(partPath(lang)) && ok;
                    }
                    if (!ok) {
                        code = Fail(L"No se pudo escribir el archivo de subtítulos.");
                        break;
                    }
                }
                pcm.erase(pcm.begin(), pcm.begin() + ptrdiff_t(cut));
                offset += (long long)cut;
                if (dec.duration > 0)
                    Out("LSPROG " + std::to_string(std::min(99, int(offset * 100 / kRate / dec.duration))));
            }
            if (ctx) parakeet_free(ctx);

            if (!code) {
                if (lang.empty()) lang = guess.Result();  // audio sin palabras: igual queda un .srt (vacío)
                if (!srt.IsOpen() && !srt.Open(partPath(lang))) code = Fail(L"No se pudo escribir el archivo de subtítulos.");
            }
            srt.Close();
            if (!code) {
                const std::wstring final_ = stem + L"." + lang + L".srt";
                if (MoveFileExW(partPath(lang).c_str(), final_.c_str(), MOVEFILE_REPLACE_EXISTING))
                    Out("LSDONE " + ToUtf8(final_));
                else
                    code = Fail(L"No se pudo guardar el archivo de subtítulos.");
            }
        }
    }
    MFShutdown();
    CoUninitialize();
    return code;
}
