// Pruebas de la fase 1.7: SURGE Drums y el motor de composicion (acordes, bajo, bateria y melodia).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <set>
#include <vector>

#include "dsp/instruments/instrument.h"
#include "services/compose/compose.h"
#include "services/midi/smf.h"
#include "services/projects/project_io.h"
#include "test_framework.h"

using namespace surge;
using namespace surge::compose;
using namespace surgetest;

namespace {

constexpr int kSr = 48000;

struct Hit {
    std::vector<float> L, R;
};
// Un golpe del kit en la linea temporal, renderizado 'seconds' segundos en bloques de 256.
Hit drumHit(int pitch, double seconds, int vel = 110, InstParams p = instrumentDefaults(InstrumentType::Drums)) {
    InstrumentProcessor ip(InstrumentType::Drums, kSr);
    const int n = int(seconds * kSr);
    Hit h;
    h.L.assign(size_t(n), 0.0f);
    h.R.assign(size_t(n), 0.0f);
    InstNote note{0, 4800, uint8_t(pitch), float(vel) / 127.0f};
    for (int d = 0; d < n; d += 256) {
        const int m = std::min(256, n - d);
        ip.render(&note, 1, d, m, true, p, {}, h.L.data() + d, h.R.data() + d);
    }
    return h;
}
double rmsOf(const std::vector<float>& v, size_t a, size_t b) {
    double s = 0;
    b = std::min(b, v.size());
    for (size_t i = a; i < b; ++i) s += double(v[i]) * v[i];
    return b > a ? std::sqrt(s / double(b - a)) : 0.0;
}
float peakOf(const std::vector<float>& v) {
    float m = 0;
    for (float x : v) m = std::max(m, std::fabs(x));
    return m;
}
// Centroide espectral (Hz) de 8192 muestras desde 'a' (FFT radix 2 con ventana de Hann).
double centroid(const std::vector<float>& v, size_t a) {
    const size_t N = 8192;
    std::vector<std::complex<double>> x(N);
    for (size_t i = 0; i < N; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2 * 3.141592653589793 * double(i) / double(N - 1));
        x[i] = a + i < v.size() ? double(v[a + i]) * w : 0.0;
    }
    for (size_t i = 1, j = 0; i < N; ++i) {
        size_t bit = N >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(x[i], x[j]);
    }
    for (size_t len = 2; len <= N; len <<= 1) {
        const double ang = -2 * 3.141592653589793 / double(len);
        const std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < N; i += len) {
            std::complex<double> w(1);
            for (size_t k = 0; k < len / 2; ++k) {
                const auto u = x[i + k], t = x[i + k + len / 2] * w;
                x[i + k] = u + t;
                x[i + k + len / 2] = u - t;
                w *= wl;
            }
        }
    }
    double num = 0, den = 0;
    for (size_t k = 1; k < N / 2; ++k) {
        const double m = std::abs(x[k]);
        num += m * double(k) * kSr / double(N);
        den += m;
    }
    return den > 0 ? num / den : 0.0;
}
bool finite(const std::vector<float>& v) {
    for (float x : v)
        if (!std::isfinite(x)) return false;
    return true;
}

Grid grid120() {
    Grid g;
    g.samplesPerBeat = 24000.0;  // 120 bpm a 48 kHz
    g.beatsPerBar = 4;
    return g;
}

}  // namespace

// ---------------- SURGE Drums ----------------

TEST(bateria_cada_pieza_suena_donde_debe) {
    // Bombo grave, caja en medios, charles y platos agudos.
    const Hit kick = drumHit(gm::Kick, 0.4), snare = drumHit(gm::Snare, 0.4), hat = drumHit(gm::HatClosed, 0.3),
              crash = drumHit(gm::Crash, 0.6), clap = drumHit(gm::Clap, 0.4), tom = drumHit(gm::TomLow, 0.5);
    const double ck = centroid(kick.L, 0), cs = centroid(snare.L, 0), ch = centroid(hat.L, 0),
                 cc = centroid(crash.L, 0), cl = centroid(clap.L, 0), ct = centroid(tom.L, 0);
    std::printf("    centroides: bombo %.0f, tom %.0f, caja %.0f, palmas %.0f, charles %.0f, crash %.0f Hz\n", ck, ct, cs, cl, ch, cc);
    CHECK(ck < 400);
    CHECK(ct < cs);
    CHECK(cs > 800 && cs < 5500);
    CHECK(ch > 6000);
    CHECK(cc > 5000);
    CHECK(cl > 700 && cl < 3500);
    for (const Hit* h : {&kick, &snare, &hat, &crash, &clap, &tom}) {
        CHECK(finite(h->L) && finite(h->R));
        CHECK(peakOf(h->L) > 0.05f);
        CHECK(peakOf(h->L) < 1.0f);
    }
}

