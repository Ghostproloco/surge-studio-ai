// Pruebas de la fase 1.8: edicion inteligente (silencios, respiraciones, transitorios y alinear dobles).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

#include "services/smartedit/smart_edit.h"
#include "test_framework.h"

using namespace surge;
using namespace surge::smartedit;
using namespace surgetest;

namespace {

constexpr int kSr = 48000;
constexpr double kPi = 3.14159265358979323846;

struct Noise {
    uint32_t s = 12345;
    float next() {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return float(s) / 2147483648.0f - 1.0f;
    }
};

int64_t at(double sec) { return int64_t(std::llround(sec * kSr)); }

// Ruido de fondo a 'db' dBFS (RMS aprox.).
std::vector<float> floorNoise(double seconds, double db, uint32_t seed = 7) {
    Noise n;
    n.s = seed;
    std::vector<float> x(static_cast<size_t>(at(seconds)));
    const float g = float(std::pow(10.0, db / 20.0) * std::sqrt(3.0));
    for (auto& v : x) v = n.next() * g;
    return x;
}

// Tono armonico (voz sintetica) con ataque de 10 ms y caida de 30 ms al final.
void addTone(std::vector<float>& x, double t0, double dur, double hz, double amp, double bright = 1.0, double vibr = 0) {
    const int64_t a = at(t0), n = at(dur);
    for (int64_t i = 0; i < n && a + i < int64_t(x.size()); ++i) {
        const double t = double(i) / kSr;
        double env = std::min(1.0, t / 0.01) * std::min(1.0, (dur - t) / 0.03);
        const double f = hz * (1.0 + vibr * std::sin(2 * kPi * 5.5 * t));
        double s = 0;
        for (int h = 1; h <= 8; ++h) s += std::sin(2 * kPi * f * h * t) * std::pow(bright * 0.6, h - 1) / h;
        x[size_t(a + i)] += float(amp * env * s);
    }
}

// Golpe de bateria: ruido y seno que caen deprisa (ataque inmediato).
void addHit(std::vector<float>& x, double t0, double amp, uint32_t seed) {
    Noise nz;
    nz.s = seed;
    const int64_t a = at(t0), n = at(0.25);
    for (int64_t i = 0; i < n && a + i < int64_t(x.size()); ++i) {
        const double t = double(i) / kSr;
        const double env = std::exp(-t / 0.04);
        x[size_t(a + i)] += float(amp * env * (0.6 * std::sin(2 * kPi * 120 * t) + 0.4 * nz.next()));
    }
}

double rmsDb(const std::vector<float>& x, int64_t a, int64_t b) {
    double s = 0;
    for (int64_t i = a; i < b; ++i) s += double(x[size_t(i)]) * x[size_t(i)];
    return 10 * std::log10(s / double(std::max<int64_t>(1, b - a)) + 1e-20);
}

Project projectWithClip(int64_t start, int64_t length, std::string& clipId) {
    Project p;
    p.sampleRate = kSr;
    Track& t = edit::addTrack(p, "Voz", TrackRole::LeadVocal);
    Clip c;
    c.id = "c1";
    c.mediaId = "m1";
    c.start = start;
    c.offset = 1000;
    c.length = length;
    c.fadeIn = 200;
    c.fadeOut = 300;
    t.clips.push_back(c);
    clipId = c.id;
    return p;
}

}  // namespace

