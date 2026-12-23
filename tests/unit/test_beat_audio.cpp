// Pruebas de las instrumentales sobre el audio que sale: tempo y tono que se oyen, niveles, reparto por bandas,
// graves en mono, chasquidos, y que en directo suene lo mismo que exportado.
//
// Por defecto se miran seis generos (unos segundos de cada uno). Con SURGE_PRUEBAS_LARGAS=1 se miran los trece.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <string>
#include <vector>

#include "dsp/analysis/tempo_key.h"
#include "dsp/restore/restore.h"
#include "engine/rendering/render_graph.h"
#include "engine/rendering/renderer.h"
#include "services/beat/beat.h"
#include "services/export/exporter.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surge::beat;
using namespace surgetest;

namespace {

bool allGenres() {
    const char* v = std::getenv("SURGE_PRUEBAS_LARGAS");
    return v && *v && *v != '0';
}
double db(double power) { return 10.0 * std::log10(power + 1e-20); }

// Espectros de potencia seguidos (Hann, mitad de solape) de la mezcla a mono o de la diferencia entre canales.
struct Spectra {
    int n = 0, hop = 0, sr = 48000;
    std::vector<std::vector<float>> frames;  // potencia por casilla
};
Spectra spectra(const AudioBuffer& b, int n, int hop, bool side = false) {
    Spectra s{n, hop, b.sampleRate, {}};
    std::vector<std::complex<float>> x(static_cast<size_t>(n));
    for (int64_t at = 0; at + n <= b.frames; at += hop) {
        for (int i = 0; i < n; ++i) {
            const float w = 0.5f - 0.5f * std::cos(6.2831853f * float(i) / float(n));
            const float l = b.channels[0][size_t(at + i)], r = b.channels[1][size_t(at + i)];
            x[size_t(i)] = {0.5f * (side ? l - r : l + r) * w, 0.0f};
        }
        restore::fft(x.data(), n, false);
        std::vector<float> p(size_t(n / 2));
        for (int k = 0; k < n / 2; ++k) p[size_t(k)] = std::norm(x[size_t(k)]);
        s.frames.push_back(std::move(p));
    }
    return s;
}
double bandPower(const Spectra& s, double lo, double hi) {
    double e = 0;
    for (const auto& f : s.frames)
        for (int k = std::max(1, int(lo * s.n / s.sr)); k < std::min(s.n / 2, int(hi * s.n / s.sr)); ++k) e += f[size_t(k)];
    return e;
}

// Tempo por autocorrelacion de los ataques, entre 50 y 200.
double tempoOf(const AudioBuffer& b) {
    const Spectra s = spectra(b, 2048, 512);
    std::vector<double> d(s.frames.size(), 0.0);
    for (size_t t = 1; t < d.size(); ++t)
        for (size_t k = 1; k < s.frames[t].size(); ++k)
            d[t] += std::max(0.0, std::log1p(40.0 * std::sqrt(double(s.frames[t][k]))) - std::log1p(40.0 * std::sqrt(double(s.frames[t - 1][k]))));
    double mean = 0;
    for (double v : d) mean += v / double(d.size());
    for (double& v : d) v -= mean;
    const double fps = double(s.sr) / s.hop;
    auto ac = [&](double lag) {
        const int i = int(lag);
        const double f = lag - i;
        double a = 0;
        for (size_t t = 0; t + size_t(i) + 1 < d.size(); ++t) a += d[t] * (d[t + size_t(i)] * (1 - f) + d[t + size_t(i) + 1] * f);
        return a;
    };
    double best = -1e300, bpm = 0;
    for (double v = 50; v <= 200; v += 0.25) {
        const double lag = 60.0 * fps / v, score = ac(lag) + ac(2 * lag) + ac(4 * lag);
        if (score > best) best = score, bpm = v;
    }
    return bpm;
}
// Cuanto se aparta del pedido, en tanto por uno, dando por buenos el doble, la mitad y (en tres por cuatro) el compas.
double tempoError(double heard, double asked) {
    double e = 1;
    for (double k : {1.0, 2.0, 0.5, 4.0, 0.25, 1.5, 3.0, 1.0 / 3, 2.0 / 3, 0.75}) e = std::min(e, std::fabs(heard / (asked * k) - 1));
    return e;
}

// Cuanta energia hay en cada una de las doce notas.
std::vector<double> chroma(const AudioBuffer& b) {
    const Spectra s = spectra(b, 16384, 8192);
    std::vector<double> c(12, 0.0);
    for (const auto& f : s.frames)
        for (int k = 1; k < s.n / 2; ++k) {
            const double hz = double(k) * s.sr / s.n;
            if (hz < 55 || hz > 2000) continue;
            const double m = 69 + 12 * std::log2(hz / 440), near = std::floor(m + 0.5), w = std::exp(-std::pow((m - near) / 0.18, 2));
            c[size_t(int(near) % 12)] += w * std::sqrt(double(f[size_t(k)]));
        }
    double all = 0;
    for (double v : c) all += v;
    for (double& v : c) v /= all;
    return c;
}
// Que siete notas se oyen: la parte de energia que cae en la escala mayor de cada nota. Una tonalidad menor tiene las
// mismas notas que su relativa mayor, asi que se comparan como una sola.
std::vector<std::pair<double, int>> scalesOf(const AudioBuffer& b) {
    const std::vector<double> c = chroma(b);
    std::vector<std::pair<double, int>> out;
    for (int k = 0; k < 12; ++k) {
        double in = 0;
        for (int i : {0, 2, 4, 5, 7, 9, 11}) in += c[size_t((k + i) % 12)];
        out.emplace_back(in, k);
    }
    std::sort(out.rbegin(), out.rend());
    return out;
}

// La instrumental y el audio de su ultimo estribillo (hasta 'maxSeconds').
struct Heard {
    BeatBuild b;
    std::shared_ptr<AudioBuffer> mix;
};
Heard hearChorus(const std::string& text, uint32_t seed, double maxSeconds) {
    Heard h;
    BuildOptions o;
    o.master = false;
    o.threads = 2;
    h.b = build(parseRequest(text, nullptr, seed).request, o);
    if (!h.b.ok) return h;
    const SectionPlan* pick = nullptr;
    for (const SectionPlan& s : h.b.plan.sections)
        if (s.kind == SectionKind::Chorus) pick = &s;
    const Project& p = h.b.project;
    const double bar = p.samplesPerBeat() * h.b.plan.barTicks() / kTicksPerBeat;
    const int64_t a = int64_t(pick->firstBar * bar), e = a + int64_t(std::min(pick->bars * bar, maxSeconds * p.sampleRate));
    TrackSlots slots;
    MediaPool pool;
    h.mix = renderOffline(*buildRenderGraph(p, pool, slots), a, e);
    return h;
}

struct Case {
    const char* text;
    double bpm;
    int key;         // 0..11 mayor, 12..23 menor
    double lowMin;   // energia por debajo de 120 Hz respecto al total, en dB: lo habitual del genero
    double lowMax;
    bool always;
};
const Case kCases[] = {
    {"trap a 140 en fa menor", 140, 12 + 5, -4, -0.3, true},
    {"reggaetón a 92 en la menor", 92, 12 + 9, -5, -0.5, true},
    {"perreo a 98 en sol menor", 98, 12 + 7, -4, -0.3, false},
    {"dembow a 118 en re menor", 118, 12 + 2, -5, -0.5, false},
    {"drill a 142 en do menor", 142, 12 + 0, -4, -0.3, true},
    {"boom bap a 90 en mi menor", 90, 12 + 4, -6, -0.8, false},
    {"r&b a 72 en mi bemol mayor", 72, 3, -7, -1, false},
    {"afrobeat a 104 en la mayor", 104, 9, -7, -1, false},
    {"corrido tumbado a 120 en sol mayor", 120, 7, -10, -2, true},
    {"house a 124 en do menor", 124, 12 + 0, -5, -0.5, true},
    {"pop a 110 en re mayor", 110, 2, -7, -0.8, false},
    {"lofi a 76 en fa menor", 76, 12 + 5, -8, -1, false},
    {"balada a 68 en do mayor", 68, 0, -9, -1.5, true},
};

}  // namespace

