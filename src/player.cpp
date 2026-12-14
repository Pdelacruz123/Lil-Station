#include "player.h"

#include <audioclient.h>
#include <audiopolicy.h>
#include <avrt.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmreg.h>

#include <initguid.h>  // para que mmdeviceapi.h defina DEVINTERFACE_AUDIO_RENDER
#include <mmdeviceapi.h>

#include <algorithm>
#include <vector>

#include "decoder.h"
#include "wsola.h"

namespace {

// Buffer de salida de 200 ms. El hilo se despierta cada mitad (como el ejemplo oficial
// "Rendering a Stream"): pocas activaciones por segundo y margen si la PC está cargada.
constexpr REFERENCE_TIME kBufferHns = 2000000;  // unidades de 100 ns

std::wstring Hex(HRESULT hr) {
    wchar_t b[16];
    swprintf_s(b, L"0x%08lX", unsigned long(hr));
    return b;
}

// ------------------------------------------------------------------ avisos de la sesión de audio
// Windows avisa por acá si la sesión se desconecta (otra app tomó el dispositivo en modo
// exclusivo, se quitó el dispositivo...). Llega en un hilo cualquiera: solo se guarda la razón
// y se despierta al hilo de audio, que es quien actúa.
class SessionEvents : public IAudioSessionEvents {
public:
    SessionEvents(HANDLE wake, std::atomic<int>* lost) : wake_(wake), lost_(lost) {}

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAudioSessionEvents)) {
            *ppv = static_cast<IAudioSessionEvents*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref_); }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG r = InterlockedDecrement(&ref_);
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP OnSessionDisconnected(AudioSessionDisconnectReason reason) override {
        lost_->store(int(reason));
        SetEvent(wake_);
        return S_OK;
    }
    // El resto de los avisos no se usan.
    STDMETHODIMP OnDisplayNameChanged(LPCWSTR, LPCGUID) override { return S_OK; }
    STDMETHODIMP OnIconPathChanged(LPCWSTR, LPCGUID) override { return S_OK; }
    STDMETHODIMP OnSimpleVolumeChanged(float, BOOL, LPCGUID) override { return S_OK; }
    STDMETHODIMP OnChannelVolumeChanged(DWORD, float[], DWORD, LPCGUID) override { return S_OK; }
    STDMETHODIMP OnGroupingParamChanged(LPCGUID, LPCGUID) override { return S_OK; }
    STDMETHODIMP OnStateChanged(AudioSessionState) override { return S_OK; }

private:
    LONG ref_ = 1;
    HANDLE wake_;
    std::atomic<int>* lost_;
};

// ------------------------------------------------------------------ activación del dispositivo
// Se activa "el dispositivo por defecto" (DEVINTERFACE_AUDIO_RENDER) en vez de uno concreto:
// así Windows 10 1607+ mueve el audio solo cuando el usuario cambia de parlantes a auriculares
// ("enrutamiento automático"). La documentación exige que este handler sea agile.
class ActivateHandler : public IActivateAudioInterfaceCompletionHandler, public IAgileObject {
public:
    ActivateHandler() {
        CoCreateFreeThreadedMarshaler(static_cast<IActivateAudioInterfaceCompletionHandler*>(this), &ftm_);
    }
    ~ActivateHandler() {
        if (ftm_) ftm_->Release();
        if (client_) client_->Release();
        CloseHandle(done_);
    }
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IActivateAudioInterfaceCompletionHandler)) {
            *ppv = static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
        } else if (riid == __uuidof(IAgileObject)) {
            *ppv = static_cast<IAgileObject*>(this);
        } else if (riid == __uuidof(IMarshal) && ftm_) {
            return ftm_->QueryInterface(riid, ppv);
        } else {
            *ppv = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref_); }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG r = InterlockedDecrement(&ref_);
        if (r == 0) delete this;
        return r;
    }
    STDMETHODIMP ActivateCompleted(IActivateAudioInterfaceAsyncOperation* op) override {
        HRESULT activated = E_FAIL;
        IUnknown* unk = nullptr;
        const HRESULT hr = op->GetActivateResult(&activated, &unk);
        if (SUCCEEDED(hr) && SUCCEEDED(activated) && unk)
            result_ = unk->QueryInterface(IID_PPV_ARGS(&client_));
        else
            result_ = FAILED(hr) ? hr : activated;
        if (unk) unk->Release();
        SetEvent(done_);
        return S_OK;
    }

    // Espera el resultado (la activación es asíncrona) y entrega el cliente al llamador.
    HRESULT Wait(IAudioClient** out) {
        if (WaitForSingleObject(done_, 5000) != WAIT_OBJECT_0) return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
        *out = client_;
        client_ = nullptr;
        return result_;
    }

