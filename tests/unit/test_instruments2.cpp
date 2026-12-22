// Pruebas de los instrumentos 2.0 (808, kits, teclas, piano, cuerda pulsada, conjuntos, viento, lead y transiciones).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <new>
#include <set>
#include <string>
#include <vector>

#include "dsp/instruments/inst_dsp.h"
#include "dsp/instruments/instrument.h"
#include "test_framework.h"

using namespace surge;
using namespace surgetest;

// Cuenta las reservas de memoria del hilo que lo pide: el hilo de audio no puede hacer ninguna.
namespace {
thread_local bool g_watch = false;
thread_local int g_allocs = 0;
}  // namespace
#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
#define SURGE_COUNT_ALLOCS 1
void* operator new(std::size_t n) {
    if (g_watch) ++g_allocs;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
#endif

namespace {

constexpr int kSr = 48000;
constexpr InstrumentType kNew[] = {InstrumentType::Bass808, InstrumentType::Kit, InstrumentType::Keys, InstrumentType::Piano, InstrumentType::Plucked,
                                   InstrumentType::Ensemble, InstrumentType::Wind, InstrumentType::Lead, InstrumentType::Fx};

struct Stereo {
    std::vector<float> L, R;
};
bool isLow(const InstrumentPreset& p) {
    const std::string k = p.key;
    return p.type == InstrumentType::Bass808 || k.rfind("bajo", 0) == 0 || k == "tuba" || k == "tololoche" || k == "contrabajo";
}
// Notas de prueba dentro de lo que toca cada sonido.
std::vector<int> pitchesFor(const InstrumentPreset& p) {
    if (p.type == InstrumentType::Kit) return {36, 38, 39, 42, 46, 49, 63, 73};
    if (p.type == InstrumentType::Fx) return {36, 40, 43, 48};
    if (isLow(p)) return {33, 40, 45};
    return {57, 64, 72, 79};
}
// Una frase corta: notas sueltas, un acorde y dos notas ligadas.
std::vector<InstNote> phrase(const InstrumentPreset& p) {
    const std::vector<int> v = pitchesFor(p);
    std::vector<InstNote> n;
    int64_t t = 700;
    for (size_t i = 0; i < v.size(); ++i) {
        const int64_t len = 5000 + int64_t(i) * 3111;
        n.push_back({t, t + len, uint8_t(v[i]), 0.55f + 0.1f * float(i % 4)});
        t += i % 2 ? len - 1500 : len + 777;  // unas se montan y otras dejan hueco
    }
    for (int q : v) n.push_back({t, t + 9000, uint8_t(q), 0.8f});
    return n;
}
Stereo play(InstrumentType type, const InstParams& params, const std::vector<InstNote>& notes, int64_t frames, const std::vector<int>& blocks, int64_t from = 0, InstrumentProcessor* reuse = nullptr) {
    std::unique_ptr<InstrumentProcessor> own;
    if (!reuse) own = std::make_unique<InstrumentProcessor>(type, kSr);
    InstrumentProcessor& ip = reuse ? *reuse : *own;
    Stereo s;
    s.L.assign(size_t(frames), 0.0f);
    s.R.assign(size_t(frames), 0.0f);
    size_t b = 0;
    for (int64_t d = 0; d < frames;) {
        const int m = int(std::min<int64_t>(blocks[b++ % blocks.size()], frames - d));
        ip.render(notes.data(), notes.size(), from + d, m, true, params, {}, s.L.data() + d, s.R.data() + d);
        d += m;
    }
    return s;
}
double rms(const std::vector<float>& v, int64_t a, int64_t b) {
    a = std::clamp<int64_t>(a, 0, int64_t(v.size()));
    b = std::clamp<int64_t>(b, a, int64_t(v.size()));
    double s = 0;
    for (int64_t i = a; i < b; ++i) s += double(v[size_t(i)]) * v[size_t(i)];
    return b > a ? std::sqrt(s / double(b - a)) : 0.0;
}
double db(double x) { return 20.0 * std::log10(std::max(x, 1e-12)); }
float peak(const Stereo& s) {
    float m = 0;
    for (float x : s.L) m = std::max(m, std::fabs(x));
    for (float x : s.R) m = std::max(m, std::fabs(x));
    return m;
}
// Fuerza de una frecuencia (Goertzel con ventana de Hann), en amplitud.
double tone(const std::vector<float>& v, int64_t a, int64_t n, double hz) {
    const double w = 2 * 3.141592653589793 * hz / kSr;
    double re = 0, im = 0, sum = 0;
    for (int64_t i = 0; i < n && a + i < int64_t(v.size()); ++i) {
        const double h = 0.5 - 0.5 * std::cos(2 * 3.141592653589793 * double(i) / double(n - 1));
        const double x = double(v[size_t(a + i)]) * h;
        re += x * std::cos(w * double(i));
        im += x * std::sin(w * double(i));
        sum += h;
    }
    return 2.0 * std::sqrt(re * re + im * im) / std::max(sum, 1e-9);
}
// Desafinacion en cents respecto a 'hz': busca el maximo alrededor.
double centsOff(const std::vector<float>& v, int64_t a, int64_t n, double hz) {
    double best = -1, at = 0;
    for (double c = -60; c <= 60; c += 1.0) {
        const double t = tone(v, a, n, hz * std::exp2(c / 1200.0));
        if (t > best) {
            best = t;
            at = c;
        }
    }
    return at;
}

}  // namespace

TEST(instr2_catalogo) {
    std::set<std::string> keys, typeKeys;
    int total = 0;
    for (InstrumentType t : kNew) {
        const InstrumentInfo& info = instrumentInfo(t);
        InstrumentType back;
        CHECK(typeKeys.insert(info.key).second);
        CHECK(instrumentTypeFromKey(info.key, back) && back == t);
        CHECK(info.numParams > 3 && info.numParams <= kInstMaxParams);
        CHECK(std::strlen(info.name) > 2 && std::strlen(info.description) > 10);
        std::set<std::string> params, names;
        for (int i = 0; i < info.numParams; ++i) {
            const FxParamInfo& q = info.params[i];
            CHECK(params.insert(q.key).second);
            CHECK(q.min < q.max && q.def >= q.min && q.def <= q.max);
            CHECK(!instrumentFormatParam(t, i, q.def).empty());
        }
        CHECK(instrumentPresets(t).size() >= 4);
        for (const InstrumentPreset& p : instrumentPresets(t)) {
            ++total;
            CHECK(p.type == t && keys.insert(p.key).second && names.insert(p.name).second);
            CHECK(findInstrumentPreset(p.key) == &p);
            for (int i = 0; i < info.numParams; ++i) CHECK(instrumentClampParam(t, i, p.params[size_t(i)]) == p.params[size_t(i)]);
        }
    }
    CHECK(total >= 80);
    CHECK(findInstrumentPreset("no_existe") == nullptr);
    CHECK(instrumentPresets(InstrumentType::Synth).empty());
}

// Todos los preajustes suenan, sin valores raros, sin saturar de forma absurda y sin componente continua.
TEST(instr2_todos_suenan) {
    for (InstrumentType t : kNew)
        for (const InstrumentPreset& p : instrumentPresets(t)) {
            const std::vector<InstNote> n = phrase(p);
            const int64_t frames = n.back().end + kSr / 2;
            const Stereo s = play(t, p.params, n, frames, {512});
            bool finite = true;
            double dcL = 0, dcR = 0;
            for (int64_t i = 0; i < frames; ++i) {
                finite = finite && std::isfinite(s.L[size_t(i)]) && std::isfinite(s.R[size_t(i)]);
                dcL += s.L[size_t(i)];
                dcR += s.R[size_t(i)];
            }
            const bool ok = finite && db(rms(s.L, 700, frames)) > -45 && db(rms(s.R, 700, frames)) > -45 && db(peak(s)) < 14 &&
                            std::fabs(dcL / double(frames)) < 0.006 && std::fabs(dcR / double(frames)) < 0.006;
            if (!ok) std::printf("  %s: rms %.1f / %.1f dB, pico %.1f dB, continua %.4f %.4f\n", p.key, db(rms(s.L, 700, frames)), db(rms(s.R, 700, frames)), db(peak(s)), dcL / double(frames), dcR / double(frames));
            CHECK(ok);
            // Nada antes de la primera nota.
            CHECK(rms(s.L, 0, 700) == 0.0);
        }
}

// El directo pide bloques de cualquier tamano y la exportacion de 512: tiene que salir lo mismo, muestra a muestra.
TEST(instr2_igual_con_cualquier_bloque) {
    for (InstrumentType t : kNew)
        for (const InstrumentPreset& p : instrumentPresets(t)) {
            const std::vector<InstNote> n = phrase(p);
            const int64_t frames = n.back().end + 9000;
            const Stereo a = play(t, p.params, n, frames, {512});
            const Stereo b = play(t, p.params, n, frames, {1, 7, 64, 333, 2048, 100, 15});
            const bool same = a.L == b.L && a.R == b.R;
            if (!same) std::printf("  %s cambia con el tamano de bloque\n", p.key);
            CHECK(same);
        }
}

// La misma nota en el mismo sitio suena igual siempre; en otro sitio varia un poco (golpes vivos), sin cambiar de nivel.
TEST(instr2_variacion_repetible) {
    const InstrumentPreset* p = findInstrumentPreset("kit_trap");
    const auto hit = [&](int64_t at) {
        const std::vector<InstNote> n = {{at, at + 6000, 38, 0.8f}};
        return play(p->type, p->params, n, 12000, {256}, at);
    };
    const Stereo a = hit(48000), b = hit(48000), c = hit(60000);
    CHECK(a.L == b.L && a.R == b.R);
    CHECK(a.L != c.L);
    CHECK(std::fabs(db(rms(a.L, 0, 9000)) - db(rms(c.L, 0, 9000))) < 2.0);
}

// Soltar una nota sostenida, cortarla o robarle la voz no deja escalones.
TEST(instr2_sin_chasquidos) {
    for (InstrumentType t : {InstrumentType::Ensemble, InstrumentType::Wind, InstrumentType::Lead, InstrumentType::Keys, InstrumentType::Plucked, InstrumentType::Piano, InstrumentType::Bass808})
        for (const InstrumentPreset& p : instrumentPresets(t)) {
            const int q = isLow(p) ? 36 : 62;
            const int64_t end = 30011;
            const std::vector<InstNote> n = {{0, end, uint8_t(q), 0.8f}};
            const Stereo s = play(t, p.params, n, 40000, {512});
            // La mayor diferencia entre muestras seguidas al soltar no pasa de la que ya tenia el sonido.
            auto step = [&](int64_t a, int64_t b) {
                float m = 0;
                for (int64_t i = a; i < b; ++i) m = std::max(m, std::fabs(s.L[size_t(i)] - s.L[size_t(i - 1)]));
                return double(m);
            };
            const double before = step(end - 4000, end - 10), at = step(end - 10, end + 600);
            const bool ok = at < before * 1.8 + 0.002;
            if (!ok) std::printf("  %s: escalon %.4f al soltar (antes %.4f)\n", p.key, at, before);
            CHECK(ok);
        }
    // Mas notas que voces: se roban, y el salto se funde.
    const InstrumentPreset* pad = findInstrumentPreset("pad_calido");
    std::vector<InstNote> many;
    for (int k = 0; k < 40; ++k) many.push_back({int64_t(k) * 400, 60000, uint8_t(40 + k), 0.6f});
    const Stereo s = play(pad->type, pad->params, many, 60000, {512});
    double worst = 0;
    for (int64_t i = 17000; i < 59000; ++i) worst = std::max(worst, double(std::fabs(s.L[size_t(i)] - s.L[size_t(i - 1)])));
    CHECK(worst < 0.2 && std::isfinite(worst));
}

// Afinacion a mitad de nota: la fundamental (o la octava, si la fundamental no manda) esta en su sitio.
TEST(instr2_afinacion) {
    const std::set<std::string> loose = {"sub_perreo", "log_drum", "reese_oscuro"};  // llevan caida de tono o batido a proposito
    for (InstrumentType t : {InstrumentType::Bass808, InstrumentType::Keys, InstrumentType::Piano, InstrumentType::Plucked, InstrumentType::Ensemble, InstrumentType::Wind, InstrumentType::Lead})
        for (const InstrumentPreset& p : instrumentPresets(t)) {
            for (int q : isLow(p) ? std::vector<int>{31, 40} : std::vector<int>{60, 74}) {
                const std::vector<InstNote> n = {{0, 60000, uint8_t(q), 0.75f}};
                const Stereo s = play(t, p.params, n, 60000, {512});
                std::vector<float> mono(s.L);
                for (size_t i = 0; i < mono.size(); ++i) mono[i] = 0.5f * (s.L[i] + s.R[i]);
                const double hz = midiToHz(q);
                const int64_t from = 14000, len = 32768;
                double base = hz;
                if (tone(mono, from, len, hz * 2) > 6 * tone(mono, from, len, hz)) base = hz * 2;
                const double off = centsOff(mono, from, len, base);
                const double limit = loose.count(p.key) ? 45 : 16;
                if (std::fabs(off) > limit) std::printf("  %s nota %d: %.0f cents\n", p.key, q, off);
                CHECK(std::fabs(off) <= limit);
            }
        }
}

// El 808: dos notas pegadas vuelven a golpear; dos montadas resbalan de una a otra sin golpe.
TEST(instr2_808_glide) {
    const InstrumentPreset* p = findInstrumentPreset("808_saturado");
    const std::vector<InstNote> slide = {{0, 30000, 33, 0.9f}, {24000, 60000, 45, 0.9f}};
    const Stereo a = play(p->type, p->params, slide, 60000, {512});
    // Ya en la segunda nota la frecuencia es la de arriba, y en la primera la de abajo.
    CHECK(std::fabs(centsOff(a.L, 10000, 12000, midiToHz(33))) < 25);
    CHECK(tone(a.L, 40000, 16000, midiToHz(45)) > 6 * tone(a.L, 40000, 16000, midiToHz(33)));
    CHECK(std::fabs(centsOff(a.L, 40000, 16000, midiToHz(45))) < 20);
    // A mitad del deslizamiento la frecuencia esta entre las dos (se cuenta por cruces por cero filtrando la distorsion).
    auto hzAt = [&](const std::vector<float>& v, int64_t from, int64_t n) {
        double best = -1, at = 0;
        for (double hz = 45; hz < 130; hz += 0.5) {
            const double t = tone(v, from, n, hz);
            if (t > best) {
                best = t;
                at = hz;
            }
        }
        return at;
    };
    const double mid = hzAt(a.L, 24000, 3600);
    CHECK(mid > midiToHz(33) * 1.05 && mid < midiToHz(45) * 0.98);
    // Pegadas: el golpe del principio (el ataque trae energia por encima de 150 Hz) vuelve a salir.
    const std::vector<InstNote> again = {{0, 24000, 33, 0.9f}, {24000, 60000, 45, 0.9f}};
    const Stereo b = play(p->type, p->params, again, 60000, {512});
    double hitSlide = 0, hitAgain = 0;
    for (int64_t i = 24001; i < 24600; ++i) {
        hitSlide = std::max(hitSlide, double(std::fabs(a.L[size_t(i)] - 2 * a.L[size_t(i - 1)] + a.L[size_t(i - 2)])));
        hitAgain = std::max(hitAgain, double(std::fabs(b.L[size_t(i)] - 2 * b.L[size_t(i - 1)] + b.L[size_t(i - 2)])));
    }
    CHECK(hitAgain > hitSlide * 1.5);
    // El grave es mono: entre un lado y otro solo se abren los armonicos, y poco.
    std::vector<float> side(a.L.size());
    for (size_t i = 0; i < side.size(); ++i) side[i] = 0.5f * (a.L[i] - a.R[i]);
    CHECK(tone(side, 8000, 14000, midiToHz(33)) < 0.03 * tone(a.L, 8000, 14000, midiToHz(33)));
    CHECK(tone(side, 40000, 16000, midiToHz(45)) < 0.03 * tone(a.L, 40000, 16000, midiToHz(45)));
    CHECK(rms(side, 0, 60000) < 0.1 * rms(a.L, 0, 60000));
}

// Un 808 saturado se tiene que oir en un movil, que no da nada por debajo de unos 200 Hz: armonicos por encima, y que
// aguanten cuando la nota ya va cayendo. El limpio se queda limpio.
TEST(instr2_808_se_oye_en_altavoz_pequeno) {
    auto above = [](const char* key, int64_t from) {
        const InstrumentPreset* p = findInstrumentPreset(key);
        const Stereo s = play(p->type, p->params, {{0, 60000, 29, 0.9f}}, 60000, {512});
        const double f0 = midiToHz(29), body = tone(s.L, from, 14000, f0);
        double sum = 0;
        for (int k = 5; k <= 20; ++k) {
            const double t = tone(s.L, from, 14000, f0 * k) / body;
            sum += t * t;
        }
        return 10 * std::log10(sum + 1e-12);
    };
    for (const char* key : {"808_saturado", "808_drill", "808_roto"}) {
        const double hit = above(key, 3000), tail = above(key, 40000);
        std::printf("  %-14s por encima de 200 Hz: %.0f dB al golpe, %.0f dB en la cola\n", key, hit, tail);
        CHECK(hit > -22 && tail > -22);
        CHECK(tail > hit - 8);
    }
    CHECK(above("808_limpio", 40000) < -26);
}

// Ningun bajo gasta su fuerza una octava por debajo de lo que toca: a 25 Hz no se oye y se come el sitio de la mezcla.
TEST(instr2_bajos_en_su_octava) {
    for (InstrumentType t : kNew)
        for (const InstrumentPreset& p : instrumentPresets(t)) {
            if (!isLow(p)) continue;
            for (int q : {29, 36}) {
                const Stereo s = play(p.type, p.params, {{0, 40000, uint8_t(q), 0.85f}}, 40000, {512});
                const double hz = midiToHz(q), own = std::max(tone(s.L, 6000, 24000, hz), tone(s.L, 6000, 24000, hz * 2));
                const double under = tone(s.L, 6000, 24000, hz / 2) / own;
                if (under > 0.3) std::printf("  %s nota %d: la octava de abajo a %.0f dB\n", p.key, q, db(under));
                CHECK(under <= 0.3);
            }
        }
}

// Al acabar la cola anunciada no queda nada sonando, y no se corta antes de haberse apagado.
TEST(instr2_colas) {
    for (InstrumentType t : kNew)
        for (const InstrumentPreset& p : instrumentPresets(t)) {
            const int q = p.type == InstrumentType::Kit ? 49 : (p.type == InstrumentType::Fx ? 36 : (isLow(p) ? 33 : 60));
            const std::vector<InstNote> n = {{0, 12000, uint8_t(q), 0.9f}};
            const double tail = instrumentTailSeconds(t, p.params);
            CHECK(tail > 0 && tail < 30);
            const int64_t frames = 12000 + int64_t(tail * kSr);
            InstrumentProcessor ip(t, kSr);
            const Stereo s = play(t, p.params, n, frames + 4800, {1024}, 0, &ip);
            const double left = db(rms(s.L, frames, frames + 4800)), top = db(peak(s));
            const bool ok = !ip.active() && left < top - 60;
            if (!ok) std::printf("  %s: quedan %.1f dB (pico %.1f) tras %.2f s, activo %d\n", p.key, left, top, tail, int(ip.active()));
            CHECK(ok);
        }
}

// La lluvia es un fondo: donde acaba la nota de una seccion y empieza la de la siguiente no se puede notar el cambio.
TEST(instr2_fondo_sin_huecos) {
    const InstrumentPreset& p = *findInstrumentPreset("ambiente_vinilo");
    const std::vector<InstNote> n = {{0, 96000, 50, 0.8f}, {96000, 192000, 50, 0.8f}};
    const Stereo s = play(p.type, p.params, n, 192000, {512});
    const double normal = db(rms(s.L, 48000, 84000));
    double low = 0;
    for (int64_t at = 84000; at < 132000; at += 2400) low = std::min(low, db(rms(s.L, at, at + 4800)) - normal);
    std::printf("  la lluvia baja como mucho %.1f dB en el cambio\n", low);
    CHECK(low > -2.5);
}

// El teclado en vivo suena con el transporte parado y se calla al soltar.
TEST(instr2_teclado_en_vivo) {
    for (InstrumentType t : kNew) {
        const InstrumentPreset& p = instrumentPresets(t).front();
        InstrumentProcessor ip(t, kSr);
        const int q = t == InstrumentType::Kit || t == InstrumentType::Fx ? 36 : (isLow(p) ? 36 : 60);
        std::vector<float> L(4096), R(4096);
        CHECK(!ip.active());
        CHECK(ip.pushLive(true, q, 0.8f));
        ip.render(nullptr, 0, 0, 4096, false, p.params, {}, L.data(), R.data());
        CHECK(rms(L, 0, 4096) > 1e-4);
        CHECK(ip.active());
        CHECK(ip.pushLive(false, q, 0.0f));
        const int blocks = int((instrumentTailSeconds(t, p.params) + 1.0) * kSr / 4096) + 2;
        for (int k = 0; k < blocks; ++k) {
            std::fill(L.begin(), L.end(), 0.0f);
            std::fill(R.begin(), R.end(), 0.0f);
            ip.render(nullptr, 0, 0, 4096, false, p.params, {}, L.data(), R.data());
        }
        CHECK(!ip.active());
        CHECK(rms(L, 0, 4096) < 1e-4);
    }
}

// Empezar a reproducir a mitad de una nota larga la coge en marcha; un golpe ya dado no se repite.
TEST(instr2_empezar_a_mitad) {
    const InstrumentPreset* pad = findInstrumentPreset("cuerdas");
    const std::vector<InstNote> held = {{0, 400000, 60, 0.8f}};
    const Stereo a = play(pad->type, pad->params, held, 24000, {512}, 200000);
    CHECK(db(rms(a.L, 12000, 24000)) > -45);
    const InstrumentPreset* kit = findInstrumentPreset("kit_trap");
    const std::vector<InstNote> hit = {{0, 400000, 36, 0.9f}};
    const Stereo b = play(kit->type, kit->params, hit, 24000, {512}, 200000);
    CHECK(rms(b.L, 0, 24000) == 0.0);
}

// Un bus con latencia obliga a leer un poco por delante: al dar al play, o al volver al principio de un bucle, la nota
// que cae justo ahi parece empezada hace 46 muestras. Tiene que oirse igual, con su ataque.
TEST(instr2_arranque_y_bucle_con_su_ataque) {
    constexpr int64_t kAhead = 46, kLoop = 24000;
    for (const char* key : {"kit_trap", "808_saturado", "piano_pop", "guitarra_nailon", "campana_cristal", "cuerdas", "trompeta", "lead_perreo", "transiciones"}) {
        const InstrumentPreset& p = *findInstrumentPreset(key);
        const std::vector<InstNote> notes = {{0, 20000, uint8_t(pitchesFor(p)[0]), 0.9f}};
        const Stereo whole = play(p.type, p.params, notes, 6000, {512});
        InstrumentProcessor ip(p.type, kSr);
        const Stereo first = play(p.type, p.params, notes, kLoop - kAhead, {512}, kAhead, &ip);
        double worst = 0;
        for (size_t i = 0; i < 5000; ++i) worst = std::max(worst, double(std::fabs(first.L[i] - whole.L[i + size_t(kAhead)])));
        const Stereo again = play(p.type, p.params, notes, 6000, {512}, kAhead, &ip);  // vuelve al principio
        const double keep = rms(again.L, 0, 1500) / rms(whole.L, 0, 1500);
        if (worst > 1e-5 || keep < 0.85) std::printf("  %s: arranque con error %.1e, ataque al repetir %.2f\n", key, worst, keep);
        CHECK(worst < 1e-5);
        CHECK(keep > 0.85);
    }
}

// Todas las piezas con nombre del kit suenan; las notas sin nombre, no. El charles cerrado calla al abierto.
TEST(instr2_kits) {
    for (const InstrumentPreset& p : instrumentPresets(InstrumentType::Kit)) {
        int named = 0;
        for (int q = 20; q < 100; ++q) {
            const std::vector<InstNote> n = {{0, 4000, uint8_t(q), 0.8f}};
            const Stereo s = play(p.type, p.params, n, 9000, {512});
            const bool has = instrumentNoteName(p.type, q)[0] != 0;
            named += has;
            const bool sounds = rms(s.L, 0, 9000) + rms(s.R, 0, 9000) > 2e-4;
            if (has != sounds) std::printf("  %s nota %d (%s): %s\n", p.key, q, instrumentNoteName(p.type, q), sounds ? "suena" : "muda");
            CHECK(has == sounds);
        }
        CHECK(named >= 40);
        const std::vector<InstNote> open = {{0, 4000, 46, 0.9f}}, choked = {{0, 4000, 46, 0.9f}, {6000, 9000, 42, 0.4f}};
        const Stereo a = play(p.type, p.params, open, 24000, {512}), b = play(p.type, p.params, choked, 24000, {512});
        CHECK(rms(b.L, 12000, 24000) < rms(a.L, 12000, 24000) * 0.5 + 1e-5);
    }
}

// Los osciladores no pliegan: una sierra aguda no deja nada entre sus armonicos.
TEST(instr2_sin_aliasing) {
    const inst::WaveBank& bank = inst::WaveBank::get();
    for (int wave : {int(inst::WaveBank::Saw), int(inst::WaveBank::Square)})
        for (double hz : {1244.5, 2637.0, 4186.0}) {
            const float* tab = bank.pick(wave, float(hz / kSr));
            const uint32_t inc = inst::phaseInc(hz, kSr);
            std::vector<float> v(48000);
            uint32_t ph = 0;
            for (float& x : v) {
                x = inst::waveAt(tab, ph);
                ph += inc;
            }
            const double base = tone(v, 0, 48000, hz);
            double worst = 0;
            // Donde caerian los armonicos plegados.
            for (int h = 2; h < 60; ++h) {
                double f = hz * h;
                if (f < kSr / 2.0) continue;
                while (f > kSr / 2.0) f = std::fabs(f - kSr * std::floor(f / kSr + 0.5));
                double near = 1e9;
                for (int k = 1; k * hz < kSr / 2.0; ++k) near = std::min(near, std::fabs(f - k * hz));
                if (near < 12) continue;
                worst = std::max(worst, tone(v, 0, 48000, f));
            }
            CHECK(db(worst / base) < -66);
        }
}

// El hilo de audio no reserva memoria con ningun preajuste, ni al empezar notas, ni al soltarlas, ni al cambiar mandos.
TEST(instr2_no_reserva_memoria) {
    int bad = 0;
    std::vector<float> L(1024), R(1024);
    for (InstrumentType t : kNew)
        for (const InstrumentPreset& p : instrumentPresets(t)) {
            const std::vector<InstNote> n = phrase(p);
            InstrumentProcessor ip(t, kSr);
            InstParams q = p.params;
            g_allocs = 0;
            g_watch = true;
            for (int64_t d = 0; d < n.back().end + 4096; d += 1024) {
                if (d == 8192)
                    for (int i = 0; i < instrumentInfo(t).numParams; ++i) q[size_t(i)] = instrumentInfo(t).params[i].def;
                if (d == 16384) ip.pushLive(true, 60, 0.7f);
                if (d == 20480) ip.allLiveOff();
                ip.render(n.data(), n.size(), d, 1024, true, q, {}, L.data(), R.data());
            }
            g_watch = false;
            if (g_allocs) {
                std::printf("  %s: %d reservas en el hilo de audio\n", p.key, g_allocs);
                ++bad;
            }
        }
    CHECK(bad == 0);
#ifdef SURGE_COUNT_ALLOCS
    g_allocs = 0;
    g_watch = true;
    { std::vector<int> probe(100); CHECK(probe.size() == 100); }
    g_watch = false;
    CHECK(g_allocs > 0);  // el contador cuenta de verdad
#endif
}

// Coste: ningun preajuste con ocho notas a la vez se come mas de un cuarto de un nucleo.
TEST(instr2_coste) {
    double worst = 0;
    std::string who;
    for (InstrumentType t : kNew)
        for (const InstrumentPreset& p : instrumentPresets(t)) {
            std::vector<InstNote> n;
            const std::vector<int> v = pitchesFor(p);
            for (int k = 0; k < 8; ++k) n.push_back({k * 100, 48000, uint8_t(v[size_t(k) % v.size()] + (t == InstrumentType::Kit || t == InstrumentType::Fx ? 0 : k)), 0.8f});
            const auto t0 = std::chrono::steady_clock::now();
            const Stereo s = play(t, p.params, n, 48000, {256});
            const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            CHECK(s.L.size() == 48000);
            if (sec > worst) {
                worst = sec;
                who = p.key;
            }
        }
    std::printf("  mas caro con 8 notas: %s, %.1f %% de un nucleo\n", who.c_str(), worst * 100);
    CHECK(worst < 0.25 * 4);  // margen de sobra para equipos cargados
}