// Lo que se pide es lo que se oye: el tempo y la tonalidad sacados del audio (sin mirar las notas) coinciden.
TEST(beat_audio_tempo_tono_y_mezcla) {
    const double edges[] = {20, 60, 120, 250, 500, 1000, 2000, 4000, 8000, 16000};
    std::printf("  %-36s tempo   escala que se oye       20   60  120  250  500   1k   2k   4k   8k   lados  graves\n", "");
    for (const Case& c : kCases) {
        if (!c.always && !allGenres()) continue;
        const Heard h = hearChorus(c.text, 2, 18);
        CHECK(h.b.ok && h.mix);
        if (!h.mix) continue;
        CHECK(!h.mix->hasNonFinite());
        const double bpm = tempoOf(*h.mix);
        // Y lo que oiría el programa al importarlo: a la mitad o al doble puede ser, a otro tempo no.
        std::vector<float> mono(size_t(h.mix->frames));
        for (size_t i = 0; i < mono.size(); ++i) mono[i] = 0.5f * (h.mix->channels[0][i] + h.mix->channels[1][i]);
        const analysis::TempoResult heard = analysis::detectTempo(mono.data(), int64_t(mono.size()), h.mix->sampleRate);
        const double times = heard.bpm / c.bpm;
        CHECK(heard.ok && (std::fabs(times - 1) < 0.01 || std::fabs(times - 0.5) < 0.005 || std::fabs(times - 2) < 0.02 || heard.confidence < 0.35f));
        const auto scales = scalesOf(*h.mix);
        const int want = c.key < 12 ? c.key : (c.key - 12 + 3) % 12;
        double mine = 0;
        for (const auto& [share, k] : scales)
            if (k == want) mine = share;
        // Los acordes prestados (el V mayor de una menor) meten alguna nota de fuera: se admite un empate.
        const bool tone = mine > scales[0].first - 0.015;
        const Spectra mid = spectra(*h.mix, 8192, 4096), side = spectra(*h.mix, 8192, 4096, true);
        const double total = bandPower(mid, 20, 16000) + bandPower(side, 20, 16000);
        double band[9];
        for (int k = 0; k < 9; ++k) band[k] = db((bandPower(mid, edges[k], edges[k + 1]) + bandPower(side, edges[k], edges[k + 1])) / total);
        const double low = db((bandPower(mid, 20, 120) + bandPower(side, 20, 120)) / total);
        const double sides = db(bandPower(side, 120, 16000) / bandPower(mid, 120, 16000)), lowSides = db(bandPower(side, 20, 110) / bandPower(mid, 20, 110));
        std::printf("  %-36s %6.2f  %-4s %2.0f %% (pedida %2.0f %%) ", c.text, bpm, pitch::pitchClassName(scales[0].second), scales[0].first * 100, mine * 100);
        for (double v : band) std::printf(" %4.0f", v);
        std::printf("  %5.1f  %5.1f\n", sides, lowSides);
        CHECK(tempoError(bpm, c.bpm) < 0.02);
        CHECK(tone);
        CHECK(low > c.lowMin && low < c.lowMax);
        // Medios y agudos: ni apagados ni comiendose la mezcla. Sin voz encima, el tramo de 1 a 8 kHz va por debajo.
        for (int k = 2; k < 6; ++k) CHECK(band[k] < -3.5 && band[k] > -24);
        for (int k = 6; k < 9; ++k) CHECK(band[k] < -10 && band[k] > -34);
        // Anchura: hay estereo, pero la mezcla no se hunde al sumarla a mono, y los graves van al centro.
        CHECK(sides > -22 && sides < -3);
        CHECK(lowSides < -20);
    }
}

