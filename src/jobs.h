#pragma once
#include <windows.h>

#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Avisos a la ventana: PostMessage(msg, JobEvent, 0).
enum JobEvent : WPARAM {
    JobStatus,    // cambió el texto de progreso: Status()
    JobFinished,  // terminó un audio (bajado o transcrito): TakeFinished()
    JobIdle,      // no queda nada en la cola (terminó, falló o se canceló)
    JobMessage,   // mensaje para el usuario (error o resultado): Message()
};

// Lo que se muestra del trabajo en curso (la franja de descarga y la columna Estado).
struct JobProgress {
    std::wstring title;     // qué se procesa: el título del audio (o el link mientras se busca)
    std::wstring text;      // "Bajando 45 % · 12.0 de 27.0 MB", "Buscando el audio..."
    double fraction = -1;   // 0..1; -1 = todavía no se sabe
    ULONGLONG since = 0;    // GetTickCount64 al empezar a buscar, para contar segundos (0 = no busca)
    bool link = false;      // se está bajando un link: va a aparecer en la biblioteca
};

struct JobResult {
    std::wstring path;      // audio en la biblioteca
    std::wstring url;       // página de origen (solo descargas)
    std::wstring language;  // "es", "en" u otro código (puede venir vacío)
    double duration = 0;    // segundos (0 = desconocida)
};

// Trabajos en segundo plano con programas externos: bajar yt-dlp, Deno y el modelo, bajar
// links con yt-dlp y transcribir con lilstation-parakeet.exe. Un hilo propio procesa la cola
// en orden, así la ventana nunca se bloquea. La app usa una instancia para descargas y otra
// para transcripción, para que una no espere a la otra.
// Detalles y decisiones en Claude.md, "Flujo", "Transcripción" y "Dependencias externas".
class Jobs {
public:
    ~Jobs() { Shutdown(); }
    bool Start(HWND notifyWnd, UINT notifyMsg);
    bool Shutdown();  // cancela todo y espera el hilo; false = no terminó a tiempo

    // yt-dlp y Deno listos (Deno propio o el que el usuario tenga en el PATH).
    static bool ToolsReady();
    // Solo http/https, sin espacios ni comillas: lo que no cumple nunca llega a yt-dlp.
    static bool IsValidUrl(const std::wstring& url);
    // Modelo de Parakeet a usar: el que baja la app o, si no está, el primer .bin de la carpeta.
    // Vacío = no hay ninguno.
    static std::wstring ModelPath();
    // ggml se compila para AVX2 (Claude.md): sin AVX2 la transcripción no puede correr.
    static bool CpuCanTranscribe();

    // Llamar solo si el usuario aceptó bajarlos.
    void InstallTools();
    void InstallModel();
    void Add(const std::wstring& url, const std::wstring& folder, bool voiceQuality);
    // yt-dlp -U sin avisar: si falla, lo que sigue en la cola se hace igual.
    void UpdateYtDlp();
    // langHint: "es"/"en" si se conoce (de la ficha); si no, el transcriptor lo detecta.
    void Transcribe(const std::wstring& audio, const std::wstring& langHint, int threads);
    void Cancel();  // corta lo que corre y vacía la cola; los .part quedan para continuar después

    bool Busy() const { return busy_.load(); }
    std::wstring CurrentItem() const;  // audio que se está transcribiendo (vacío = ninguno)
    bool Queued(const std::wstring& target) const;  // en la cola, sin empezar
    std::wstring Status() const { return Progress().text; }
    JobProgress Progress() const;
    std::wstring Message() const;  // último mensaje de la tanda actual (vacío = ninguno)
    std::vector<JobResult> TakeFinished();

private:
    enum class JobType { InstallTools, InstallModel, Download, Update, Transcribe };
    struct Job {
        JobType type;
        std::wstring target;  // URL a bajar o audio a transcribir
        std::wstring folder;  // carpeta de destino de la descarga
        std::wstring lang;
        bool voice = true;
        int threads = 1;
        unsigned gen = 0;  // número de Cancel() al encolarlo: si cambia, el trabajo se cancela
    };
    void Push(Job j);
    void ThreadMain();
    bool RunInstallTools(const Job& j);
    bool RunInstallModel(const Job& j);
    bool RunDownload(const Job& j);
    bool RunUpdate(const Job& j);
    bool RunTranscribe(const Job& j);
    // Baja url a dest con curl (solo HTTPS) mostrando el progreso; true si salió bien.
    // total: tamaño esperado en bytes (0 = desconocido), para mostrar el porcentaje.
    bool Fetch(const Job& j, const std::wstring& url, const std::wstring& dest, const std::wstring& label,
               unsigned long long total = 0);
    bool Cancelled(const Job& j) const { return quit_.load() || gen_.load() != j.gen; }
    // searching: empieza (o sigue) a contar los segundos de búsqueda.
    void SetStatus(const std::wstring& text, double fraction = -1, bool searching = false);
    void SetTitle(const std::wstring& title, bool link = false);
    void Report(const std::wstring& s);
    void Notify(JobEvent e) { PostMessageW(wnd_, msg_, e, 0); }

    std::thread thread_;
    HANDLE wake_ = nullptr;
    HWND wnd_ = nullptr;
    UINT msg_ = 0;
    std::atomic<bool> quit_{false}, busy_{false};
    std::atomic<unsigned> gen_{0};

    mutable std::mutex mtx_;  // protege lo de abajo
    std::deque<Job> queue_;
    JobProgress progress_;
    std::wstring message_, current_;
    std::vector<JobResult> finished_;
};