TEST(bateria_los_golpes_se_apagan_solos) {
    // Suena entero aunque la nota MIDI sea cortisima y se apaga antes de la cola declarada.
    const InstParams p = instrumentDefaults(InstrumentType::Drums);
    const double tail = instrumentTailSeconds(InstrumentType::Drums, p);
    CHECK(tail > 2.0 && tail < 12.0);
    for (int pitch : {gm::Kick, gm::Snare, gm::Clap, gm::HatClosed, gm::HatOpen, gm::TomHigh, gm::Crash, gm::Ride,
                      gm::Cowbell, gm::Rim}) {
        const Hit h = drumHit(pitch, tail + 0.2);
        const size_t n = h.L.size();
        CHECK(rmsOf(h.L, 0, 2400) > 0.005);
        CHECK(rmsOf(h.L, n - 4800, n) < 1e-4);
    }
    // El crash dura mas que el charles cerrado.
    const Hit hat = drumHit(gm::HatClosed, 1.0), crash = drumHit(gm::Crash, 1.0);
    CHECK(rmsOf(crash.L, 24000, 28800) > 10 * rmsOf(hat.L, 24000, 28800) + 1e-6);
    // Notas que no estan en el kit: silencio.
    const Hit none = drumHit(70, 0.2);
    CHECK(peakOf(none.L) == 0.0f);
}

TEST(bateria_charles_cerrado_ahoga_al_abierto) {
    InstParams p = instrumentDefaults(InstrumentType::Drums);
    p[instp::DrHatDecay] = 10;  // cerrado cortisimo: lo que quede sonando es el abierto
    auto render = [&](bool closeIt) {
        InstrumentProcessor ip(InstrumentType::Drums, kSr);
        std::vector<float> L(kSr), R(kSr);
        std::vector<InstNote> notes = {{0, 2400, uint8_t(gm::HatOpen), 0.9f}};
        if (closeIt) notes.push_back({12000, 14400, uint8_t(gm::HatClosed), 0.9f});
        for (int d = 0; d < kSr; d += 512)
            ip.render(notes.data(), notes.size(), d, std::min(512, kSr - d), true, p, {}, L.data() + d, R.data() + d);
        return L;
    };
    const auto open = render(false), closed = render(true);
    // De 0,32 a 0,4 s el abierto sigue sonando solo; con el cerrado en 0,25 s ya no.
    const double o = rmsOf(open, 15360, 19200), c = rmsOf(closed, 15360, 19200);
    std::printf("    charles abierto %.5f, ahogado %.6f\n", o, c);
    CHECK(o > 1e-3);
    CHECK(c < 0.05 * o);
}

TEST(bateria_velocidad_paneo_y_saturacion) {
    const Hit fuerte = drumHit(gm::Snare, 0.3, 127), suave = drumHit(gm::Snare, 0.3, 40);
    CHECK(rmsOf(fuerte.L, 0, 9600) > 2.0 * rmsOf(suave.L, 0, 9600));
    // El charles va un poco a la derecha y el bombo al centro.
    const Hit hat = drumHit(gm::HatClosed, 0.2), kick = drumHit(gm::Kick, 0.2);
    CHECK(rmsOf(hat.R, 0, 4800) > 1.2 * rmsOf(hat.L, 0, 4800));
    CHECK(std::fabs(rmsOf(kick.R, 0, 4800) - rmsOf(kick.L, 0, 4800)) < 1e-9);
    // Con saturacion al maximo sigue por debajo de 1.
    InstParams p = instrumentDefaults(InstrumentType::Drums);
    p[instp::DrDrive] = 100;
    p[instp::DrGain] = 0;
    const Hit hot = drumHit(gm::Kick, 0.3, 127, p);
    CHECK(peakOf(hot.L) <= 1.0f);
    CHECK(finite(hot.L));
}

