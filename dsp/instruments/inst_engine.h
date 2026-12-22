#pragma once
// Motor de un instrumento: lo que InstrumentProcessor llama para los tipos nuevos. Uso interno de dsp/instruments
// (la interfaz y el renderizador solo conocen InstrumentProcessor).
//
// Contrato:
//  - process() SUMA en L/R y da lo mismo se parta el bloque como se parta (el control de cada voz cuenta desde el
//    inicio de la nota). Asi el directo y la exportacion coinciden muestra a muestra.
//  - La nota-off cae en su muestra exacta.
//  - Quitarle la voz a una nota no chasquea: el salto se deshace en unos milisegundos.
#include <memory>

#include "dsp/instruments/inst_dsp.h"
#include "dsp/instruments/instrument.h"

namespace surge::inst {

struct NoteEvent {
    int pitch = 60;
    float vel = 0.8f;
    bool live = false;
    int64_t start = 0;    // posicion absoluta en la linea temporal
    int64_t end = 0;      // INT64_MAX si es en vivo
    int64_t elapsed = 0;  // mayor que 0: se entra a mitad de la nota (tras un salto)
    uint32_t seed = 1;
};

class InstEngine {
public:
    explicit InstEngine(int sampleRate) : sr_(float(sampleRate)) {}
    virtual ~InstEngine() = default;
    InstEngine(const InstEngine&) = delete;
    InstEngine& operator=(const InstEngine&) = delete;

    virtual void start(const NoteEvent& e, const InstParams& p) = 0;
    virtual void releaseLive(int pitch) = 0;  // -1: todas las del teclado
    virtual void releaseTimeline() = 0;       // salto de posicion o parada
    virtual void reset() = 0;                 // corta en seco las de la linea temporal
    virtual void process(int64_t pos, int from, int to, const InstParams& p, float* L, float* R) = 0;
    virtual int voices() const = 0;           // voces sonando (y 1 mas mientras quede cola de los efectos propios)

protected:
    const float sr_;
};

struct VoiceBase {
    bool on = false, live = false, released = false;
    int pitch = 60;
    float vel = 0.8f;
    int64_t start = 0, end = 0;
    int64_t t = 0;        // muestras desde el inicio de la nota
    uint32_t seed = 1, age = 0;
    float level = 0.0f;   // nivel aproximado: a quien se le quita la voz si no quedan
    float lastL = 0.0f, lastR = 0.0f;
};

// Reparto de voces comun a los instrumentos polifonicos. D pone:
//   void begin(V&, const NoteEvent&, const InstParams&)     empieza la nota
//   void drop(V&, const InstParams&)                        nota-off
//   int  run(V&, int n, const InstParams&, float* l, float* r)  suma n muestras; devuelve cuantas ha sonado
//   void configure(const InstParams&)                       cambio de parametros (nada caro por muestra)
//   void post(int64_t pos, int n, const InstParams&, float* l, float* r)  efectos propios sobre la suma
//   static constexpr float kPostTailMs                      cola de post() tras la ultima voz
//   static constexpr bool kSameKeyCuts                      repetir una nota apaga la anterior
template <class D, class V, int N>
class PolyEngine : public InstEngine {
public:
    using InstEngine::InstEngine;

    void start(const NoteEvent& e, const InstParams& p) override {
        sync(p);
        if constexpr (D::kSameKeyCuts)
            for (V& v : v_)
                if (v.on && v.pitch == e.pitch) silence(v);
        V& v = pick();
        if (v.on) silence(v);
        VoiceBase& b = v;
        b = VoiceBase{};
        b.on = true;
        b.live = e.live;
        b.pitch = e.pitch;
        b.vel = std::clamp(e.vel, 0.0f, 1.0f);
        b.start = e.start;
        b.end = e.end;
        b.t = e.elapsed;
        b.seed = e.seed;
        b.age = ++age_;
        self().begin(v, e, p);
    }
    void releaseLive(int pitch) override {
        for (V& v : v_)
            if (v.on && v.live && !v.released && (pitch < 0 || v.pitch == pitch)) off(v);
    }
    void releaseTimeline() override {
        for (V& v : v_)
            if (v.on && !v.live && !v.released) off(v);
    }
    void reset() override {
        for (V& v : v_)
            if (!v.live) v.on = false;
        fixL_ = fixR_ = 0.0f;
    }
    int voices() const override {
        int n = 0;
        for (const V& v : v_) n += v.on ? 1 : 0;
        return n > 0 ? n : (quietAt_ > clock_ ? 1 : 0);
    }
    void process(int64_t pos, int from, int to, const InstParams& p, float* L, float* R) override {
        sync(p);
        const int64_t tail = int64_t(D::kPostTailMs * 0.001f * sr_) + 1;
        int i = from;
        while (i < to) {
            int m = std::min(to - i, kChunk);
            bool any = false;
            for (const V& v : v_) any = any || v.on;
            if (!any) {
                if (clock_ >= quietAt_) return;
                m = int(std::min<int64_t>(m, quietAt_ - clock_));
            }
            float l[kChunk] = {}, r[kChunk] = {};
            for (V& v : v_) {
                if (!v.on) continue;
                const int used = voice(v, pos + i, m, p, l, r);
                quietAt_ = std::max(quietAt_, clock_ + used + tail);
            }
            for (int k = 0; k < m; ++k) {
                l[k] += fixL_;
                r[k] += fixR_;
                fixL_ *= fixK_;
                fixR_ *= fixK_;
            }
            self().post(pos + i, m, p, l, r);
            for (int k = 0; k < m; ++k) {
                L[i + k] += l[k];
                R[i + k] += r[k];
            }
            clock_ += m;
            i += m;
            if (clock_ >= quietAt_) fixL_ = fixR_ = 0.0f;
        }
    }

protected:
    V v_[N];