// Una entera con su master: nivel, pico real, correlacion, principio y final limpios.
TEST(beat_audio_entera_con_master) {
    std::atomic<double> progress{0};
    BeatRequest r = parseRequest("trap triste a 150 en sol menor de 40 segundos").request;
    const auto t0 = std::chrono::steady_clock::now();
    BuildOptions o;
    o.threads = 2;
    const BeatBuild b = build(r, o, nullptr, &progress);
    const double made = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    CHECK(b.ok && progress.load() > 0.95);
    if (!b.ok) return;
    CHECK(b.project.mastering.active && !b.project.masterInserts.empty());
    TrackSlots slots;
    MediaPool pool;
    const auto g = buildRenderGraph(b.project, pool, slots);
    const auto x = renderOffline(*g, 0, b.project.contentEnd() + g->tailFrames);
    CHECK(x && !x->hasNonFinite());
    if (!x) return;
    const LevelReport l = measureLevels(*x);
    std::printf("  %.0f s de musica: creada en %.1f s · %.2f LUFS · pico real %.2f dBTP (previsto %.2f y %.2f)\n", b.plan.seconds(), made, l.integratedLufs, l.truePeakDb, b.lufs, b.truePeakDb);
    CHECK_NEAR(l.integratedLufs, -14.0, 0.7);
    CHECK(l.truePeakDb <= -0.9);
    // Lo que se le dice a la persona es lo que sale: el master se calcula a trozos, pero suena de un tiron.
    CHECK_NEAR(l.integratedLufs, b.lufs, 0.1);
    CHECK_NEAR(l.truePeakDb, b.truePeakDb, 0.2);
    double sl = 0, sr = 0, lr = 0, mean = 0;
    for (int64_t i = 0; i < x->frames; ++i) {
        const double a = x->channels[0][size_t(i)], c = x->channels[1][size_t(i)];
        sl += a * a, sr += c * c, lr += a * c, mean += a;
    }
    CHECK(lr / std::sqrt(sl * sr) > 0.4);                       // no se cancela en mono
    CHECK(std::fabs(mean / double(x->frames)) < 1e-3);           // sin continua
    // Acaba apagandose: el ultimo segundo de la cola esta en silencio y no hay corte seco al final de la musica.
    float tail = 0;
    for (int64_t i = x->frames - x->sampleRate / 2; i < x->frames; ++i) tail = std::max(tail, std::fabs(x->channels[0][size_t(i)]));
    CHECK(tail < 1e-3f);
    // El ultimo compas cae en la tonica: casi toda la energia esta en su acorde (Sol, Si bemol y Re).
    const int64_t bar = int64_t(b.project.samplesPerBar()), end = b.project.contentEnd();
    AudioBuffer last;
    last.allocate(2, bar, x->sampleRate);
    for (int k = 0; k < 2; ++k) std::copy_n(x->channels[size_t(k)].begin() + long(end - bar), bar, last.channels[size_t(k)].begin());
    const std::vector<double> c = chroma(last);
    std::printf("  ultimo compas: %.0f %% de la energia en el acorde de tonica\n", (c[7] + c[10] + c[2]) * 100);
    CHECK(c[7] + c[10] + c[2] > 0.6);
    // Y no se calla en medio: ningun hueco de mas de dos segundos.
    int64_t quiet = 0, worst = 0;
    for (int64_t i = 0; i < b.project.contentEnd(); ++i) {
        quiet = std::fabs(x->channels[0][size_t(i)]) < 3e-3f ? quiet + 1 : 0;
        worst = std::max(worst, quiet);
    }
    CHECK(double(worst) / x->sampleRate < 2.0);
}