TEST(bateria_redoble_denso_sin_valores_invalidos_y_rapido) {
    // 16 voces a la vez (semicorcheas a 180 bpm con platos), 10 s.
    const InstParams p = instrumentDefaults(InstrumentType::Drums);
    InstrumentProcessor ip(InstrumentType::Drums, kSr);
    std::vector<InstNote> notes;
    const int pcs[] = {gm::Kick, gm::Snare, gm::HatClosed, gm::Crash, gm::TomHigh, gm::Ride, gm::Clap, gm::HatOpen};
    for (int i = 0; i < 400; ++i) notes.push_back({int64_t(i) * 4000, 1000, uint8_t(pcs[i % 8]), 0.5f + 0.5f * float(i % 3) / 2.0f});
    const int n = 10 * kSr;
    std::vector<float> L(static_cast<size_t>(n)), R(static_cast<size_t>(n));
    const auto t0 = std::chrono::steady_clock::now();
    for (int d = 0; d < n; d += 256)
        ip.render(notes.data(), notes.size(), d, std::min(256, n - d), true, p, {}, L.data() + d, R.data() + d);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("    10 s de bateria densa en %.1f ms (%.0fx tiempo real)\n", ms, 10000.0 / std::max(0.01, ms));
    CHECK(finite(L) && finite(R));
    CHECK(peakOf(L) < 1.5f);
    CHECK(ms < 2000.0);
    CHECK(ip.activeVoices() <= kInstVoices);
}

TEST(bateria_nombres_de_las_notas) {
    CHECK(std::string(drumNoteName(36)) == "Bombo");
    CHECK(std::string(drumNoteName(42)) == "Charles cerrado");
    CHECK(std::string(drumNoteName(60)).empty());
    const InstrumentInfo& info = instrumentInfo(InstrumentType::Drums);
    CHECK(std::string(info.key) == "drums");
    CHECK(info.numParams == 13);
    InstrumentType t;
    CHECK(instrumentTypeFromKey("drums", t) && t == InstrumentType::Drums);
}

// ---------------- Acordes ----------------

TEST(composicion_grados_y_nombres) {
    std::vector<Chord> c;
    std::string err;
    CHECK(parseProgression("I V vi IV", 0, pitch::Scale::Major, c, err));
    CHECK(c.size() == 4);
    CHECK(chordName(c[0]) == "C" && chordName(c[1]) == "G" && chordName(c[2]) == "Am" && chordName(c[3]) == "F");
    // En La menor: i VI III VII = Am F C G.
    CHECK(parseProgression("i VI III VII", 9, pitch::Scale::Minor, c, err));
    CHECK(chordName(c[0]) == "Am" && chordName(c[1]) == "F" && chordName(c[2]) == "C" && chordName(c[3]) == "G");
    CHECK(chordNameSpanish(c[0]) == "Lam" && chordNameSpanish(c[3]) == "Sol");
    // Septimas, disminuidos, alteraciones y bajo.
    CHECK(parseProgression("ii7, V7 | Imaj7 - vii\xC2\xB0 bVII IV/I", 0, pitch::Scale::Major, c, err));
    CHECK(chordName(c[0]) == "Dm7" && chordName(c[1]) == "G7" && chordName(c[2]) == "Cmaj7");
    CHECK(chordName(c[3]) == "Bdim" && chordName(c[4]) == "Bb" && chordName(c[5]) == "F/C");
    // Nombres en ingles y en espanol.
    CHECK(parseProgression("Am F C G", 0, pitch::Scale::Major, c, err));
    CHECK(chordName(c[0]) == "Am" && chordName(c[1]) == "F");
    CHECK(parseProgression("Lam Fa Do Sol7 Sibmaj7 Fa#m C/E", 0, pitch::Scale::Major, c, err));
    CHECK(chordName(c[0]) == "Am" && chordName(c[3]) == "G7" && chordName(c[4]) == "Bbmaj7");
    CHECK(chordName(c[5]) == "F#m" && chordName(c[6]) == "C/E");
    CHECK(parseProgression("Bb Ebsus4 Bm7b5 Dbadd9", 0, pitch::Scale::Major, c, err));
    CHECK(chordName(c[0]) == "Bb" && chordName(c[1]) == "Ebsus4" && chordName(c[2]) == "Bm7b5" && chordName(c[3]) == "C#add9");
    // Errores.
    CHECK(!parseProgression("", 0, pitch::Scale::Major, c, err) && !err.empty());
    CHECK(!parseProgression("I V hola", 0, pitch::Scale::Major, c, err));
    CHECK(err.find("hola") != std::string::npos);
    CHECK(!parseProgression("Xm", 0, pitch::Scale::Major, c, err));
    // Los preajustes se leen en las dos tonalidades.
    for (const auto& pr : progressionPresets()) {
        CHECK(parseProgression(pr.major, 0, pitch::Scale::Major, c, err));
        CHECK(parseProgression(pr.minor, 9, pitch::Scale::Minor, c, err));
    }
}

