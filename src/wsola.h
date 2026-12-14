#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

// WSOLA (Waveform Similarity Overlap-Add): cambia la velocidad del audio sin cambiar el tono.
//
// Idea: se toman bloques de 30 ms del audio original y se pegan uno tras otro con un fundido
// (ventana Hann al 50 %). Para ir más rápido se saltea audio entre bloque y bloque; para ir más
// lento se repite. Cada bloque se elige dentro de +-10 ms de su posición "ideal", en el punto
// donde la forma de onda mejor continúa al bloque anterior, así no se oyen cortes ni ecos.
// Como cada bloque se copia sin estirar, el tono queda igual.
//
// A 1.0x el audio pasa sin tocar (sin pérdida y casi sin CPU).
//
// Uso: Init() con el formato, Push() con audio decodificado y Pull() para sacar audio listo.
// Audio en float intercalado (L R L R ...). Sin hilos: lo usa solo el hilo de audio.
class Wsola {
public:
    void Init(int channels, int sampleRate);
    void Clear();                                  // tras un salto: descarta todo lo pendiente
    void SetSpeed(double speed);                   // 0.5 a 2.0
    void Push(const float* frames, size_t count);  // agrega audio de entrada
    size_t Pull(float* out, size_t maxFrames);     // frames escritos; menos de maxFrames = falta entrada

private:
    const float* In() const { return in_.data() + head_; }
    size_t InFrames() const { return (in_.size() - head_) / ch_; }
    void Drop(int64_t frames);
    bool Produce();
    int64_t BestMatch(int64_t lo, int64_t hi, int64_t nominal);
    double Score(const float* target, int64_t pos) const;

    int ch_ = 1;
    int frameLen_ = 0;  // N: largo del bloque (30 ms)
    int hop_ = 0;       // salto de salida, N/2
    int search_ = 0;    // margen de búsqueda (10 ms)
    double speed_ = 1.0;

    // Posiciones en frames absolutos del audio de entrada desde el último Clear().
    double nominal_ = 0;      // dónde "debería" empezar el próximo bloque
    int64_t prevPos_ = 0;     // dónde empezó el último bloque usado
    int64_t inStart_ = 0;     // posición absoluta de In()[0]
    bool first_ = true;       // el próximo bloque no tiene anterior con quién empalmar
    bool restart_ = true;     // reubicar posiciones antes del próximo bloque

    std::vector<float> window_;
    std::vector<float> in_;     // entrada pendiente; lo válido empieza en head_
    size_t head_ = 0;
    std::vector<float> acc_;    // suma con fundido de los bloques (N frames)
    std::vector<float> ready_;  // salida lista para entregar
    size_t readyPos_ = 0;
    std::vector<float> tgtLow_, srcLow_;  // copias mono reducidas para la búsqueda gruesa
};
