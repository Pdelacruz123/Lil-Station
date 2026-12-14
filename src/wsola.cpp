#include "wsola.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr double kFrameSec = 0.030;   // largo del bloque: suficiente para varios períodos de voz
constexpr double kSearchSec = 0.010;  // cuánto puede correrse cada bloque para empalmar bien
constexpr int kDecim = 4;             // la búsqueda gruesa trabaja con 1 punto cada 4 frames
}  // namespace

void Wsola::Init(int channels, int sampleRate) {
    ch_ = channels;
    frameLen_ = std::max(64, int(sampleRate * kFrameSec)) & ~1;  // par, para que hop_ sea exacto
    hop_ = frameLen_ / 2;
    search_ = std::max(kDecim * 2, int(sampleRate * kSearchSec));
    // Hann "periódica": con salto N/2 las ventanas suman exactamente 1, sin cambiar el volumen.
    window_.resize(frameLen_);
    for (int n = 0; n < frameLen_; ++n)
        window_[n] = float(0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * n / frameLen_));
    acc_.assign(size_t(frameLen_) * ch_, 0.f);
    speed_ = 1.0;
    Clear();
}

void Wsola::Clear() {
    in_.clear();
    head_ = 0;
    inStart_ = 0;
    ready_.clear();
    readyPos_ = 0;
    std::fill(acc_.begin(), acc_.end(), 0.f);
    restart_ = true;
}

void Wsola::SetSpeed(double speed) {
    if (speed == speed_) return;
    const bool wasDirect = speed_ == 1.0;
    speed_ = speed;
    if (speed == 1.0) {
        // Al volver a 1.0x se sigue justo donde termina el último bloque entregado,
        // para no repetir ni saltear audio.
        if (!restart_ && prevPos_ + hop_ > inStart_) Drop(prevPos_ + hop_ - inStart_);
        std::fill(acc_.begin(), acc_.end(), 0.f);
        restart_ = true;
    } else if (wasDirect) {
        restart_ = true;
    }
}

void Wsola::Push(const float* frames, size_t count) {
    in_.insert(in_.end(), frames, frames + count * ch_);
}

size_t Wsola::Pull(float* out, size_t maxFrames) {
    size_t got = 0;
    while (got < maxFrames) {
        const size_t avail = ready_.size() / ch_ - readyPos_;
        if (avail) {
            const size_t n = std::min(avail, maxFrames - got);
            std::memcpy(out + got * ch_, ready_.data() + readyPos_ * ch_, n * ch_ * sizeof(float));
            readyPos_ += n;
            got += n;
            continue;
        }
        if (speed_ == 1.0) {
            const size_t n = std::min(maxFrames - got, InFrames());
            if (!n) break;
            std::memcpy(out + got * ch_, In(), n * ch_ * sizeof(float));
            Drop(int64_t(n));
            got += n;
            continue;
        }
        if (!Produce()) break;
    }
    return got;
}

// Descartar solo avanza head_; la memoria se compacta cuando lo descartado supera la mitad.
// (Borrar desde el principio de un vector en cada bloque se vuelve lento con mucha entrada.)
void Wsola::Drop(int64_t frames) {
    const size_t n = size_t(std::min<int64_t>(frames, int64_t(InFrames())));
    head_ += n * ch_;
    inStart_ += int64_t(n);
    if (head_ > in_.size() / 2) {
        in_.erase(in_.begin(), in_.begin() + head_);
        head_ = 0;
    }
}

