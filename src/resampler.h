#pragma once
#include <cstddef>
#include <vector>

// Cambia la frecuencia de un audio mono por trozos (streaming), con un filtro sinc con
// ventana de Blackman. Parakeet necesita 16 kHz y no remuestrea solo (Claude.md, "Transcripción").
// Al bajar la frecuencia, el filtro corta un poco antes de la nueva Nyquist para no
// generar aliasing.
class Resampler {
public:
    void Init(int inRate, int outRate);
    // Agrega a out las muestras de salida que ya se pueden calcular con lo recibido.
    void Process(const float* in, size_t n, std::vector<float>& out);
    // Fin del audio: calcula las últimas muestras (completa con silencio).
    void Flush(std::vector<float>& out);

private:
    float Kernel(double x) const;  // filtro en x muestras de entrada desde el centro
    void Produce(std::vector<float>& out, bool flushing);

    bool passthrough_ = false;
    double step_ = 1;    // muestras de entrada por muestra de salida
    double cutoff_ = 1;  // frecuencia de corte, en fracción de la Nyquist de entrada
    double half_ = 0;    // mitad del largo del filtro, en muestras de entrada
    std::vector<float> table_;  // filtro muestreado cada 1/kPhases de muestra (solo x >= 0)
    std::vector<float> buf_;    // entrada pendiente; buf_[0] es la muestra número base_
    long long base_ = 0;
    long long received_ = 0;  // muestras de entrada recibidas en total
    long long produced_ = 0;  // muestras de salida entregadas en total
};