TEST(composicion_disposicion_con_poco_movimiento) {
    std::vector<Chord> c;
    std::string err;
    CHECK(parseProgression("I V vi IV ii7 V7 Imaj7 iii", 0, pitch::Scale::Major, c, err));
    const auto v = voiceLead(c, 4, 50, 74);
    CHECK(v.size() == c.size());
    for (size_t i = 0; i < v.size(); ++i) {
        CHECK(v[i].size() == 4);
        const auto pcs = chordPitchClasses(c[i]);
        std::set<int> have;
        for (int n : v[i]) {
            CHECK(n >= 50 && n <= 74);
            have.insert(n % 12);
            CHECK(std::find(pcs.begin(), pcs.end(), n % 12) != pcs.end());
        }
        // Estan la fundamental y la tercera.
        CHECK(have.count(pcs[0]) && have.count(pcs[1]));
        if (i > 0) {
            int move = 0;
            for (size_t k = 0; k < 4; ++k) move += std::abs(v[i][k] - v[i - 1][k]);
            if (move > 10) std::printf("    %s -> %s: %d semitonos\n", chordName(c[i - 1]).c_str(), chordName(c[i]).c_str(), move);
            CHECK(move <= 10);  // movimiento total de las cuatro voces
        }
    }
}

TEST(composicion_ritmos_de_acordes_y_bajo) {
    std::vector<Chord> c;
    std::string err;
    CHECK(parseProgression("vi IV I V", 0, pitch::Scale::Major, c, err));
    const Grid g = grid120();
    const auto v = voiceLead(c);
    const int64_t bar = g.bar();
    const auto sus = chordPart(c, v, g, 1, ChordRhythm::Sustained);
    CHECK(sus.size() == 16);
    CHECK(sus[0].length == bar);
    const auto neg = chordPart(c, v, g, 2, ChordRhythm::Quarter);
    CHECK(neg.size() == 4 * 8 * 4);
    const auto tres = chordPart(c, v, g, 1, ChordRhythm::Tresillo);
    CHECK(tres.size() == 4 * 6 * 4);
    std::set<int64_t> starts;
    for (const auto& n : tres) starts.insert(n.start % bar);
    CHECK(starts == std::set<int64_t>({0, g.at(0.75), g.at(1.5), g.at(2.0), g.at(2.75), g.at(3.5)}));
    const auto arp = chordPart(c, v, g, 1, ChordRhythm::Arpeggio);
    CHECK(arp.size() == 4 * 8);
    for (const auto& n : arp) CHECK(n.length > 0 && n.start + n.length <= 4 * bar);
    // Bajo: fundamental en Do2..Si2 (La, Fa, Do, Sol).
    const auto bass = bassPart(c, g, 1, BassStyle::Root);
    CHECK(bass.size() == 4);
    CHECK(bass[0].pitch == 45 && bass[1].pitch == 41 && bass[2].pitch == 36 && bass[3].pitch == 43);
    const auto oct = bassPart(c, g, 1, BassStyle::Octaves);
    CHECK(oct.size() == 32 && oct[1].pitch == 57);
    // Acorde con barra: el bajo toca la nota de la barra.
    CHECK(parseProgression("C/E", 0, pitch::Scale::Major, c, err));
    CHECK(bassPart(c, g, 1, BassStyle::Root)[0].pitch == 40);
}

// ---------------- Bateria ----------------