private:
    LONG ref_ = 1;
    IUnknown* ftm_ = nullptr;
    HANDLE done_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HRESULT result_ = E_FAIL;
    IAudioClient* client_ = nullptr;
};

HRESULT ActivateDefaultRender(IAudioClient** out) {
    *out = nullptr;
    LPOLESTR id = nullptr;
    HRESULT hr = StringFromIID(DEVINTERFACE_AUDIO_RENDER, &id);
    if (FAILED(hr)) return hr;
    auto* handler = new ActivateHandler;
    IActivateAudioInterfaceAsyncOperation* op = nullptr;
    hr = ActivateAudioInterfaceAsync(id, __uuidof(IAudioClient), nullptr, handler, &op);
    CoTaskMemFree(id);
    if (SUCCEEDED(hr)) hr = handler->Wait(out);
    if (op) op->Release();
    handler->Release();
    return hr;
}

// ------------------------------------------------------------------ salida (WASAPI)
// Siempre en modo compartido: el audio se mezcla con el de las demás apps. El modo exclusivo
// las silenciaría. AUTOCONVERTPCM hace que Windows convierta la frecuencia del archivo a la
// del dispositivo, así no hace falta remuestrear para reproducir.
class Output {
public:
    ~Output() { Release(); }

    HRESULT Create(UINT32 rate, UINT32 channels, HANDLE wake, std::atomic<int>* lost) {
        Release();
        lost->store(-1);  // descarta avisos de una sesión anterior
        HRESULT hr = ActivateDefaultRender(&client);
        if (FAILED(hr)) return hr;

        WAVEFORMATEX wf{};
        wf.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        wf.nChannels = WORD(channels);
        wf.nSamplesPerSec = rate;
        wf.wBitsPerSample = 32;
        wf.nBlockAlign = WORD(channels * sizeof(float));
        wf.nAvgBytesPerSec = rate * wf.nBlockAlign;
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                kBufferHns, 0, &wf, nullptr);
        if (SUCCEEDED(hr)) hr = client->GetBufferSize(&frames);
        if (SUCCEEDED(hr)) hr = client->GetService(IID_PPV_ARGS(&render));
        if (FAILED(hr)) {
            Release();
            return hr;
        }
        // Avisos de desconexión. Si no se pueden registrar se sigue igual: los errores de
        // dispositivo también aparecen como AUDCLNT_E_DEVICE_INVALIDATED al escribir.
        if (SUCCEEDED(client->GetService(IID_PPV_ARGS(&session_)))) {
            events_ = new SessionEvents(wake, lost);
            if (FAILED(session_->RegisterAudioSessionNotification(events_))) {
                events_->Release();
                events_ = nullptr;
            }
        }
        return S_OK;
    }

    void Release() {
        if (session_ && events_) session_->UnregisterAudioSessionNotification(events_);
        if (events_) events_->Release();
        if (session_) session_->Release();
        if (render) render->Release();
        if (client) client->Release();
        events_ = nullptr;
        session_ = nullptr;
        render = nullptr;
        client = nullptr;
        frames = 0;
    }

    bool IsOpen() const { return client != nullptr; }

    IAudioClient* client = nullptr;
    IAudioRenderClient* render = nullptr;
    UINT32 frames = 0;  // tamaño real del buffer, en frames del formato del archivo