TEST(edicion_silencios_detectados_con_margenes) {
    auto x = floorNoise(4.0, -70);
    addTone(x, 0.5, 1.0, 220, 0.25);
    addTone(x, 1.6, 0.4, 247, 0.25);  // 100 ms despues: silencio corto, se conserva
    addTone(x, 3.0, 0.5, 196, 0.25);
    for (int i = 0; i < at(0.01); ++i) x[size_t(at(2.5) + i)] += 0.3f * ((i / 20) % 2 ? 1.0f : -1.0f);  // clic suelto
    SilenceOptions o;
    float thr = 0;
    const auto r = soundRegions(x.data(), int64_t(x.size()), kSr, o, &thr);
    std::printf("    umbral automatico %.1f dBFS, %zu trozos:", thr, r.size());
    for (auto& g : r) std::printf(" %.3f-%.3f", double(g.start) / kSr, double(g.end) / kSr);
    std::printf("\n");
    CHECK(thr > -62 && thr < -20);
    CHECK(r.size() == 2);
    if (r.size() == 2) {
        CHECK(std::llabs(r[0].start - at(0.5 - 0.03)) <= at(0.011));
        CHECK(std::llabs(r[0].end - at(2.0 + 0.08)) <= at(0.011));
        CHECK(std::llabs(r[1].start - at(3.0 - 0.03)) <= at(0.011));
        CHECK(std::llabs(r[1].end - at(3.5 + 0.08)) <= at(0.011));
    }
    // Umbral fijo muy alto: nada suena.
    o.thresholdDb = -3;
    CHECK(soundRegions(x.data(), int64_t(x.size()), kSr, o).empty());
    // Silencio digital puro.
    std::vector<float> z(static_cast<size_t>(kSr), 0.0f);
    CHECK(soundRegions(z.data(), int64_t(z.size()), kSr, SilenceOptions{}).empty());
}

TEST(edicion_quitar_silencios_en_el_proyecto) {
    std::string id;
    Project p = projectWithClip(48000, at(4.0), id);
    const auto ids = keepRegions(p, id, {{at(0.47), at(2.08)}, {at(2.97), at(3.58)}}, 240);
    CHECK(ids.size() == 2);
    const Track& t = p.tracks[0];
    CHECK(t.clips.size() == 2);
    if (t.clips.size() == 2) {
        const Clip &a = t.clips[0], &b = t.clips[1];
        CHECK(a.id == "c1");
        CHECK(a.start == 48000 + at(0.47) && a.offset == 1000 + at(0.47) && a.length == at(2.08) - at(0.47));
        CHECK(b.start == 48000 + at(2.97) && b.offset == 1000 + at(2.97));
        CHECK(a.fadeIn == 240 && a.fadeOut == 240 && b.fadeIn == 240 && b.fadeOut == 240);
    }
    // Un trozo que empieza en el borde conserva el fundido original.
    Project q = projectWithClip(0, at(1.0), id);
    const auto ids2 = keepRegions(q, id, {{0, at(0.5)}}, 240);
    CHECK(ids2.size() == 1 && q.tracks[0].clips[0].fadeIn == 200 && q.tracks[0].clips[0].fadeOut == 240 && q.tracks[0].clips[0].length == at(0.5));
    // Nada que conservar: no se toca.
    CHECK(keepRegions(q, id, {}, 240).empty() && q.tracks[0].clips.size() == 1);
}

TEST(edicion_respiraciones_entre_frases) {
    auto x = floorNoise(5.0, -72);
    addTone(x, 0.3, 1.2, 220, 0.3, 1.0, 0.01);
    addTone(x, 2.2, 1.2, 247, 0.3, 1.0, 0.01);
    addTone(x, 4.0, 0.9, 196, 0.3, 1.0, 0.01);
    // Respiraciones: ruido filtrado (paso bajo a ~2,5 kHz) de 350 ms a unos -38 dBFS.
    for (double t0 : {1.65, 3.45}) {
        Noise n;
        n.s = uint32_t(t0 * 1000);
        float lp = 0;
        const int64_t a = at(t0), len = at(0.35);
        for (int64_t i = 0; i < len; ++i) {
            const double t = double(i) / kSr;
            const double env = std::sin(kPi * t / 0.35);
            lp += 0.3f * (n.next() - lp);
            x[size_t(a + i)] += float(0.06 * env * lp);
        }
    }
    const auto br = breaths(x.data(), int64_t(x.size()), kSr);
    std::printf("    %zu respiraciones:", br.size());
    for (auto& g : br) std::printf(" %.2f-%.2f", double(g.start) / kSr, double(g.end) / kSr);
    std::printf("\n");
    CHECK(br.size() == 2);
    if (br.size() == 2) {
        CHECK(br[0].start >= at(1.55) && br[0].end <= at(2.1));
        CHECK(br[1].start >= at(3.35) && br[1].end <= at(3.9));
    }
    // Bajarlas 12 dB en el proyecto: se divide y solo cambian esos trozos.
    std::string id;
    Project p = projectWithClip(0, int64_t(x.size()), id);
    p.tracks[0].clips[0].gainDb = -2.0f;
    CHECK(attenuateRanges(p, id, br, -12.0f, false, 480) == int(br.size()));
    int low = 0, same = 0;
    for (const Clip& c : p.tracks[0].clips) {
        if (std::fabs(c.gainDb - -14.0f) < 1e-4f) {
            ++low;
            CHECK(c.fadeIn == 480 && c.fadeOut == 480);
        } else if (std::fabs(c.gainDb - -2.0f) < 1e-4f) {
            ++same;
        }
    }
    CHECK(low == int(br.size()) && same == int(br.size()) + 1);
    // Quitarlas: desaparecen esos trozos.
    Project q = projectWithClip(0, int64_t(x.size()), id);
    CHECK(attenuateRanges(q, id, br, 0, true, 480) == int(br.size()));
    CHECK(q.tracks[0].clips.size() == br.size() + 1);
}

