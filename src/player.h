#pragma once
#include <windows.h>

#include <atomic>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

// Velocidades disponibles (pasos de 0.5). La interfaz y config.ini solo aceptan estas.
constexpr double kSpeeds[] = {0.5, 1.0, 1.5, 2.0};

// Avisos que el reproductor manda a la ventana: PostMessage(msg, PlayerEvent, 0).
enum PlayerEvent : WPARAM {
    EvOpened,  // se abrió un archivo: Duration() ya es válido
    EvState,   // cambió entre sonando y en pausa (IsPlaying())
    EvEnded,   // terminó el audio
    EvError,   // algo falló: el texto está en LastError()
};

// Reproductor propio: Source Reader (decodifica) -> WSOLA (velocidad) -> WASAPI (parlantes).
//
// Todo el audio ocurre en un hilo propio, que es el único que toca esos objetos: así no hay
// condiciones de carrera. La interfaz solo encola órdenes (no bloquean) y lee el estado con
// atómicos. Detalles y decisiones en Claude.md, sección "Reproducción".
class Player {
public:
    ~Player() { Shutdown(); }
    bool Start(HWND notifyWnd, UINT notifyMsg);  // crea el hilo de audio
    bool Shutdown();                             // detiene el hilo; false = no terminó a tiempo

    void Open(const std::wstring& path);  // abre y empieza a sonar
    void Close();                         // suelta el archivo; espera a que esté libre (para borrarlo)
    void TogglePause();
    void SeekTo(double seconds);
    void SetSpeed(double speed);  // uno de kSpeeds

    double Position() const { return pos_.load(); }  // segundos del audio original
    double Duration() const { return dur_.load(); }
    bool IsPlaying() const { return playing_.load(); }
    std::wstring CurrentPath() const;
    std::wstring LastError() const;

private:
    struct Engine;  // vive dentro del hilo de audio (player.cpp)
    enum class CmdType { Open, Close, Toggle, SeekTo, Speed, Quit };
    struct Cmd {
        CmdType type;
        double value = 0;
        std::wstring path;
        HANDLE done = nullptr;  // si no es nulo, el hilo lo señala al terminar la orden
    };
    void Post(Cmd c);
    void ThreadMain();

    std::thread thread_;
    HANDLE wake_ = nullptr;  // despierta al hilo: orden nueva o aviso de la sesión de audio
    HWND wnd_ = nullptr;
    UINT msg_ = 0;

    mutable std::mutex mtx_;  // protege queue_, path_ y error_
    std::deque<Cmd> queue_;
    std::wstring path_, error_;

    std::atomic<double> pos_{0}, dur_{0};
    std::atomic<bool> playing_{false};
};