// Los niveles y el master no dependen de cuantos hilos tenga el equipo: la misma peticion da el mismo proyecto.
TEST(beat_audio_mismo_resultado_con_cualquier_equipo) {
    const BeatRequest r = parseRequest("trap de 12 compases con piano").request;
    BuildOptions one, three;
    one.threads = 1;
    three.threads = 3;
    const BeatBuild a = build(r, one), b = build(r, three);
    CHECK(a.ok && b.ok && a.lufs == b.lufs && a.truePeakDb == b.truePeakDb);
    CHECK(a.project.tracks.size() == b.project.tracks.size() && a.project.masterInserts.size() == b.project.masterInserts.size());
    for (size_t k = 0; k < std::min(a.project.tracks.size(), b.project.tracks.size()); ++k) CHECK(a.project.tracks[k].volumeDb == b.project.tracks[k].volumeDb);
    for (size_t k = 0; k < std::min(a.project.masterInserts.size(), b.project.masterInserts.size()); ++k) CHECK(a.project.masterInserts[k].params == b.project.masterInserts[k].params);
}

// Cuanto se apartan dos audios a lo que oye una persona: la mayor diferencia de nivel (dB) en ventanas de 85 ms y ocho
// bandas, contando solo las que se oyen (menos de 35 dB por debajo de la mas fuerte de todas).
double apart(const AudioBuffer& a, const AudioBuffer& b) {
    const double edge[] = {30, 90, 180, 360, 720, 1440, 2880, 5760, 12000};
    const Spectra x = spectra(a, 8192, 4096), y = spectra(b, 8192, 4096);
    double top = 0, worst = 0;
    const auto band = [&](const Spectra& s, size_t t, int k) {
        double e = 0;
        for (int i = std::max(1, int(edge[k] * s.n / s.sr)); i < int(edge[k + 1] * s.n / s.sr); ++i) e += s.frames[t][size_t(i)];
        return e;
    };
    for (size_t t = 0; t < std::min(x.frames.size(), y.frames.size()); ++t)
        for (int k = 0; k < 8; ++k) top = std::max(top, band(x, t, k));
    for (size_t t = 0; t < std::min(x.frames.size(), y.frames.size()); ++t)
        for (int k = 0; k < 8; ++k) {
            const double p = band(x, t, k), q = band(y, t, k);
            if (std::max(p, q) > top * 3e-4) worst = std::max(worst, std::fabs(db(p) - db(q)));
        }
    return worst;
}