TEST(edicion_transitorios_en_su_sitio_y_sin_falsos) {
    auto x = floorNoise(6.0, -65);
    const std::vector<double> times{0.40, 0.90, 1.15, 1.80, 2.43, 3.10};
    const std::vector<double> amps{0.9, 0.5, 0.3, 0.7, 0.25, 0.8};
    for (size_t i = 0; i < times.size(); ++i) addHit(x, times[i], amps[i], uint32_t(100 + i));
    addHit(x, 3.6, 0.02, 99);  // golpe muy flojo (-33 dB respecto al mas fuerte)
    addTone(x, 4.0, 1.8, 330, 0.2, 1.0, 0.012);  // nota sostenida con vibrato: un solo ataque
    const auto tr = transients(x.data(), int64_t(x.size()), kSr, TransientOptions{});
    std::printf("    %zu transitorios:", tr.size());
    for (auto v : tr) std::printf(" %.4f", double(v) / kSr);
    std::printf("\n");
    CHECK(tr.size() == times.size() + 2);
    double worst = 0;
    for (size_t i = 0; i < times.size() && i < tr.size(); ++i) worst = std::max(worst, std::fabs(double(tr[i]) / kSr - times[i]));
    std::printf("    error maximo %.2f ms\n", worst * 1000);
    CHECK(worst < 0.002);
    if (tr.size() == times.size() + 2) CHECK(std::fabs(double(tr.back()) / kSr - 4.0) < 0.012);
    // Separacion minima: dos golpes a 30 ms cuentan como uno.
    auto y = floorNoise(1.0, -65);
    addHit(y, 0.3, 0.8, 1);
    addHit(y, 0.33, 0.8, 2);
    CHECK(transients(y.data(), int64_t(y.size()), kSr, TransientOptions{}).size() == 1);
    // Menos sensibilidad: el golpe flojo (0,25) desaparece antes que los fuertes.
    TransientOptions lo;
    lo.sensitivity = 0.0f;
    const auto tl = transients(x.data(), int64_t(x.size()), kSr, lo);
    CHECK(tl.size() == tr.size() - 1);  // el muy flojo ya no cuenta
}