    D& self() { return static_cast<D&>(*this); }
    void off(V& v) {
        v.released = true;
        self().drop(v, last_);
    }
    // Corta la voz: el escalon que deja se funde en unos 3 ms.
    void silence(V& v) {
        fixL_ += v.lastL;
        fixR_ += v.lastR;
        v.on = false;
    }

private:
    int voice(V& v, int64_t pos, int m, const InstParams& p, float* l, float* r) {
        int a = 0;
        if (!v.live && !v.released) {
            const int64_t rel = v.end - pos;
            if (rel <= 0) {
                off(v);
            } else if (rel < m) {
                a = runKeep(v, int(rel), p, l, r);
                if (!v.on) return a;
                off(v);
            }
        }
        return a + (v.on ? runKeep(v, m - a, p, l + a, r + a) : 0);
    }
    // Ejecuta la voz en un buffer aparte para poder recordar su ultima muestra.
    int runKeep(V& v, int n, const InstParams& p, float* l, float* r) {
        float a[kChunk] = {}, b[kChunk] = {};
        const int used = self().run(v, n, p, a, b);
        for (int k = 0; k < n; ++k) {
            l[k] += a[k];
            r[k] += b[k];
        }
        v.lastL = a[n - 1];
        v.lastR = b[n - 1];
        return used;
    }
    V& pick() {
        for (V& v : v_)
            if (!v.on) return v;
        V* best = nullptr;
        for (V& v : v_)
            if (v.released && (!best || v.level < best->level)) best = &v;
        if (!best)
            for (V& v : v_)
                if (!best || v.age < best->age) best = &v;
        return *best;
    }
    void sync(const InstParams& p) {
        if (ready_ && p == last_) return;
        last_ = p;
        ready_ = true;
        self().configure(p);
    }

    InstParams last_{};
    bool ready_ = false;
    uint32_t age_ = 0;
    int64_t clock_ = 0, quietAt_ = 0;
    float fixL_ = 0.0f, fixR_ = 0.0f;
    const float fixK_ = std::exp(-1.0f / (0.0012f * sr_));
};

// Ficha y preajustes de cada tipo nuevo, y su motor.
struct EngineEntry {
    const InstrumentInfo& info;
    const std::vector<InstrumentPreset>& presets;
};
EngineEntry bass808Entry();
EngineEntry kitEntry();
EngineEntry keysEntry();
EngineEntry pianoEntry();
EngineEntry pluckedEntry();
EngineEntry ensembleEntry();
EngineEntry windEntry();
EngineEntry leadEntry();
EngineEntry fxEntry();
std::unique_ptr<InstEngine> makeBass808(int sr);
std::unique_ptr<InstEngine> makeKit(int sr);
std::unique_ptr<InstEngine> makeKeys(int sr);
std::unique_ptr<InstEngine> makePiano(int sr);
std::unique_ptr<InstEngine> makePlucked(int sr);
std::unique_ptr<InstEngine> makeEnsemble(int sr);
std::unique_ptr<InstEngine> makeWind(int sr);
std::unique_ptr<InstEngine> makeLead(int sr);
std::unique_ptr<InstEngine> makeFx(int sr);

// Cola tras soltar una nota (segundos).
double engineTailSeconds(InstrumentType t, const InstParams& p);

// Constructores cortos de fichas de parametros.
FxParamInfo par(const char* key, const char* name, const char* unit, float mn, float mx, float def,
                FxScale sc = FxScale::Linear);
FxParamInfo choice(const char* key, const char* name, const char* const* names, int count, int def = 0);
// Preajuste a partir de los valores por defecto cambiando solo los que se dan (por clave).
InstrumentPreset preset(const InstrumentInfo& info, const char* key, const char* name,
                        std::initializer_list<std::pair<const char*, float>> v);
// Nombre de la pieza de una nota en los tipos que son un mapa ("" si no suena).
const char* kitNoteName(int pitch);
const char* fxNoteName(int pitch);

}  // namespace surge::inst