TEST(composicion_patrones_de_bateria) {
    const Grid g = grid120();
    const int64_t s16 = g.at(0.25);
    for (int s = 0; s < int(DrumStyle::Count); ++s) {
        DrumOptions o;
        o.bars = 8;
        o.humanize = 0.2f;
        const auto notes = drumPart(DrumStyle(s), g, o);
        CHECK(!notes.empty());
        int kicks = 0;
        for (const auto& n : notes) {
            CHECK(n.start >= 0 && n.start < 8 * g.bar());
            CHECK(n.velocity >= 1 && n.velocity <= 127);
            CHECK(std::string(drumNoteName(n.pitch)).size() > 0);  // todas suenan en SURGE Drums
            if (n.pitch == gm::Kick) ++kicks;
        }
        CHECK(kicks >= 8);
        // Determinista.
        const auto again = drumPart(DrumStyle(s), g, o);
        CHECK(again.size() == notes.size());
        bool same = true;
        for (size_t i = 0; i < notes.size() && i < again.size(); ++i)
            same = same && notes[i].start == again[i].start && notes[i].pitch == again[i].pitch &&
                   notes[i].velocity == again[i].velocity;
        CHECK(same);
    }
    // Reggaeton: la caja en el dembow (semicorcheas 3, 6, 11 y 14) en el primer compas.
    DrumOptions o;
    o.bars = 4;
    o.humanize = 0;
    std::set<int64_t> snare;
    for (const auto& n : drumPart(DrumStyle::Reggaeton, g, o))
        if (n.pitch == gm::Snare && n.start < g.bar()) snare.insert(n.start / s16);
    CHECK(snare == std::set<int64_t>({3, 6, 11, 14}));
    // Redoble al final del cuarto compas (mas golpes que en el primero) y sin redoble no.
    auto countIn = [&](const std::vector<MidiNote>& v, int bar) {
        return std::count_if(v.begin(), v.end(), [&](const MidiNote& n) { return n.start / g.bar() == bar && n.pitch != gm::HatClosed; });
    };
    const auto pop = drumPart(DrumStyle::Rock, g, o);
    CHECK(countIn(pop, 3) > countIn(pop, 1));
    o.fills = false;
    const auto plain = drumPart(DrumStyle::Rock, g, o);
    CHECK(countIn(plain, 3) == countIn(plain, 1));
    // Swing: la semicorchea 1 de cada corchea se retrasa un tercio de semicorchea con swing 1.
    o.fills = false;
    o.swing = 1.0f;
    const auto sw = drumPart(DrumStyle::Reggaeton, g, o);
    o.swing = 0.0f;
    const auto st = drumPart(DrumStyle::Reggaeton, g, o);
    CHECK(sw.size() == st.size());
    bool shifted = false, kept = true;
    for (size_t i = 0; i < sw.size() && i < st.size(); ++i) {
        const int64_t step = st[i].start / s16;
        if (st[i].start % s16 != 0) continue;
        if (step % 2 == 1) shifted = shifted || sw[i].start - st[i].start == g.at(0.25 / 3.0);
        else kept = kept && sw[i].start == st[i].start;
    }
    CHECK(shifted && kept);
    // Trap: la semilla cambia los redobles de charles.
    o.seed = 1;
    const auto t1 = drumPart(DrumStyle::Trap, g, o);
    o.seed = 2;
    const auto t2 = drumPart(DrumStyle::Trap, g, o);
    bool differ = t1.size() != t2.size();
    for (size_t i = 0; !differ && i < t1.size(); ++i) differ = t1[i].start != t2[i].start || t1[i].pitch != t2[i].pitch;
    CHECK(differ);
}

// ---------------- Melodia ----------------