// Lo que se escucha antes de elegir una idea es lo que luego suena en el proyecto: aunque se haya calculado a trozos, no
// se nota ni donde se unen.
TEST(beat_audio_lo_que_se_oye_antes_es_lo_que_queda) {
    for (const char* text : {"trap oscuro de 45 segundos con campanas", "house de 40 segundos con piano", "R&B romántico de 40 segundos a 90"}) {
        BuildOptions o;
        o.listen = true;
        o.threads = 2;
        const BeatBuild b = build(parseRequest(text, nullptr, 5).request, o);
        CHECK(b.ok && b.audio && b.audio->numChannels() == 2 && b.audio->sampleRate == 48000 && !b.audio->hasNonFinite());
        if (!b.audio) continue;
        const int64_t end = b.project.contentEnd(), frames = b.audio->frames;
        CHECK(frames >= end - 48000 && frames < end + 12 * 48000);  // la musica y su cola, sin segundos en blanco
        TrackSlots slots;
        MediaPool pool;
        const auto x = renderOffline(*buildRenderGraph(b.project, pool, slots), 0, frames);
        double worstDb = -200, power = 0;
        for (int64_t i = 0; i < frames; ++i) power += double(x->channels[0][size_t(i)]) * x->channels[0][size_t(i)] / double(frames);
        // Por ventanas de 20 ms, para que un salto en una union no se pierda en la media.
        for (int64_t at = 0; at + 960 <= frames; at += 960) {
            double e = 0;
            for (int64_t i = at; i < at + 960; ++i) {
                const double d = b.audio->channels[0][size_t(i)] - x->channels[0][size_t(i)];
                e += d * d / 960;
            }
            worstDb = std::max(worstDb, db(e / power));
        }
        const LevelReport l = measureLevels(*b.audio);
        const double heard = apart(*b.audio, *x);
        std::printf("  %-42s diferencia: %.0f dB bajo la musica en su peor instante, %.2f dB en su peor banda · %.2f LUFS, %.2f dBTP\n", text, worstDb, heard, l.integratedLufs, l.truePeakDb);
        CHECK(worstDb < -18);
        CHECK(heard < 0.7);
        CHECK_NEAR(l.integratedLufs, b.lufs, 0.1);
        CHECK(l.truePeakDb <= -0.9);
        const std::vector<float> w = wavePeaks(*b.audio, 200);
        CHECK(w.size() == 200 && *std::max_element(w.begin(), w.end()) <= 1.0f && *std::max_element(w.begin(), w.end()) > 0.6f && *std::min_element(w.begin(), w.end()) >= 0.0f);
    }
    // Sin pedirlo no se gasta memoria en el.
    BuildOptions o;
    o.balance = o.master = false;
    CHECK(!build(parseRequest("trap de 4 compases").request, o).audio);
}