TEST(edicion_dividir_por_golpes_y_cuantizar) {
    // 120 bpm, rejilla de semicorchea = 6000 muestras. Golpes desplazados de la rejilla.
    const double grid = 6000;
    const std::vector<int64_t> hits{6000 + 700, 12000 - 500, 24000 + 900, 30000 - 300};
    std::string id;
    Project p = projectWithClip(0, 48000, id);
    const int64_t pre = 144;  // 3 ms
    auto ids = splitAt(p, id, hits, pre, 96);
    CHECK(ids.size() == hits.size() + 1);
    CHECK(p.tracks[0].clips.size() == hits.size() + 1);
    // El trozo 0 es lo de antes del primer golpe: no se cuantiza.
    std::vector<std::string> slices(ids.begin() + 1, ids.end());
    const int moved = quantizeSlices(p, slices, pre, grid, 1.0f, [](const std::string&) { return int64_t(1000000); }, 96);
    CHECK(moved == int(hits.size()));
    std::vector<const Clip*> cs;
    for (const auto& s : slices) cs.push_back(p.findClip(s));
    for (size_t i = 0; i < cs.size(); ++i) {
        CHECK(cs[i] != nullptr);
        if (!cs[i]) continue;
        const double t = double(cs[i]->start + pre);
        CHECK(std::fmod(t, grid) == 0.0);
        // El audio del golpe sigue siendo el mismo (offset intacto).
        CHECK(cs[i]->offset == 1000 + hits[i] - pre);
        if (i + 1 < cs.size() && cs[i + 1]) CHECK(cs[i]->end() == cs[i + 1]->start);  // sin huecos ni solapes
    }
    // Rejilla mas gruesa que los golpes (negras con golpes de corchea): ninguno tapa a otro.
    {
        std::string id3;
        Project r = projectWithClip(0, 96000, id3);
        const std::vector<int64_t> eighths{12000 + 300, 24000 - 400, 36000 + 200, 48000 + 500};
        auto ids3 = splitAt(r, id3, eighths, pre, 96);
        std::vector<std::string> sl(ids3.begin() + 1, ids3.end());
        quantizeSlices(r, sl, pre, 24000, 1.0f, [](const std::string&) { return int64_t(1000000); }, 96);
        int64_t last = -1;
        for (const auto& x : sl) {
            const Clip* c = r.findClip(x);
            CHECK(c && c->length >= 2 * pre && c->start > last);
            if (c) last = c->start;
        }
    }
    // Mitad de fuerza: a medio camino.
    Project q = projectWithClip(0, 48000, id);
    auto ids2 = splitAt(q, id, {6000 + 700}, pre, 96);
    quantizeSlices(q, {ids2[1]}, pre, grid, 0.5f, nullptr, 96);
    CHECK(q.findClip(ids2[1])->start + pre == 6000 + 350);
}

namespace {

struct Song {
    std::vector<float> guide, dub;
    std::vector<double> guideOn, dubOn;
};

// Doce silabas con su nota; el doble canta lo mismo con otro timbre, 8 cents alto y cada silaba
// adelantada o atrasada entre 25 y 60 ms (como un segundo intento real).
Song makeSong() {
    Song s;
    const double secs = 6.5;
    s.guide = floorNoise(secs, -70, 3);
    s.dub = floorNoise(secs, -68, 4);
    const double notes[] = {220, 247, 262, 294, 262, 247, 220, 196, 220, 262, 247, 220};
    const double shift[] = {0.040, -0.030, 0.055, -0.045, 0.025, 0.060, -0.050, 0.035, -0.025, 0.045, -0.060, 0.030};
    for (int i = 0; i < 12; ++i) {
        const double t = 0.3 + i * 0.5;
        const double d = 0.34;
        addTone(s.guide, t, d, notes[i], 0.25, 1.0, 0.006);
        addTone(s.dub, t + shift[i], d, notes[i] * std::pow(2.0, 8.0 / 1200.0), 0.2, 1.25, 0.008);
        s.guideOn.push_back(t);
        s.dubOn.push_back(t + shift[i]);
    }
    return s;
}

// Error medio (ms) entre los ataques medidos de 'x' y los esperados.
double onsetError(const std::vector<float>& x, const std::vector<double>& expect) {
    TransientOptions o;
    o.sensitivity = 0.4f;
    const auto tr = transients(x.data(), int64_t(x.size()), kSr, o);
    double s = 0;
    for (double e : expect) {
        double best = 1e9;
        for (auto v : tr) best = std::min(best, std::fabs(double(v) / kSr - e));
        s += best;
    }
    return s / double(expect.size()) * 1000.0;
}

}  // namespace