TEST(composicion_melodia_por_reglas) {
    const Grid g = grid120();
    for (int keyScale = 0; keyScale < 2; ++keyScale) {
        const int key = keyScale == 0 ? 0 : 9;
        const pitch::Scale sc = keyScale == 0 ? pitch::Scale::Major : pitch::Scale::Minor;
        std::vector<Chord> c;
        std::string err;
        CHECK(parseProgression(keyScale == 0 ? "I V vi IV" : "i VI III VII", key, sc, c, err));
        const uint16_t mask = pitch::scaleMask(sc, key);
        for (uint32_t seed = 1; seed <= 12; ++seed)
            for (float dens : {0.1f, 0.5f, 0.9f}) {
                MelodyOptions o;
                o.seed = seed;
                o.density = dens;
                const auto m = melodyPart(c, g, 2, key, sc, o);  // 8 compases
                CHECK(m.size() >= 8);
                int outOfScale = 0, strongOk = 0, strongAll = 0, bigLeaps = 0;
                for (size_t i = 0; i < m.size(); ++i) {
                    const MidiNote& n = m[i];
                    CHECK(n.pitch >= o.low && n.pitch <= o.high);
                    CHECK(n.start >= 0 && n.start + n.length <= 8 * g.bar());
                    if (i > 0) CHECK(n.start >= m[i - 1].start + m[i - 1].length);  // sin solapes
                    if (!((mask >> (n.pitch % 12)) & 1u)) ++outOfScale;
                    if (i > 0 && std::abs(n.pitch - m[i - 1].pitch) > 12) ++bigLeaps;
                    const int bar = int(n.start / g.bar());
                    const Chord& ch = c[size_t(bar / 2)];
                    if (n.start % g.at(2.0) == 0) {  // tiempos 1 y 3
                        ++strongAll;
                        const auto pcs = chordPitchClasses(ch);
                        if (std::find(pcs.begin(), pcs.end(), n.pitch % 12) != pcs.end()) ++strongOk;
                    }
                }
                CHECK(outOfScale == 0);
                CHECK(bigLeaps == 0);
                CHECK(strongAll > 0 && strongOk == strongAll);
                // Termina en la tonica si el ultimo acorde la tiene (I V vi IV); si no, en su fundamental (VII).
                CHECK(m.back().pitch % 12 == (keyScale == 0 ? key : c.back().root));
                // Determinista.
                const auto again = melodyPart(c, g, 2, key, sc, o);
                CHECK(again.size() == m.size());
                for (size_t i = 0; i < m.size() && i < again.size(); ++i)
                    CHECK(again[i].pitch == m[i].pitch && again[i].start == m[i].start);
            }
    }
    // Mas densidad = mas notas (de media en 10 semillas).
    std::vector<Chord> c;
    std::string err;
    CHECK(parseProgression("I V vi IV", 0, pitch::Scale::Major, c, err));
    size_t few = 0, many = 0;
    for (uint32_t s = 1; s <= 10; ++s) {
        MelodyOptions o;
        o.seed = s;
        o.density = 0.05f;
        few += melodyPart(c, g, 2, 0, pitch::Scale::Major, o).size();
        o.density = 0.95f;
        many += melodyPart(c, g, 2, 0, pitch::Scale::Major, o).size();
    }
    CHECK(many > few + 40);
    // Otra semilla, otra melodia.
    MelodyOptions a, b;
    a.seed = 3;
    b.seed = 4;
    const auto ma = melodyPart(c, g, 2, 0, pitch::Scale::Major, a), mb = melodyPart(c, g, 2, 0, pitch::Scale::Major, b);
    bool differ = ma.size() != mb.size();
    for (size_t i = 0; !differ && i < ma.size(); ++i) differ = ma[i].pitch != mb[i].pitch || ma[i].start != mb[i].start;
    CHECK(differ);
}

TEST(composicion_compases_de_tres) {
    // En 3/4 nada se sale del compas.
    Grid g = grid120();
    g.beatsPerBar = 3;
    std::vector<Chord> c;
    std::string err;
    CHECK(parseProgression("I IV V I", 7, pitch::Scale::Major, c, err));
    const auto check = [&](const std::vector<MidiNote>& v, int bars) {
        for (const auto& n : v) CHECK(n.start >= 0 && n.start < bars * g.bar());
    };
    check(chordPart(c, voiceLead(c), g, 1, ChordRhythm::Tresillo), 4);
    check(bassPart(c, g, 1, BassStyle::Tresillo), 4);
    DrumOptions d;
    d.bars = 4;
    check(drumPart(DrumStyle::Pop, g, d), 4);
    MelodyOptions o;
    const auto m = melodyPart(c, g, 1, 7, pitch::Scale::Major, o);
    check(m, 4);
    for (const auto& n : m) CHECK(n.start + n.length <= 4 * g.bar());
}

// ---------------- En el proyecto ----------------