private:
    IAudioSessionControl* session_ = nullptr;
    SessionEvents* events_ = nullptr;
};

// ------------------------------------------------------------------ suspensión
// La documentación no dice que reproducir audio evite que la PC se suspenda, así que se pide
// explícitamente solo mientras suena. La pantalla sí puede apagarse.
class PowerRequest {
public:
    ~PowerRequest() {
        Set(false);
        if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
    }
    void Set(bool on) {
        if (on == on_) return;
        if (h_ == INVALID_HANDLE_VALUE) {
            REASON_CONTEXT rc{POWER_REQUEST_CONTEXT_VERSION, POWER_REQUEST_CONTEXT_SIMPLE_STRING};
            rc.Reason.SimpleReasonString = const_cast<LPWSTR>(L"Lil Station está reproduciendo audio");
            h_ = PowerCreateRequest(&rc);
            if (h_ == INVALID_HANDLE_VALUE) return;
        }
        if (on ? PowerSetRequest(h_, PowerRequestSystemRequired) : PowerClearRequest(h_, PowerRequestSystemRequired))
            on_ = on;
    }

private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
    bool on_ = false;
};

}  // namespace

// ------------------------------------------------------------------ motor (hilo de audio)
struct Player::Engine {
    explicit Engine(Player& owner) : p(owner) {}

    Player& p;
    Decoder dec;
    Wsola ws;
    Output out;
    PowerRequest power;
    std::vector<float> scratch;
    std::atomic<int> lost{-1};  // razón de desconexión pendiente (-1 = ninguna)
    bool playing = false;
    bool ended = false;
    double speed = 1.0;
    double srcPos = 0;    // frames del archivo ya entregados a WASAPI
    DWORD sleepMs = 100;  // cada cuánto se rellena el buffer mientras suena

    void Notify(PlayerEvent e) { PostMessageW(p.wnd_, p.msg_, e, 0); }

    void Fail(const std::wstring& msg) {
        {
            std::lock_guard<std::mutex> lk(p.mtx_);
            p.error_ = msg;
        }
        Notify(EvError);
    }

    void SetPlaying(bool on) {
        power.Set(on);
        const bool changed = playing != on;
        playing = on;
        p.playing_ = on;
        if (changed) Notify(EvState);
    }

    // Segundo del archivo que se está escuchando ahora: lo entregado menos lo que todavía
    // espera en el buffer de WASAPI (convertido a tiempo del archivo con la velocidad).
    double Heard() {
        if (!dec.IsOpen() || !dec.rate) return 0;
        UINT32 pad = 0;
        if (out.IsOpen()) out.client->GetCurrentPadding(&pad);
        double s = (srcPos - pad * speed) / dec.rate;
        if (s < 0) s = 0;
        if (dec.duration > 0 && s > dec.duration) s = dec.duration;
        return s;
    }

    void Open(const std::wstring& path) {
        Close();
        std::wstring error;
        if (!dec.Open(path, error)) {
            Fail(error);
            return;
        }
        {
            std::lock_guard<std::mutex> lk(p.mtx_);
            p.path_ = path;
        }
        ws.Init(int(dec.channels), int(dec.rate));
        ws.SetSpeed(speed);
        srcPos = 0;
        ended = false;
        p.dur_ = dec.duration;
        p.pos_ = 0;
        Notify(EvOpened);
        Play();
    }

    void Close() {
        if (out.IsOpen()) out.client->Stop();
        out.Release();  // la salida depende del formato del archivo: se crea de nuevo en el próximo
        dec.Close();
        ended = false;
        p.dur_ = 0;
        p.pos_ = 0;
        {
            std::lock_guard<std::mutex> lk(p.mtx_);
            p.path_.clear();
        }
        SetPlaying(false);
    }

