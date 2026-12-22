#include "services/vocal/vocal_parts.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

#include "dsp/pitch/psola.h"

namespace surge::vocal {

namespace {
constexpr double kPi = 3.14159265358979323846;

struct PartDef {
    const char* key;
    const char* name;
    int steps;
    float volumeDb, pan;
    TrackRole role;
};
const PartDef kParts[int(PartKind::Count)] = {
    {"doble-izq", "Doble izquierda", 0, -7.0f, -0.6f, TrackRole::Doubles},
    {"doble-der", "Doble derecha", 0, -7.0f, 0.6f, TrackRole::Doubles},
    {"tercera", "Armonía tercera arriba", 2, -8.0f, -0.3f, TrackRole::Harmonies},
    {"tercera-abajo", "Armonía tercera abajo", -2, -9.0f, 0.3f, TrackRole::Harmonies},
    {"quinta", "Armonía quinta arriba", 4, -10.0f, 0.45f, TrackRole::Harmonies},
    {"octava-abajo", "Octava abajo", 0, -10.0f, 0.0f, TrackRole::Harmonies},
};

const PartDef& def(PartKind k) { return kParts[std::clamp(int(k), 0, int(PartKind::Count) - 1)]; }

// Generador pseudoaleatorio determinista (misma toma = mismo doble).
struct Lcg {
    uint32_t s;
    double next() {
        s = s * 1664525u + 1013904223u;
        return double(s >> 8) / double(1u << 24);
    }
};

// Retardo variable lento: suma de tres senos de 0,07 a 0,31 Hz con fases de la semilla.
// La variacion maxima de tono que produce es de unos 15 cents.
std::shared_ptr<AudioBuffer> makeDouble(const AudioBuffer& in, uint32_t seed, const std::atomic<bool>* cancel) {
    auto out = std::make_shared<AudioBuffer>();
    out->allocate(1, in.frames, in.sampleRate);
    const double sr = in.sampleRate;
    Lcg g{seed};
    double f[3], ph[3];
    for (int i = 0; i < 3; ++i) {
        f[i] = 0.07 + 0.24 * g.next();
        ph[i] = 2.0 * kPi * g.next();
    }
    const double base = 0.017 * sr, depth = 0.005 * sr;
    const float* x = in.channel(0);
    float* y = out->channels[0].data();
    const int64_t n = in.frames;
    auto at = [&](int64_t i) { return i >= 0 && i < n ? x[i] : 0.0f; };
    for (int64_t i = 0; i < n; ++i) {
        if ((i & 65535) == 0 && cancel && cancel->load()) return nullptr;
        const double t = double(i) / sr;
        const double m = (std::sin(2 * kPi * f[0] * t + ph[0]) + std::sin(2 * kPi * f[1] * t + ph[1]) +
                          std::sin(2 * kPi * f[2] * t + ph[2])) /
                         3.0;
        const double pos = double(i) - (base + depth * m);
        const int64_t k = int64_t(std::floor(pos));
        const float u = float(pos - double(k));
        // Catmull-Rom
        const float p0 = at(k - 1), p1 = at(k), p2 = at(k + 1), p3 = at(k + 2);
        y[i] = p1 + 0.5f * u * (p2 - p0 + u * (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3 + u * (3.0f * (p1 - p2) + p3 - p0)));
    }
    return out;
}

}  // namespace

const char* partKey(PartKind k) { return def(k).key; }
const char* partName(PartKind k) { return def(k).name; }
bool isHarmony(PartKind k) { return k != PartKind::DoubleLeft && k != PartKind::DoubleRight; }
int partSteps(PartKind k) { return def(k).steps; }

int scaleStepShift(float midi, int key, pitch::Scale s, int steps) {
    const uint16_t mask = pitch::scaleMask(s, key);
    const int base = int(pitch::nearestInScale(midi, key, s));
    if (steps == 0 || mask == 0) return 0;
    auto in = [&](int v) { return (mask >> (((v % 12) + 12) % 12)) & 1u; };
    const int dir = steps > 0 ? 1 : -1;
    int v = base, count = 0;
    for (int guard = 0; count < std::abs(steps) && guard < 48; ++guard) {
        v += dir;
        if (in(v)) ++count;
    }
    return v - base;
}

std::vector<float> harmonyCurve(const pitch::Track& t, const std::vector<pitch::Note>& notes, int key, pitch::Scale s,
                                int steps, double rampMs) {
    const size_t n = t.size();
    std::vector<float> raw(n, 0.0f);
    std::vector<int> owner(n, -1);
    for (size_t i = 0; i < notes.size(); ++i) {
        const float sh = float(scaleStepShift(notes[i].center, key, s, steps));
        for (int k = std::max(0, notes[i].first); k <= notes[i].last && size_t(k) < n; ++k) {
            raw[size_t(k)] = sh;
            owner[size_t(k)] = int(i);
        }
    }
    // Tramos con tono fuera de una nota (deslizamientos): el desplazamiento de la nota mas cercana.
    const int reach = std::max(1, int(0.12 * t.sampleRate / std::max(1, t.hop)));
    for (size_t k = 0; k < n; ++k) {
        if (owner[k] >= 0 || !t.voiced(k)) continue;
        for (int d = 1; d <= reach; ++d) {
            if (k >= size_t(d) && owner[k - size_t(d)] >= 0) {
                raw[k] = raw[k - size_t(d)];
                break;
            }
            if (k + size_t(d) < n && owner[k + size_t(d)] >= 0) {
                raw[k] = raw[k + size_t(d)];
                break;
            }
        }
    }
    // Mantener el ultimo desplazamiento en los huecos sin tono evita saltos al volver a cantar.
    float last = 0.0f;
    for (size_t k = 0; k < n; ++k) {
        if (owner[k] >= 0 || t.voiced(k))
            last = raw[k];
        else
            raw[k] = last;
    }
    // Rampas: media movil centrada de rampMs.
    const int w = std::max(1, int(rampMs * 0.001 * t.sampleRate / std::max(1, t.hop)));
    std::vector<float> out(n, 0.0f);
    double acc = 0;
    std::vector<double> pre(n + 1, 0.0);
    for (size_t k = 0; k < n; ++k) pre[k + 1] = pre[k] + raw[k];
    for (size_t k = 0; k < n; ++k) {
        const size_t a = k >= size_t(w / 2) ? k - size_t(w / 2) : 0;
        const size_t b = std::min(n, k + size_t(w - w / 2));
        acc = (pre[b] - pre[a]) / double(b - a);
        out[k] = float(acc);
    }
    return out;
}

std::shared_ptr<AudioBuffer> consolidateMono(const AudioBuffer& r, bool monoSource) {
    auto m = std::make_shared<AudioBuffer>();
    m->allocate(1, r.frames, r.sampleRate);
    if (r.numChannels() == 0) return m;
    float* y = m->channels[0].data();
    if (r.numChannels() == 1) {
        std::copy(r.channel(0), r.channel(0) + r.frames, y);
        return m;
    }
    // Al centro la ley de panorama da cos(pi/4) por canal: L + R = sqrt(2) * voz.
    const float g = monoSource ? float(1.0 / std::sqrt(2.0)) : 0.5f;
    for (int64_t i = 0; i < r.frames; ++i) y[i] = g * (r.channel(0)[i] + r.channel(1)[i]);
    return m;
}

PartsResult makeParts(const AudioBuffer& mono, const std::vector<PartKind>& kinds, const PartOptions& o,
                      const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    PartsResult res;
    auto stop = [&] { return cancel && cancel->load(); };
    auto prog = [&](double f) {
        if (progress) progress->store(std::clamp(f, 0.0, 1.0));
    };
    if (mono.numChannels() != 1 || mono.frames <= 0) {
        res.error = "No hay audio de voz";
        return res;
    }
    if (kinds.empty()) {
        res.error = "Elige al menos un doble o una armonía";
        return res;
    }
    if (mono.frames > int64_t(mono.sampleRate) * 60 * 20) {
        res.error = "La toma dura más de 20 minutos: divide la pista";
        return res;
    }
    const bool anyHarmony = std::any_of(kinds.begin(), kinds.end(), isHarmony);
    pitch::Track track;
    std::vector<pitch::Note> notes;
    if (anyHarmony) {
        track = pitch::analyze(mono.channel(0), mono.frames, mono.sampleRate, [&](float f) {
            prog(0.35 * f);
            return !stop();
        });
        if (stop()) return res;
        notes = pitch::segmentNotes(track);
        if (notes.size() < 2) {
            res.error = "No se detectan notas cantadas: las armonías necesitan una voz con tono claro";
            return res;
        }
        res.key = o.key;
        res.scale = o.scale;
        if (!o.keyKnown) {
            const pitch::KeyGuess g = pitch::detectKey(track, notes);
            if (!g.ok) {
                res.error = "No se reconoce la tonalidad de la toma: elígela a mano";
                return res;
            }
            res.key = g.key;
            res.scale = g.scale;
        }
        if (res.scale == pitch::Scale::Chromatic) {
            res.error = "Con la escala cromática no hay grados: elige una tonalidad mayor o menor";
            return res;
        }
        res.keyText = pitch::keyName(res.key, res.scale);
    }
    prog(0.35);
    uint32_t seed = 0x5eed1234u;
    for (size_t i = 0; i < kinds.size(); ++i) {
        if (stop()) return res;
        const PartKind k = kinds[i];
        PartResult p;
        p.kind = k;
        p.volumeDb = def(k).volumeDb;
        p.pan = def(k).pan;
        p.role = def(k).role;
        if (!isHarmony(k)) {
            p.audio = makeDouble(mono, seed + uint32_t(k) * 7919u, cancel);
            p.note = std::string(partName(k)) + ": la misma toma con un retardo de 12 a 22 ms que cambia despacio.";
        } else {
            std::vector<float> shift;
            if (k == PartKind::OctaveDown) {
                shift.assign(track.size(), -12.0f);
            } else {
                shift = harmonyCurve(track, notes, res.key, res.scale, partSteps(k));
            }
            auto out = std::make_shared<AudioBuffer>();
            out->allocate(1, mono.frames, mono.sampleRate);
            const float* ip[1] = {mono.channel(0)};
            float* op[1] = {out->channels[0].data()};
            const double f0 = 0.35 + 0.65 * double(i) / double(kinds.size());
            const double f1 = 0.35 + 0.65 * double(i + 1) / double(kinds.size());
            const bool done = pitch::renderShift(ip, 1, mono.frames, mono.sampleRate, track, shift, op, [&](float f) {
                prog(f0 + (f1 - f0) * f);
                return !stop();
            });
            if (!done) return res;
            p.audio = out;
            p.note = k == PartKind::OctaveDown
                         ? std::string("Octava abajo: toda la toma 12 semitonos más grave.")
                         : std::string(partName(k)) + " en " + res.keyText + ": cada nota sube o baja " +
                               std::to_string(std::abs(partSteps(k))) + " grados de la escala.";
        }
        if (!p.audio) return res;
        p.ok = true;
        res.parts.push_back(std::move(p));
        prog(0.35 + 0.65 * double(i + 1) / double(kinds.size()));
    }
    res.ok = true;
    return res;
}

bool parsePartList(const std::string& text, std::vector<PartKind>& out, std::string& error) {
    out.clear();
    std::string t;
    for (char c : text) t += (c == ',' || c == ';') ? ' ' : char(std::tolower(static_cast<unsigned char>(c)));
    std::istringstream is(t);
    std::string w;
    auto add = [&](PartKind k) {
        if (std::find(out.begin(), out.end(), k) == out.end()) out.push_back(k);
    };
    while (is >> w) {
        if (w == "doble" || w == "dobles") {
            add(PartKind::DoubleLeft);
            add(PartKind::DoubleRight);
            continue;
        }
        bool found = false;
        for (int i = 0; i < int(PartKind::Count); ++i)
            if (w == kParts[i].key) {
                add(PartKind(i));
                found = true;
            }
        if (found) continue;
        if (w == "terceras") {
            add(PartKind::ThirdUp);
            add(PartKind::ThirdDown);
        } else if (w == "octava") {
            add(PartKind::OctaveDown);
        } else {
            error = "No entiendo '" + w + "'. Usa: dobles, tercera, tercera-abajo, quinta, octava-abajo";
            return false;
        }
    }
    if (out.empty()) {
        error = "Di qué voces crear: dobles, tercera, tercera-abajo, quinta, octava-abajo";
        return false;
    }
    return true;
}

}  // namespace surge::vocal