// Arma un bloque nuevo y deja hop_ frames listos en ready_. Devuelve false si falta entrada.
bool Wsola::Produce() {
    if (restart_) {
        nominal_ = double(inStart_);
        first_ = true;
        restart_ = false;
        std::fill(acc_.begin(), acc_.end(), 0.f);
    }
    const int64_t nominal = llround(nominal_);
    const int64_t end = inStart_ + int64_t(InFrames());
    int64_t pos;
    if (first_) {
        pos = std::max(nominal, inStart_);
        if (pos + frameLen_ > end) return false;
    } else {
        const int64_t lo = std::max(nominal - search_, inStart_);
        const int64_t hi = nominal + search_;
        if (hi + frameLen_ > end || prevPos_ + frameLen_ > end) return false;
        pos = BestMatch(lo, hi, nominal);
    }

    // Fundido: se suma el bloque con ventana sobre lo que quedó del anterior.
    const float* x = In() + size_t(pos - inStart_) * ch_;
    for (int n = 0; n < frameLen_; ++n)
        for (int k = 0; k < ch_; ++k) acc_[size_t(n) * ch_ + k] += x[size_t(n) * ch_ + k] * window_[n];

    // La primera mitad ya está completa: se entrega y el resto se corre al principio.
    const size_t half = size_t(hop_) * ch_;
    ready_.assign(acc_.begin(), acc_.begin() + half);
    readyPos_ = 0;
    std::memmove(acc_.data(), acc_.data() + half, (acc_.size() - half) * sizeof(float));
    std::fill(acc_.begin() + (acc_.size() - half), acc_.end(), 0.f);

    prevPos_ = pos;
    nominal_ += hop_ * speed_;  // a 2.0x se avanza el doble en la entrada que en la salida
    first_ = false;

    // Solo hace falta conservar la continuación del bloque usado y la zona de búsqueda siguiente.
    const int64_t keep = std::min(prevPos_ + hop_, llround(nominal_) - search_);
    if (keep > inStart_) Drop(keep - inStart_);
    return true;
}

// Correlación normalizada, a resolución completa, entre la continuación natural del bloque
// anterior (target) y el candidato que empieza en pos.
double Wsola::Score(const float* target, int64_t pos) const {
    const float* c = In() + size_t(pos - inStart_) * ch_;
    double dot = 0, energy = 1e-9;
    for (int n = 0; n < hop_; ++n) {
        float a = 0, b = 0;
        for (int k = 0; k < ch_; ++k) {
            a += target[n * ch_ + k];
            b += c[n * ch_ + k];
        }
        dot += double(a) * b;
        energy += double(b) * b;
    }
    return dot / std::sqrt(energy);
}

// Busca en [lo, hi] dónde empezar el próximo bloque.
// 1) Pasada gruesa sobre copias mono que promedian de a kDecim frames: barata, y al promediar
//    (en vez de tomar 1 de cada 4) no se confunden los agudos, que era lo que sonaba "metálico".
// 2) Ajuste fino a resolución completa alrededor del mejor punto grueso.
int64_t Wsola::BestMatch(int64_t lo, int64_t hi, int64_t nominal) {
    const float* target = In() + size_t(prevPos_ + hop_ - inStart_) * ch_;
    auto blockSum = [this](const float* p) {
        float s = 0;
        for (int i = 0; i < kDecim * ch_; ++i) s += p[i];
        return s;
    };

    const int len = hop_ / kDecim;                       // largo de la comparación (reducido)
    const int count = int((hi - lo) / kDecim) + 1 + len;  // puntos reducidos de la zona de búsqueda
    tgtLow_.resize(len);
    srcLow_.resize(count);
    for (int j = 0; j < len; ++j) tgtLow_[j] = blockSum(target + size_t(j) * kDecim * ch_);
    const float* zone = In() + size_t(lo - inStart_) * ch_;
    for (int j = 0; j < count; ++j) srcLow_[j] = blockSum(zone + size_t(j) * kDecim * ch_);

    int64_t best = std::clamp(nominal, lo, hi);
    double bestScore = -1e300;
    for (int i = 0; i + len <= count; ++i) {
        double dot = 0, energy = 1e-9;
        for (int j = 0; j < len; ++j) {
            dot += double(tgtLow_[j]) * srcLow_[i + j];
            energy += double(srcLow_[i + j]) * srcLow_[i + j];
        }
        const double s = dot / std::sqrt(energy);
        if (s > bestScore) {
            bestScore = s;
            best = std::min(hi, lo + int64_t(i) * kDecim);
        }
    }

    const int64_t coarse = best;
    bestScore = Score(target, coarse);
    for (int64_t p = std::max(lo, coarse - kDecim + 1); p <= std::min(hi, coarse + kDecim - 1); ++p) {
        const double s = Score(target, p);
        if (s > bestScore) {
            bestScore = s;
            best = p;
        }
    }
    return best;
}