    bool EnsureOutput() {
        if (out.IsOpen()) return true;
        const HRESULT hr = out.Create(dec.rate, dec.channels, p.wake_, &lost);
        if (FAILED(hr)) {
            Fail(L"No se pudo abrir la salida de audio (" + Hex(hr) + L"). ¿Hay parlantes o auriculares activos?");
            return false;
        }
        sleepMs = std::max<DWORD>(10, DWORD(1000ull * out.frames / dec.rate / 2));
        return true;
    }

    void Play() {
        if (!dec.IsOpen() || playing) return;
        if (ended) {
            ended = false;
            SeekTo(0);  // Play después del final vuelve a empezar
        }
        if (!out.IsOpen()) {
            if (!EnsureOutput()) return;
            // Salida nueva (primera vez o tras perder el dispositivo): seguir desde donde iba.
            if (dec.seekable)
                SeekTo(p.pos_.load());
            else
                Fill();
        }
        const HRESULT hr = out.client->Start();
        if (FAILED(hr)) {
            Fail(L"No se pudo iniciar el audio (" + Hex(hr) + L").");
            return;
        }
        SetPlaying(true);
    }

    void Pause() {
        if (!playing) return;
        p.pos_ = Heard();
        if (out.IsOpen()) out.client->Stop();  // conserva el buffer: Play sigue exacto
        SetPlaying(false);
    }

    void SeekTo(double sec) {
        if (!dec.IsOpen() || !dec.seekable) return;
        if (dec.duration > 0) sec = std::min(sec, dec.duration);
        sec = std::max(sec, 0.0);
        if (out.IsOpen()) {  // Stop + Reset vacían el buffer: el salto se oye al instante
            out.client->Stop();
            out.client->Reset();
        }
        if (!dec.Seek(sec)) Fail(L"No se pudo saltar en este archivo.");
        ws.Clear();
        srcPos = sec * dec.rate;
        ended = false;
        p.pos_ = sec;
        if (out.IsOpen()) {
            Fill();
            if (playing) out.client->Start();
        }
    }

    void SetSpeed(double s) {
        for (double k : kSpeeds)
            if (k == s) {
                speed = s;
                ws.SetSpeed(s);
                return;
            }
    }

    // Llena el espacio libre del buffer de WASAPI con audio del WSOLA, decodificando lo necesario.
    HRESULT Fill() {
        UINT32 pad = 0;
        HRESULT hr = out.client->GetCurrentPadding(&pad);
        if (FAILED(hr)) return hr;
        const UINT32 room = out.frames - pad;
        if (!room) return S_OK;
        BYTE* data = nullptr;
        hr = out.render->GetBuffer(room, &data);
        if (FAILED(hr)) return hr;
        float* dst = reinterpret_cast<float*>(data);
        size_t got = 0;
        while (got < room) {
            got += ws.Pull(dst + got * dec.channels, room - got);
            if (got >= room || dec.eof) break;
            scratch.clear();
            dec.Read(scratch);
            if (!scratch.empty()) ws.Push(scratch.data(), scratch.size() / dec.channels);
        }
        srcPos += got * speed;  // cada frame de salida consume "speed" frames del archivo
        return out.render->ReleaseBuffer(UINT32(got), 0);
    }

    // Se llama cada sleepMs mientras suena.
    void Tick() {
        const HRESULT hr = Fill();
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
            Recover();
            return;
        }
        if (FAILED(hr)) {
            Fail(L"Error en la salida de audio (" + Hex(hr) + L").");
            Pause();
            return;
        }
        if (dec.failed) {
            dec.failed = false;
            Fail(L"No se pudo seguir leyendo el archivo; se detiene aquí.");
        }
        p.pos_ = Heard();
        UINT32 pad = 0;
        out.client->GetCurrentPadding(&pad);
        if (dec.eof && pad == 0) {  // ya sonó todo lo decodificado
            out.client->Stop();
            ended = true;
            p.pos_ = dec.duration;
            SetPlaying(false);
            Notify(EvEnded);
        }
    }

    // El dispositivo dejó de ser válido. Según la documentación: liberar todo y volver a
    // activar el dispositivo por defecto. Play() recrea la salida desde la última posición.
    void Recover() {
        const bool was = playing;
        out.Release();
        SetPlaying(false);
        if (was) Play();
    }

    // Aviso de la sesión (ver SessionEvents). Si otra app tomó el audio en modo exclusivo no
    // se reintenta en bucle: se pausa y el usuario decide cuándo seguir.
    void HandleLost() {
        const int reason = lost.exchange(-1);
        if (reason < 0) return;
        if (reason == DisconnectReasonExclusiveModeOverride) {
            out.Release();
            SetPlaying(false);
            Fail(L"Otra aplicación tomó el audio en modo exclusivo. Pulsa Play para seguir cuando termine.");
            return;
        }
        Recover();
    }
};