TEST(composicion_partes_en_el_proyecto) {
    Project p;
    p.sampleRate = kSr;
    p.bpm = 95;
    p.key = "La menor";
    Settings s;
    CHECK(keyFromProject(p, s.key, s.scale));
    CHECK(s.key == 9 && s.scale == pitch::Scale::Minor);
    s.progression = "i VI III VII";
    s.barsPerChord = 1;
    s.repeats = 2;
    s.drumStyle = DrumStyle::Reggaeton;
    s.chordRhythm = ChordRhythm::Tresillo;
    const int64_t bar = int64_t(std::llround(p.samplesPerBar()));
    std::string err;
    PartResult rs[4];
    for (int k = 0; k < int(PartKind::Count); ++k) {
        CHECK(addPartToProject(p, PartKind(k), s, 2 * bar, "", "", rs[k], err));
        CHECK(rs[k].newTrack && rs[k].notes > 0);
        const Clip* c = p.findClip(rs[k].clipId);
        CHECK(c && c->midi && c->start == 2 * bar);
        CHECK(c && std::llabs(c->length - 8 * bar) <= 1);
        for (const auto& n : c->notes) CHECK(n.start >= 0 && n.start < c->length);
    }
    CHECK(p.tracks.size() == 4);
    const Track* drums = p.findTrack(rs[2].trackId);
    CHECK(drums && drums->instrument.type == InstrumentType::Drums && drums->role == TrackRole::Drums);
    const Track* bass = p.findTrack(rs[1].trackId);
    CHECK(bass && bass->role == TrackRole::Bass && bass->instrument.params[instp::SyCutoff] < 1000);
    // En una pista que ya existe: no crea otra.
    PartResult more;
    CHECK(addPartToProject(p, PartKind::Melody, s, 10 * bar, rs[3].trackId, "", more, err));
    CHECK(!more.newTrack && more.trackId == rs[3].trackId && p.tracks.size() == 4);
    // Sustituir: otra semilla en el mismo clip.
    const auto before = p.findClip(more.clipId)->notes;
    s.melody.seed = 99;
    PartResult rep;
    CHECK(addPartToProject(p, PartKind::Melody, s, 0, "", more.clipId, rep, err));
    CHECK(rep.clipId == more.clipId && !rep.newTrack);
    const auto after = p.findClip(more.clipId)->notes;
    bool differ = before.size() != after.size();
    for (size_t i = 0; !differ && i < before.size(); ++i) differ = before[i].pitch != after[i].pitch || before[i].start != after[i].start;
    CHECK(differ);
    // Una progresion mal escrita no toca el proyecto.
    s.progression = "I V nada";
    PartResult bad;
    const size_t tracks = p.tracks.size();
    CHECK(!addPartToProject(p, PartKind::Chords, s, 0, "", "", bad, err) && !err.empty());
    CHECK(p.tracks.size() == tracks);
    // La bateria se guarda y se vuelve a abrir.
    MediaPool pool;
    Project q;
    std::vector<MediaRef> refs;
    CHECK(deserializeProject(serializeProject(p, pool, "."), ".", q, refs, err));
    const Track* qd = q.findTrack(rs[2].trackId);
    CHECK(qd && qd->instrument.type == InstrumentType::Drums);
    CHECK(qd && std::fabs(qd->instrument.params[instp::DrKickTune] - drums->instrument.params[instp::DrKickTune]) < 1e-4f);
    CHECK(qd && !qd->clips.empty() && qd->clips[0].notes.size() == drums->clips[0].notes.size());
}

TEST(composicion_bateria_por_el_canal_10_del_midi) {
    Project p;
    p.sampleRate = kSr;
    Settings s;
    s.drumStyle = DrumStyle::Trap;
    PartResult r;
    std::string err;
    CHECK(addPartToProject(p, PartKind::Drums, s, 0, "", "", r, err));
    const auto f = smf::exportFromProject(p);
    CHECK(f.tracks.size() == 1 && !f.tracks[0].notes.empty());
    for (const auto& n : f.tracks[0].notes) CHECK(n.channel == 9);
    smf::File g;
    CHECK(smf::read(smf::write(f), g, err));
    Project q;
    q.sampleRate = kSr;
    smf::importToProject(g, q, 0, "x");
    CHECK(q.tracks.size() == 1 && q.tracks[0].instrument.type == InstrumentType::Drums);
    CHECK(q.tracks[0].role == TrackRole::Drums);
}