// Un bucle repetido no se nota donde se une: ni salto, ni la cola cortada, ni un golpe de nivel.
TEST(beat_audio_bucle_se_une_sin_notarse) {
    const BeatRequest r = parseRequest("bucle de 8 compases de R&B romántico con piano a 90", nullptr, 2).request;
    BuildOptions o;
    o.listen = true;
    const BeatBuild b = build(r, o);
    CHECK(b.ok && b.audio);
    if (!b.audio) return;
    // Sin salto donde se une.
    const std::vector<float>& x = b.audio->channels[0];
    const int64_t bars = int64_t(8 * b.project.samplesPerBar() + 0.5);
    CHECK(b.audio->frames == bars);
    float usual = 0;
    for (size_t i = 1; i < x.size(); ++i) usual = std::max(usual, std::fabs(x[i] - x[i - 1]));
    CHECK(std::fabs(x.front() - x.back()) < usual * 0.5f);
    // Lo que queda sonando al final (reverberaciones, colas de las notas) se oye al empezar la vuelta siguiente.
    o.master = false;
    const BeatBuild raw = build(r, o);
    CHECK(raw.ok && raw.audio && raw.audio->frames == bars);
    if (!raw.audio) return;
    TrackSlots slots;
    MediaPool pool;
    const auto once = renderOffline(*buildRenderGraph(raw.project, pool, slots), 0, bars + 3 * 48000);
    double power = 0, with = 0, without = 0;
    for (size_t c = 0; c < 2; ++c)
        for (int64_t i = 0; i < 3 * 48000; ++i) {
            const double v = raw.audio->channels[c][size_t(i)], start = once->channels[c][size_t(i)], tail = once->channels[c][size_t(bars + i)];
            power += v * v;
            with += (v - start - tail) * (v - start - tail);
            without += (v - start) * (v - start);
        }
    std::printf("  al empezar la vuelta: las colas estan %.0f dB bajo la musica, y puestas en su sitio con un error de %.0f dB\n", db(without / power), db(with / power));
    CHECK(db(without / power) > -40);  // si no hubiera colas, esta prueba no diria nada
    CHECK(with < without * 0.01);
}

// "Cambia solo la melodia" no vuelve a medirlo todo: deja la pista en el mismo nivel que creandola entera.
TEST(beat_audio_cambio_parcial_mide_solo_lo_que_cambia) {
    const BeatRequest r = parseRequest("reggaetón de 16 compases con guitarra").request;
    BuildOptions all, some;
    all.master = false;
    some.only = {Part::Bass, Part::Lead};
    const BeatBuild a = build(r, all), b = build(r, some);
    CHECK(a.ok && b.ok && !b.project.mastering.active && b.project.masterInserts.empty());
    const Track *bassA = nullptr, *bassB = nullptr;
    int same = 0, untouched = 0;
    for (size_t k = 0; k < a.plan.parts.size() && k < b.project.tracks.size(); ++k) {
        const Part part = a.plan.parts[k].part;
        const Track &x = a.project.tracks[k], &y = b.project.tracks[k];
        if (part == Part::Bass) bassA = &x, bassB = &y;
        if (part == Part::Bass || part == Part::Lead) same += x.volumeDb == y.volumeDb;
        else if (part != Part::Kick) untouched += y.volumeDb == 0.0f;
    }
    CHECK(same == 2 && untouched == int(a.plan.parts.size()) - 3);
    // El compresor del bajo escucha al bombo: su umbral tambien sale igual.
    CHECK(bassA && bassB && bassA->inserts.size() == bassB->inserts.size());
    for (size_t k = 0; bassA && bassB && k < bassA->inserts.size(); ++k) CHECK(bassA->inserts[k].params == bassB->inserts[k].params);
    CHECK(estimateBuildSeconds(r, some) < 0.5 * estimateBuildSeconds(r));
}