// ------------------------------------------------------------------ interfaz pública
bool Player::Start(HWND notifyWnd, UINT notifyMsg) {
    if (thread_.joinable()) return true;
    wnd_ = notifyWnd;
    msg_ = notifyMsg;
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);  // auto-reset
    if (!wake_) return false;
    thread_ = std::thread(&Player::ThreadMain, this);
    return true;
}

bool Player::Shutdown() {
    if (!thread_.joinable()) return true;
    Post({CmdType::Quit});
    // Con límite: si el hilo quedara trabado (p. ej. leyendo de un disco de red que no
    // responde), la app igual se cierra en vez de quedar colgada.
    if (WaitForSingleObject(thread_.native_handle(), 5000) != WAIT_OBJECT_0) {
        thread_.detach();
        return false;
    }
    thread_.join();
    CloseHandle(wake_);
    wake_ = nullptr;
    return true;
}

void Player::Post(Cmd c) {
    {
        std::lock_guard<std::mutex> lk(mtx_);
        queue_.push_back(std::move(c));
    }
    SetEvent(wake_);
}

void Player::Open(const std::wstring& path) { Post({CmdType::Open, 0, path}); }
void Player::TogglePause() { Post({CmdType::Toggle}); }
void Player::SeekTo(double seconds) { Post({CmdType::SeekTo, seconds}); }
void Player::SetSpeed(double speed) { Post({CmdType::Speed, speed}); }

void Player::Close() {
    if (!thread_.joinable()) return;
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!done) return;
    Post({CmdType::Close, 0, {}, done});
    WaitForSingleObject(done, 5000);
    CloseHandle(done);
}

std::wstring Player::CurrentPath() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return path_;
}

std::wstring Player::LastError() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return error_;
}

void Player::ThreadMain() {
    // MTA: WASAPI y el Source Reader funcionan así (probado en el hito 0) y los avisos de
    // audio llegan desde otros hilos sin necesitar un bucle de mensajes acá.
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    // MMCSS "Audio": prioridad de audio, para que no se corte con un programa pesado abierto.
    // El trabajo en cada activación es mínimo, así que no le quita CPU a los demás.
    DWORD task = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Audio", &task);
    {
        Engine e(*this);
        bool quit = false;
        while (!quit) {
            // En pausa espera sin límite: no consume CPU hasta que llegue una orden.
            WaitForSingleObject(wake_, e.playing ? e.sleepMs : INFINITE);
            std::deque<Cmd> cmds;
            {
                std::lock_guard<std::mutex> lk(mtx_);
                cmds.swap(queue_);
            }
            for (Cmd& c : cmds) {
                switch (c.type) {
                    case CmdType::Open: e.Open(c.path); break;
                    case CmdType::Close: e.Close(); break;
                    case CmdType::Toggle: e.playing ? e.Pause() : e.Play(); break;
                    case CmdType::SeekTo: e.SeekTo(c.value); break;
                    case CmdType::Speed: e.SetSpeed(c.value); break;
                    case CmdType::Quit: quit = true; break;
                }
                if (c.done) SetEvent(c.done);
            }
            if (quit) break;
            e.HandleLost();
            if (e.playing) e.Tick();
        }
        e.Close();
    }
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    if (SUCCEEDED(co)) CoUninitialize();
}
