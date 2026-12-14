#pragma once
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <algorithm>
#include <cwchar>
#include <string>
#include <vector>

// Usado por el reproductor (player.cpp) y por el transcriptor (parakeet_main.cpp).
// Necesita MFStartup y COM inicializados en el hilo que lo usa.
// Lee un archivo local con el Source Reader de Media Foundation y entrega float intercalado.
// Más de 2 canales se mezclan a mono (alcanza para voz y simplifica la salida).
class Decoder {
public:
    ~Decoder() { Close(); }

    bool Open(const std::wstring& path, std::wstring& error) {
        Close();
        HRESULT hr = MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader_);
        if (FAILED(hr)) {
            wchar_t msg[64];
            swprintf_s(msg, L"No se pudo abrir el archivo (0x%08lX).", unsigned long(hr));
            error = msg;
            return false;
        }
        reader_->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        reader_->SetStreamSelection(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);

        // Se pide float; el Source Reader agrega el decodificador que haga falta (AAC, MP3...).
        IMFMediaType* want = nullptr;
        hr = MFCreateMediaType(&want);
        if (SUCCEEDED(hr)) hr = want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        if (SUCCEEDED(hr)) hr = want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
        if (SUCCEEDED(hr)) hr = reader_->SetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr, want);
        if (want) want->Release();
        if (FAILED(hr) || !ReadFormat()) {
            error = L"El archivo no tiene un formato de audio soportado.";
            Close();
            return false;
        }

        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(reader_->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &v)))
            duration = double(v.uhVal.QuadPart) / 1e7;
        PropVariantClear(&v);
        if (SUCCEEDED(reader_->GetPresentationAttribute(DWORD(MF_SOURCE_READER_MEDIASOURCE),
                                                        MF_SOURCE_READER_MEDIASOURCE_CHARACTERISTICS, &v)))
            seekable = (v.ulVal & MFMEDIASOURCE_CAN_SEEK) != 0;
        PropVariantClear(&v);
        return true;
    }

    void Close() {
        if (reader_) reader_->Release();
        reader_ = nullptr;
        rate = channels = srcChannels_ = 0;
        duration = 0;
        seekable = eof = failed = false;
        discardUntil_ = -1;
    }

    bool IsOpen() const { return reader_ != nullptr; }

    // El salto del Source Reader no es exacto: cae un poco antes (documentación de
    // SetCurrentPosition). Se recuerda el punto pedido y Read() descarta hasta llegar.
    bool Seek(double seconds) {
        PROPVARIANT v;
        PropVariantInit(&v);
        v.vt = VT_I8;
        v.hVal.QuadPart = LONGLONG(seconds * 1e7);
        if (FAILED(reader_->SetCurrentPosition(GUID_NULL, v))) return false;
        discardUntil_ = v.hVal.QuadPart;
        eof = failed = false;
        return true;
    }

    // Agrega a out el audio de la próxima muestra (puede no agregar nada). Marca eof al final.
    void Read(std::vector<float>& out) {
        DWORD stream = 0, flags = 0;
        LONGLONG ts = 0;
        IMFSample* sample = nullptr;
        const HRESULT hr =
            reader_->ReadSample(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, &stream, &flags, &ts, &sample);
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR)) {
            failed = eof = true;
            if (sample) sample->Release();
            return;
        }
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            const UINT32 r = rate, c = channels;
            if (!ReadFormat() || r != rate || c != channels) failed = eof = true;  // no se reconfigura a mitad
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) eof = true;
        // MF_SOURCE_READERF_STREAMTICK (hueco en el audio) llega sin muestra: no hay nada que hacer.
        if (!sample) return;

        IMFMediaBuffer* buf = nullptr;
        BYTE* data = nullptr;
        DWORD len = 0;
        if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && SUCCEEDED(buf->Lock(&data, nullptr, &len))) {
            const float* f = reinterpret_cast<const float*>(data);
            const size_t frames = len / (sizeof(float) * srcChannels_);
            size_t skip = 0;
            if (discardUntil_ >= 0) {
                if (ts < discardUntil_)
                    skip = std::min(frames, size_t((discardUntil_ - ts) * LONGLONG(rate) / 10000000));
                if (skip < frames) discardUntil_ = -1;  // ya se llegó al punto pedido
            }
            if (srcChannels_ <= 2) {
                out.insert(out.end(), f + skip * srcChannels_, f + frames * srcChannels_);
            } else {
                for (size_t i = skip; i < frames; ++i) {
                    float s = 0;
                    for (UINT32 k = 0; k < srcChannels_; ++k) s += f[i * srcChannels_ + k];
                    out.push_back(s / float(srcChannels_));
                }
            }
            buf->Unlock();
        }
        if (buf) buf->Release();
        sample->Release();
    }

    UINT32 rate = 0;      // frecuencia de salida (la del archivo)
    UINT32 channels = 0;  // canales de salida: 1 o 2
    double duration = 0;  // segundos
    bool seekable = false;
    bool eof = false;
    bool failed = false;  // hubo un error de lectura (eof también queda en true)

private:
    // Lee y valida el formato real que entrega el Source Reader.
    bool ReadFormat() {
        IMFMediaType* cur = nullptr;
        if (FAILED(reader_->GetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM), &cur))) return false;
        GUID sub{};
        cur->GetGUID(MF_MT_SUBTYPE, &sub);
        rate = MFGetAttributeUINT32(cur, MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
        srcChannels_ = MFGetAttributeUINT32(cur, MF_MT_AUDIO_NUM_CHANNELS, 0);
        cur->Release();
        // Límites de seguridad: un archivo con datos absurdos no llega a los buffers propios.
        if (sub != MFAudioFormat_Float || rate < 8000 || rate > 192000 || srcChannels_ < 1 || srcChannels_ > 8)
            return false;
        channels = srcChannels_ <= 2 ? srcChannels_ : 1;
        return true;
    }

    IMFSourceReader* reader_ = nullptr;
    UINT32 srcChannels_ = 0;
    LONGLONG discardUntil_ = -1;  // 100 ns; -1 = no hay que descartar
};