// En directo (bloques pequenos y desiguales, como los pide la tarjeta de sonido) suena lo mismo que exportado.
TEST(beat_audio_directo_igual_que_exportado) {
    for (const char* text : {"trap oscuro a 140 con guitarra", "house con piano", "corrido con tuba y acordeón"}) {
        BuildOptions o;
        o.master = o.balance = false;
        const BeatBuild b = build(parseRequest(text, nullptr, 3).request, o);
        CHECK(b.ok);
        // Cada uno con sus instrumentos, como en la aplicacion: la exportacion no comparte voces con lo que suena.
        TrackSlots slots, slotsLive;
        MediaPool pool;
        const int64_t frames = 14 * 48000;
        const auto want = renderOffline(*buildRenderGraph(b.project, pool, slots), 0, frames);
        const auto g = buildRenderGraph(b.project, pool, slotsLive);
        auto r = std::make_unique<Renderer>();
        r->setSampleRate(48000);
        r->reset();
        std::vector<float> L(size_t(frames), 0.0f), R(size_t(frames), 0.0f);
        uint32_t rng = 7;
        for (int64_t at = 0; at < frames;) {
            rng = rng * 1664525u + 1013904223u;
            const int n = int(std::min<int64_t>(frames - at, 32 + int((rng >> 16) % 700)));
            r->render(*g, at, n, L.data() + at, R.data() + at, nullptr);
            at += n;
        }
        double worst = 0, power = 0, diff = 0;
        for (int64_t i = 0; i < frames; ++i) {
            const double d = std::max(std::fabs(double(L[size_t(i)]) - want->channels[0][size_t(i)]), std::fabs(double(R[size_t(i)]) - want->channels[1][size_t(i)]));
            worst = std::max(worst, d);
            diff += d * d;
            power += double(want->channels[0][size_t(i)]) * want->channels[0][size_t(i)];
        }
        std::printf("  %-32s diferencia maxima %.2e, %.0f dB bajo la musica\n", text, worst, db(diff / power));
        CHECK(db(diff / power) < -80);
    }
}

// Sin chasquidos: los filtros automatizados y los finales de nota no dejan saltos. Un salto es energia de golpe en lo mas
// agudo; se mira en un colchon solo (que no tiene ataques) con su automatizacion puesta.
TEST(beat_audio_sin_chasquidos) {
    BuildOptions o;
    o.master = o.balance = false;
    BeatBuild b = build(parseRequest("balada en do mayor a 70 con pad, preestribillo y puente", nullptr, 4).request, o);
    CHECK(b.ok);
    Project p = b.project;
    std::string pad;
    for (const auto& [key, id] : p.beat.tracks)
        if (key == partKey(Part::Pad)) pad = id;
    CHECK(!pad.empty());
    if (pad.empty()) return;
    p.tracks = {*p.findTrack(pad)};
    p.buses.clear();
    p.tracks[0].sends.clear();
    p.tracks[0].outputBus.clear();
    CHECK(!p.tracks[0].paramAuto.empty());
    TrackSlots slots;
    MediaPool pool;
    const auto g = buildRenderGraph(p, pool, slots);
    const auto x = renderOffline(*g, 0, p.contentEnd() + 48000);
    // Tramos de 256 muestras: la energia por encima de 14 kHz frente a la de todo el tramo.
    const Spectra s = spectra(*x, 256, 128);
    double loud = 0, worst = 0;
    for (const auto& f : s.frames)
        for (float v : f) loud = std::max(loud, double(v));
    size_t where = 0;
    for (size_t t = 0; t < s.frames.size(); ++t) {
        double top = 0;
        for (size_t k = size_t(14000 * 256 / 48000); k < s.frames[t].size(); ++k) top += s.frames[t][k];
        if (top > worst) worst = top, where = t;
    }
    std::printf("  lo mas agudo del colchon, en su peor instante (%.2f s): %.0f dB bajo su pico\n", double(where) * 128 / 48000, db(worst / loud));
    CHECK(db(worst / loud) < -55);
}