TEST(edicion_alinear_doble_con_la_voz) {
    const Song s = makeSong();
    const int64_t n = int64_t(s.guide.size());
    AudioBuffer dub;
    dub.allocate(2, n, kSr);
    for (int c = 0; c < 2; ++c) std::copy(s.dub.begin(), s.dub.end(), dub.channels[size_t(c)].begin());
    const double before = onsetError(s.dub, s.guideOn);
    const auto t0 = std::chrono::steady_clock::now();
    const auto r = align(s.guide.data(), n, dub, AlignOptions{});
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(r.ok && r.audio && r.audio->frames == n && r.audio->numChannels() == 2);
    if (!r.ok) return;
    const double after = onsetError(r.audio->channels[0], s.guideOn);
    // El doble sigue siendo el doble: sus ataques ya no estan donde estaban.
    const double stillOld = onsetError(r.audio->channels[0], s.dubOn);
    std::printf("    ataques: antes %.1f ms, despues %.1f ms (respecto a su sitio antiguo %.1f ms); medida DTW %.1f -> %.1f ms "
                "(max antes %.0f); %.0f ms de calculo para %.1f s\n",
                before, after, stillOld, r.beforeMs, r.afterMs, r.beforeMaxMs, ms, double(n) / kSr);
    CHECK(before > 30.0);
    CHECK(after < 8.0);
    CHECK(stillOld > 25.0);
    CHECK(r.beforeMs > 20.0 && r.afterMs < 8.0);
    // Mismo tono: la energia y la nota no cambian (WSOLA no transporta).
    CHECK(std::fabs(rmsDb(r.audio->channels[0], 0, n) - rmsDb(s.dub, 0, n)) < 1.0);
    CHECK(!r.audio->hasNonFinite() && r.audio->peakAbs() < 1.0f);
    // Los dos canales salen iguales si entran iguales.
    bool same = true;
    for (int64_t i = 0; i < n; i += 97) same = same && r.audio->channels[0][size_t(i)] == r.audio->channels[1][size_t(i)];
    CHECK(same);
    // Fuerza 0: queda como estaba.
    AlignOptions zero;
    zero.strength = 0.0f;
    const auto z = align(s.guide.data(), n, dub, zero);
    CHECK(z.ok && onsetError(z.audio->channels[0], s.dubOn) < onsetError(s.dub, s.dubOn) + 0.5);
}

TEST(edicion_alinear_lo_ya_alineado_no_lo_estropea) {
    const Song s = makeSong();
    const int64_t n = int64_t(s.guide.size());
    AudioBuffer g;
    g.allocate(1, n, kSr);
    std::copy(s.guide.begin(), s.guide.end(), g.channels[0].begin());
    const auto r = align(s.guide.data(), n, g, AlignOptions{});
    CHECK(r.ok);
    if (!r.ok) return;
    // Residuo respecto al original (sin los bordes de 20 ms).
    double e = 0, sig = 0;
    for (int64_t i = 960; i < n - 960; ++i) {
        const double d = double(r.audio->channels[0][size_t(i)]) - s.guide[size_t(i)];
        e += d * d;
        sig += double(s.guide[size_t(i)]) * s.guide[size_t(i)];
    }
    const double snr = 10 * std::log10(sig / (e + 1e-20));
    std::printf("    igual con igual: desfase medido %.2f ms, residuo -%.0f dB\n", r.beforeMs, snr);
    CHECK(r.beforeMs < 1.0 && snr > 60.0);
    // Demasiado corto: error claro.
    AudioBuffer tiny;
    tiny.allocate(1, 100, kSr);
    const auto bad = align(s.guide.data(), 100, tiny, AlignOptions{});
    CHECK(!bad.ok && !bad.error.empty());
}

TEST(edicion_alinear_rapido) {
    // 60 s de voz y doble: el calculo tiene que ser mucho mas rapido que el tiempo real.
    std::vector<float> g = floorNoise(60.0, -70, 9), d = floorNoise(60.0, -70, 10);
    for (int i = 0; i < 110; ++i) {
        const double t = 0.3 + i * 0.54;
        addTone(g, t, 0.36, 180 + (i % 7) * 20, 0.25);
        addTone(d, t + ((i % 5) - 2) * 0.02, 0.36, 180 + (i % 7) * 20, 0.22, 1.2);
    }
    AudioBuffer dub;
    dub.allocate(1, int64_t(d.size()), kSr);
    std::copy(d.begin(), d.end(), dub.channels[0].begin());
    const auto t0 = std::chrono::steady_clock::now();
    const auto r = align(g.data(), int64_t(g.size()), dub, AlignOptions{});
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("    60 s alineados en %.2f s (desfase %.1f -> %.1f ms)\n", s, r.beforeMs, r.afterMs);
    CHECK(r.ok && s < 15.0 && r.afterMs < r.beforeMs);
}
