#include "resampler.h"

#include <algorithm>
#include <cmath>

namespace {
const double kPi = 3.14159265358979323846;
const int kPhases = 256;     // resolución de la tabla; entre fases se interpola linealmente
const double kZeros = 24;    // cruces por cero a cada lado: más = transición más angosta y más CPU
const double kMargin = 0.9;  // el corte queda al 90 % de la Nyquist más baja
}  // namespace

void Resampler::Init(int inRate, int outRate) {
    passthrough_ = inRate == outRate;
    step_ = double(inRate) / outRate;
    cutoff_ = std::min(1.0, double(outRate) / inRate) * kMargin;
    half_ = kZeros / cutoff_;
    // h(x) = c·sinc(c·x)·blackman(x / half): pasa-bajos ideal recortado. Su suma es ~1, así
    // que el volumen no cambia.
    const size_t n = size_t(std::ceil(half_ * kPhases)) + 2;
    table_.assign(n, 0.0f);
    for (size_t i = 0; i < n; ++i) {
        const double x = double(i) / kPhases;
        if (x >= half_) break;
        const double t = cutoff_ * x;
        const double sinc = t == 0 ? 1 : std::sin(kPi * t) / (kPi * t);
        const double u = x / half_;
        const double w = 0.42 + 0.5 * std::cos(kPi * u) + 0.08 * std::cos(2 * kPi * u);
        table_[i] = float(cutoff_ * sinc * w);
    }
    buf_.clear();
    base_ = received_ = produced_ = 0;
}

float Resampler::Kernel(double x) const {
    const double p = std::fabs(x) * kPhases;
    const size_t i = size_t(p);
    if (i + 1 >= table_.size()) return 0;
    const float f = float(p - double(i));
    return table_[i] + (table_[i + 1] - table_[i]) * f;
}

void Resampler::Process(const float* in, size_t n, std::vector<float>& out) {
    if (passthrough_) {
        out.insert(out.end(), in, in + n);
        return;
    }
    buf_.insert(buf_.end(), in, in + n);
    received_ += (long long)(n);
    Produce(out, false);
}

void Resampler::Flush(std::vector<float>& out) {
    if (!passthrough_) Produce(out, true);
}

void Resampler::Produce(std::vector<float>& out, bool flushing) {
    const long long end = base_ + (long long)(buf_.size());
    for (;;) {
        // Posición de la salida en muestras de entrada. Se calcula desde el total producido
        // (no sumando step_) para que el error no se acumule en audios de horas.
        const double t = double(produced_) * step_;
        if (flushing ? t >= double(received_) : std::floor(t + half_) >= double(end)) break;
        const long long first = std::max(base_, (long long)(std::ceil(t - half_)));
        const long long last = std::min(end - 1, (long long)(std::floor(t + half_)));
        float acc = 0;  // fuera del rango (antes del inicio o después del final) cuenta como silencio
        for (long long j = first; j <= last; ++j) acc += buf_[size_t(j - base_)] * Kernel(t - double(j));
        out.push_back(acc);
        ++produced_;
    }
    // Lo que ya no va a usar ninguna salida futura se descarta. Se compacta de a bloques:
    // borrar del principio del vector en cada llamada sería cuadrático.
    const long long keep = (long long)(std::floor(double(produced_) * step_ - half_)) - 1;
    if (keep - base_ > 65536) {
        const size_t drop = size_t(keep - base_);
        buf_.erase(buf_.begin(), buf_.begin() + (long long)(drop));
        base_ += (long long)(drop);
    }
}
