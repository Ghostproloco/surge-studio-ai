#include "services/vocal/vocal_analysis.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "dsp/analysis/loudness.h"
#include "dsp/effects/biquad.h"
#include "dsp/effects/fx_params.h"
#include "dsp/pitch/pitch.h"
#include "services/mastering/mastering.h"

namespace surge::vocal {

namespace {

constexpr double kSilentDb = -100.0;  // por debajo: silencio digital (no cuenta para el ruido de fondo)

double dbPow(double p) { return p > 1e-20 ? 10.0 * std::log10(p) : -200.0; }

double percentile(std::vector<double> v, double q) {
    if (v.empty()) return -200.0;
    std::sort(v.begin(), v.end());
    const double pos = q * double(v.size() - 1);
    const size_t i = size_t(pos);
    const double f = pos - double(i);
    return i + 1 < v.size() ? v[i] * (1 - f) + v[i + 1] * f : v[i];
}

// Filtro de banda: paso alto(s) y paso bajo(s) de 2.o orden en cascada (lo>0 / hi>0 para activarlos).
std::vector<float> bandSignal(const std::vector<float>& x, int sr, double lo, double hi, int order = 2) {
    std::vector<Biquad> st;
    for (int k = 0; k < order; ++k) {
        if (lo > 0) {
            Biquad b;
            b.design(BqType::HighPass, lo, 0.70710678, 0, sr);
            st.push_back(b);
        }
        if (hi > 0 && hi < 0.48 * sr) {
            Biquad b;
            b.design(BqType::LowPass, hi, 0.70710678, 0, sr);
            st.push_back(b);
        }
    }
    std::vector<float> y(x);
    for (auto& b : st)
        for (float& s : y) s = b.tick(s, 0);
    return y;
}

// Energia media por bloque.
std::vector<double> blockPower(const std::vector<float>& x, int64_t block, size_t nBlocks) {
    std::vector<double> p(nBlocks, 0.0);
    for (size_t k = 0; k < nBlocks; ++k) {
        const int64_t a = int64_t(k) * block, b = std::min<int64_t>(a + block, int64_t(x.size()));
        double s = 0;
        for (int64_t i = a; i < b; ++i) s += double(x[size_t(i)]) * x[size_t(i)];
        p[k] = b > a ? s / double(b - a) : 0.0;
    }
    return p;
}

std::vector<double> blockPeakDb(const std::vector<float>& x, int64_t block, size_t nBlocks) {
    std::vector<double> p(nBlocks, -200.0);
    for (size_t k = 0; k < nBlocks; ++k) {
        const int64_t a = int64_t(k) * block, b = std::min<int64_t>(a + block, int64_t(x.size()));
        float m = 0;
        for (int64_t i = a; i < b; ++i) m = std::max(m, std::fabs(x[size_t(i)]));
        p[k] = linToDb(m);
    }
    return p;
}

// Agrupa bloques marcados seguidos en tramos (bloques -> segundos).
std::vector<std::pair<size_t, size_t>> runs(const std::vector<char>& mark, size_t maxGap = 0) {
    std::vector<std::pair<size_t, size_t>> out;
    size_t i = 0;
    while (i < mark.size()) {
        if (!mark[i]) {
            ++i;
            continue;
        }
        size_t j = i;
        while (true) {
            size_t k = j + 1;
            while (k < mark.size() && !mark[k] && k - j <= maxGap) ++k;
            if (k < mark.size() && mark[k] && k - j <= maxGap + 1) {
                j = k;
                continue;
            }
            break;
        }
        out.push_back({i, j});
        i = j + 1;
    }
    return out;
}

std::string fmt(const char* f, double a) {
    char b[160];
    std::snprintf(b, sizeof b, f, a);
    return b;
}
std::string fmt2(const char* f, double a, double b2) {
    char b[200];
    std::snprintf(b, sizeof b, f, a, b2);
    return b;
}

std::string timeText(double s) {
    char b[32];
    const int m = int(s / 60);
    std::snprintf(b, sizeof b, "%d:%04.1f", m, s - 60.0 * m);
    return b;
}

}  // namespace

const char* bandName(int b) {
    static const char* n[kBands] = {"Graves (100-250 Hz)", "Barro (250-600 Hz)", "Medios (0,6-2 kHz)",
                                    "Presencia (2-5 kHz)", "Sibilancia (5-10 kHz)", "Aire (10 kHz+)"};
    return b >= 0 && b < kBands ? n[b] : "";
}

Report analyze(const AudioBuffer& buf, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    Report r;
    auto stop = [&] { return cancel && cancel->load(); };
    auto prog = [&](double f) {
        if (progress) progress->store(f);
    };
    if (buf.frames <= 0 || buf.numChannels() == 0) {
        r.error = "La pista no tiene audio";
        return r;
    }
    const int sr = buf.sampleRate;
    r.sampleRate = sr;
    r.seconds = buf.durationSeconds();
    if (r.seconds < 1.0) {
        r.error = "Hace falta al menos 1 segundo de voz";
        return r;
    }
    // Mono
    std::vector<float> x(size_t(buf.frames), 0.0f);
    const float inv = 1.0f / float(buf.numChannels());
    for (int c = 0; c < buf.numChannels(); ++c) {
        const float* s = buf.channel(c);
        for (int64_t i = 0; i < buf.frames; ++i) x[size_t(i)] += s[i] * inv;
    }
    {
        AudioBuffer mono;
        mono.allocate(1, buf.frames, sr);
        mono.channels[0] = x;
        LevelReport lv = measureLevels(mono);
        r.samplePeakDb = lv.samplePeakDb;
        r.truePeakDb = lv.truePeakDb;
        r.lufs = lv.integratedLufs;
        if (lv.silent) {
            r.error = "La pista está en silencio";
            return r;
        }
    }
    double sum = 0;
    for (float v : x) sum += v;
    r.dcOffset = sum / double(x.size());
    // Recortes: 3+ muestras seguidas en el techo (sobre los canales originales). El techo es -0,1 dBFS o, si la
    // pista llega mas baja (ley de panorama, ganancia de clip), su propio pico: una meseta plana en el pico es un
    // recorte grabado aunque despues se haya bajado el volumen.
    {
        // Tramos de cada canal; despues se unen (el mismo recorte en L y R es un solo caso).
        std::vector<std::pair<int64_t, int64_t>> runs;
        for (int c = 0; c < buf.numChannels(); ++c) {
            const float* s = buf.channel(c);
            float peak = 0.0f;
            for (int64_t i = 0; i < buf.frames; ++i) peak = std::max(peak, std::fabs(s[i]));
            if (peak < 0.05f) continue;
            const float lim = std::min(0.9886f, peak * 0.9995f);
            int64_t run = 0;
            for (int64_t i = 0; i <= buf.frames; ++i) {
                if (i < buf.frames && std::fabs(s[i]) >= lim) {
                    ++run;
                    continue;
                }
                if (run >= 3) runs.push_back({i - run, i});
                run = 0;
            }
        }
        std::sort(runs.begin(), runs.end());
        int64_t lastEnd = -int64_t(sr);
        for (auto& [start, end] : runs) {
            if (start - lastEnd > sr / 100) {  // a mas de 10 ms del anterior: caso nuevo
                ++r.clipEvents;
                if (r.clipTimes.size() < 20) r.clipTimes.push_back({double(start) / sr, double(end) / sr});
            } else if (!r.clipTimes.empty() && r.clipTimes.size() == size_t(r.clipEvents)) {
                r.clipTimes.back().end = std::max(r.clipTimes.back().end, double(end) / sr);
            }
            lastEnd = std::max(lastEnd, end);
        }
    }
    prog(0.05);
    if (stop()) return r;

    // Bloques de 20 ms
    const int64_t block = std::max<int64_t>(1, sr / 50);
    const size_t nb = size_t((buf.frames + block - 1) / block);
    std::vector<double> pTot = blockPower(x, block, nb);
    std::vector<double> dbTot(nb);
    for (size_t k = 0; k < nb; ++k) dbTot[k] = dbPow(pTot[k]);

    struct BandDef {
        double lo, hi;
        int order;
    };
    const BandDef defs[kBands] = {{100, 250, 2}, {250, 600, 2}, {600, 2000, 2},
                                  {2000, 5000, 2}, {5000, 10000, 2}, {10000, 0, 2}};
    std::vector<double> pBand[kBands];
    for (int b = 0; b < kBands; ++b) {
        pBand[b] = blockPower(bandSignal(x, sr, defs[b].lo, defs[b].hi, defs[b].order), block, nb);
        prog(0.05 + 0.04 * (b + 1));
        if (stop()) return r;
    }
    std::vector<double> pRumble = blockPower(bandSignal(x, sr, 0, 100, 2), block, nb);
    prog(0.32);

    // Tono (YIN de SURGE TUNE)
    pitch::Track tr = pitch::analyze(x.data(), int64_t(x.size()), sr, [&](float f) {
        prog(0.32 + 0.4 * f);
        return !stop();
    });
    if (stop()) return r;
    std::vector<char> voiced(nb, 0);
    std::vector<double> midis;
    for (size_t k = 0; k < tr.size(); ++k) {
        if (!tr.voiced(k)) continue;
        midis.push_back(tr.midi[k]);
        const size_t b = size_t(int64_t(k) * tr.hop / block);
        if (b < nb) voiced[b] = 1;
    }
    r.voicedRatio = tr.size() ? double(midis.size()) / double(tr.size()) : 0.0;

    // Ruido de fondo y nivel de la voz
    std::vector<double> nonSilent;
    for (double d : dbTot)
        if (d > kSilentDb) nonSilent.push_back(d);
    r.floorDb = percentile(nonSilent, 0.10);
    r.activeDb = percentile(nonSilent, 0.95);
    // El ruido se oye cuando la voz calla: ratos seguidos, flojos y sin tono. Quien casi no calla los tiene mas bajos que ese
    // percentil, que ahi ya es su propia voz. Si no hay ninguno, no se sabe.
    std::vector<double> hush;
    size_t mute = 0;
    for (size_t k = 0, from = 0, dead = 0; k <= nb; ++k) {
        if (k < nb && dbTot[k] <= kSilentDb) ++dead;
        else mute += dead >= 5 ? dead : 0, dead = 0;
        if (k < nb && !voiced[k] && dbTot[k] > kSilentDb && dbTot[k] < r.floorDb + 4.0) continue;
        if (k - from >= 5) hush.insert(hush.end(), dbTot.begin() + ptrdiff_t(from), dbTot.begin() + ptrdiff_t(k));
        from = k + 1;
    }
    // Y si los huecos estan mudos del todo, lo que suena flojo es ella (un coro de varias voces tampoco da tono).
    const bool noiseSeen = hush.size() > mute && double(hush.size()) * double(block) / sr >= 0.25;
    if (!hush.empty()) r.floorDb = std::min(r.floorDb, percentile(hush, 0.50));
    r.snrDb = r.activeDb - r.floorDb;
    const double voiceGate = std::max(r.floorDb + 10.0, r.activeDb - 40.0);
    std::vector<double> voiceBlocks;
    std::vector<char> isVoice(nb, 0);
    for (size_t k = 0; k < nb; ++k)
        if (dbTot[k] > voiceGate) {
            isVoice[k] = 1;
            voiceBlocks.push_back(dbTot[k]);
        }
    r.voiceRatio = double(voiceBlocks.size()) / double(nb);

    {
        // Picos de las partes cantadas (sin eses, golpes ni recortes sueltos): lo que debe comprimir el compresor.
        std::vector<double> pk = blockPeakDb(x, block, nb), vp, all;
        for (size_t k = 0; k < nb; ++k)
            if (isVoice[k]) {
                all.push_back(pk[k]);
                if (voiced[k]) vp.push_back(pk[k]);
            }
        r.activePeakDb = percentile(vp.size() >= 25 ? vp : all, 0.90);
        r.blockFrames = block;
        r.voicedBlocks.assign(nb, 0);
        for (size_t k = 0; k < nb; ++k) r.voicedBlocks[k] = (vp.size() >= 25 ? voiced[k] : 1) && isVoice[k];
        // Dinamica de lo cantado (sin respiraciones ni eses): percentil 95 - percentil 20 de esos bloques.
        std::vector<double> dv;
        for (size_t k = 0; k < nb; ++k)
            if (r.voicedBlocks[k]) dv.push_back(dbTot[k]);
        r.dynamicsDb = percentile(dv, 0.95) - percentile(dv, 0.20);
    }
    if (midis.size() >= 40) {
        r.pitchOk = true;
        r.lowMidi = float(percentile(midis, 0.05));
        r.highMidi = float(percentile(midis, 0.95));
        r.medianMidi = float(percentile(midis, 0.5));
        std::vector<pitch::Note> notes = pitch::segmentNotes(tr);
        pitch::KeyGuess kg = pitch::detectKey(tr, notes);
        if (kg.ok) {
            r.keyOk = true;
            r.key = kg.key;
            r.scale = int(kg.scale);
            r.keyText = pitch::keyName(kg.key, kg.scale);
        }
        double w = 0, acc = 0;
        for (auto& n : notes) {
            if (n.frames() < 16 || n.center <= 0) continue;  // notas de mas de ~80 ms
            acc += std::fabs(n.center - std::round(n.center)) * 100.0 * n.frames();
            w += n.frames();
        }
        r.meanDetuneCents = w > 0 ? acc / w : 0.0;
        // Una nota que dura y no se va, aunque vibre, es cantada; al hablar, el tono no para de moverse.
        double held = 0;
        const double seconds = double(tr.hop) / sr;
        for (const auto& n : notes) {
            std::vector<double> m;
            for (int k = n.first; k <= n.last; ++k)
                if (tr.voiced(size_t(k))) m.push_back(tr.midi[size_t(k)]);
            if (double(m.size()) * seconds < 0.3) continue;
            const auto half = m.begin() + long(m.size() / 2);
            if (std::fabs(percentile({m.begin(), half}, 0.5) - percentile({half, m.end()}, 0.5)) <= 0.4 && percentile(m, 0.85) - percentile(m, 0.15) <= 1.8) held += double(m.size());
        }
        r.sungRatio = held / double(midis.size());
    }
    prog(0.75);

    // Balance tonal en las partes con tono y voz
    {
        double tot = 0, band[kBands] = {};
        for (size_t k = 0; k < nb; ++k) {
            if (!voiced[k] || !isVoice[k]) continue;
            tot += pTot[k];
            for (int b = 0; b < kBands; ++b) band[b] += pBand[b][k];
        }
        for (int b = 0; b < kBands; ++b) r.bandDb[b] = tot > 0 ? dbPow(band[b] / tot) : -200.0;
    }

    // Sibilancia: sin tono, con voz, >25 % de la energia en 5-10 kHz.
    std::vector<char> sib(nb, 0);
    for (size_t k = 0; k < nb; ++k) {
        if (voiced[k] || !isVoice[k] || pTot[k] <= 0) continue;
        if (pBand[BandSib][k] / pTot[k] > 0.25 && dbTot[k] > r.floorDb + 15.0) sib[k] = 1;
    }
    auto sibRuns = runs(sib, 1);
    r.sibilantEvents = int(sibRuns.size());
    r.sibilantsPerMin = r.sibilantEvents / std::max(r.seconds / 60.0, 1e-9);
    for (auto& s : sibRuns)
        if (r.sibilantRanges.size() < 20)
            r.sibilantRanges.push_back({double(s.first * block) / sr, double((s.second + 1) * block) / sr});
    if (r.sibilantEvents > 0) {
        // Nivel de la banda de eses respecto a la voz, y frecuencia dominante (4-11 kHz en 4 tramos).
        std::vector<double> sLev;
        for (size_t k = 0; k < nb; ++k)
            if (sib[k]) sLev.push_back(dbPow(pBand[BandSib][k]));
        r.sibilanceDb = percentile(sLev, 0.75) - percentile(voiceBlocks, 0.95);
        const double edges[5] = {4000, 5500, 7000, 8500, 11000};
        double best = -1, bestHz = 6500;
        for (int i = 0; i < 4; ++i) {
            auto pb = blockPower(bandSignal(x, sr, edges[i], edges[i + 1], 2), block, nb);
            double e = 0;
            for (size_t k = 0; k < nb; ++k)
                if (sib[k]) e += pb[k];
            e /= (edges[i + 1] - edges[i]);  // densidad: no premiar el tramo mas ancho
            if (e > best) {
                best = e;
                bestHz = std::sqrt(edges[i] * edges[i + 1]);
            }
        }
        r.sibFreqHz = std::clamp(bestHz, 4000.0, 10000.0);
        // Lo que vera el detector del de-esser: pico del paso alto a esa frecuencia.
        auto hp = bandSignal(x, sr, r.sibFreqHz, 0, 1);
        auto pk = blockPeakDb(hp, block, nb);
        std::vector<double> ps, pv;
        for (size_t k = 0; k < nb; ++k) {
            if (sib[k]) ps.push_back(pk[k]);
            if (voiced[k] && isVoice[k]) pv.push_back(pk[k]);
        }
        r.sibBlocks.assign(sib.begin(), sib.end());
        r.sibPeakP75Db = percentile(ps, 0.75);
        r.voicedHfP90Db = percentile(pv, 0.90);
    }
    prog(0.85);
    if (stop()) return r;

    // Plosivas: >50 % de la energia por debajo de 100 Hz en un golpe fuerte.
    std::vector<char> plo(nb, 0);
    for (size_t k = 0; k < nb; ++k)
        if (pTot[k] > 0 && pRumble[k] / pTot[k] > 0.5 && dbPow(pRumble[k]) > r.activeDb - 14.0) plo[k] = 1;
    for (auto& s : runs(plo, 2)) {
        ++r.plosives;
        if (r.plosiveTimes.size() < 20)
            r.plosiveTimes.push_back({double(s.first * block) / sr, double((s.second + 1) * block) / sr});
    }

    // Respiraciones: sin tono, no sibilancia, entre ruido+6 y voz-12, 120-900 ms.
    std::vector<char> br(nb, 0);
    for (size_t k = 0; k < nb; ++k) {
        if (voiced[k] || sib[k] || plo[k]) continue;
        if (dbTot[k] > r.floorDb + 6.0 && dbTot[k] < r.activeDb - 12.0) br[k] = 1;
    }
    for (auto& s : runs(br, 1)) {
        const double len = double((s.second - s.first + 1) * block) / sr;
        if (len < 0.12 || len > 0.9) continue;
        // Que no toque tono a menos de 20 ms por los lados con nivel alto: una respiracion va entre frases.
        ++r.breaths;
        r.breathAll.push_back({double(s.first * block) / sr, double((s.second + 1) * block) / sr});
        if (r.breathRanges.size() < 20)
            r.breathRanges.push_back({double(s.first * block) / sr, double((s.second + 1) * block) / sr});
    }
    prog(0.95);

    // ---- Problemas y sugerencias ----
    auto add = [&](Severity sv, const char* code, std::string text, std::string sug, std::vector<TimeRange> where = {}) {
        r.issues.push_back({sv, code, std::move(text), std::move(sug), std::move(where)});
    };
    if (r.clipEvents > 0)
        add(Severity::Problem, "clip", fmt("%.0f recortes (la señal llega al máximo y se aplana).", r.clipEvents),
            "Un recorte grabado no se arregla bajando el volumen. Si puedes, regraba esas partes con menos ganancia "
            "en la interfaz, o prueba Restaurar audio > Reparar saturación.",
            r.clipTimes);
    if (r.truePeakDb > -1.0 && r.clipEvents == 0)
        add(Severity::Warning, "hot", fmt("Toma muy alta: true peak %.1f dBTP.", r.truePeakDb),
            "Graba con picos alrededor de -10 a -6 dBFS: deja margen para los efectos.");
    if (r.activeDb < -40.0)
        add(Severity::Warning, "low", fmt("Toma muy baja: la voz ronda %.0f dBFS.", r.activeDb),
            "Sube la ganancia de la interfaz al grabar (no el fader): así el ruido queda más lejos.");
    if (r.snrDb < 30.0 && noiseSeen)
        add(r.snrDb < 20.0 ? Severity::Problem : Severity::Warning, "noise",
            fmt2("Ruido de fondo alto: %.0f dBFS (la voz está solo %.0f dB por encima).", r.floorDb, r.snrDb),
            "Usa Restaurar audio > Reducir ruido antes de comprimir (la compresión sube el ruido). La cadena "
            "propuesta añade una puerta suave.");
    if (std::fabs(r.dcOffset) > 0.005)
        add(Severity::Warning, "dc", fmt("Desplazamiento continuo de %.3f (DC).", r.dcOffset),
            "El corte de graves de la cadena lo elimina.");
    if (r.sibilantEvents > 0 && r.sibilanceDb > -12.0)
        add(r.sibilanceDb > -6.0 ? Severity::Problem : Severity::Warning, "sibilance",
            fmt2("Eses fuertes: %.0f por minuto, alrededor de %.1f kHz.", r.sibilantsPerMin, r.sibFreqHz / 1000.0),
            "La cadena pone un de-esser en esa frecuencia con el umbral medido en tus eses.", r.sibilantRanges);
    if (r.plosives > 0)
        add(r.plosives > 5 ? Severity::Warning : Severity::Info, "plosive",
            fmt("%.0f golpes de aire (\"p\", \"b\").", r.plosives),
            "El corte de graves los suaviza; si son muy fuertes, usa un filtro antipop al grabar o recorta ese "
            "trozo con un fundido.",
            r.plosiveTimes);
    if (r.breaths > 0)
        add(Severity::Info, "breath", fmt("%.0f respiraciones entre frases.", r.breaths),
            "Son naturales. Si molestan tras comprimir, baja su ganancia de clip o usa la puerta.", r.breathRanges);
    if (r.pitchOk) {
        if (r.bandDb[BandMud] - r.bandDb[BandPresence] > 12.0)
            add(Severity::Warning, "mud", "Mucho cuerpo entre 250 y 600 Hz frente a la presencia (suena apagada o "
                                          "de caja).",
                "La cadena recorta un poco esa zona y realza la presencia.");
        if (r.bandDb[BandAir] < -38.0)
            add(Severity::Info, "dull", "Poco brillo por encima de 10 kHz.",
                "La cadena sube el aire con una estantería suave (no lo hace si hay eses fuertes).");
        if (r.meanDetuneCents > 25.0)
            add(Severity::Info, "pitch", fmt("Las notas se alejan de media %.0f cents del semitono.", r.meanDetuneCents),
                "Prueba SURGE TUNE o la afinación automática" +
                    std::string(r.keyOk ? " (tonalidad detectada: " + r.keyText + ")." : "."));
    }
    r.ok = true;
    prog(1.0);
    return r;
}

bool soundsLikeVoice(const Report& r) {
    return r.ok && r.pitchOk && r.voiceRatio > 0.25 && r.voicedRatio > 0.55 * r.voiceRatio && r.bandDb[BandMid] > -14 && r.bandDb[BandLow] < r.bandDb[BandMud] + 3;
}

std::vector<std::string> describe(const Report& r) {
    std::vector<std::string> out;
    if (!r.ok) {
        out.push_back("No se pudo analizar: " + r.error);
        return out;
    }
    char b[256];
    std::snprintf(b, sizeof b, "Nivel: %.1f LUFS, pico %.1f dBFS, true peak %.1f dBTP. Voz a %.0f dBFS, ruido de fondo "
                               "%.0f dBFS (%.0f dB de margen).",
                  r.lufs, r.samplePeakDb, r.truePeakDb, r.activeDb, r.floorDb, r.snrDb);
    out.push_back(b);
    if (r.pitchOk) {
        std::snprintf(b, sizeof b, "Tono: de %s a %s (centro %s)%s%s. Desafinación media %.0f cents.",
                      pitch::noteName(r.lowMidi).c_str(), pitch::noteName(r.highMidi).c_str(),
                      pitch::noteName(r.medianMidi).c_str(), r.keyOk ? ", tonalidad " : "",
                      r.keyOk ? r.keyText.c_str() : "", r.meanDetuneCents);
        out.push_back(b);
    } else {
        out.push_back("Tono: no hay suficiente voz cantada o hablada con tono para medirlo.");
    }
    std::snprintf(b, sizeof b, "Dinámica %.0f dB. Eses: %d (%.0f/min, %.1f kHz). Respiraciones: %d. Golpes de aire: %d. "
                               "Recortes: %d.",
                  r.dynamicsDb, r.sibilantEvents, r.sibilantsPerMin, r.sibFreqHz / 1000.0, r.breaths, r.plosives,
                  r.clipEvents);
    out.push_back(b);
    for (auto& i : r.issues) {
        std::string s = (i.severity == Severity::Problem ? "PROBLEMA: " : i.severity == Severity::Warning ? "AVISO: " : "") +
                        i.text;
        if (!i.where.empty()) {
            s += " (";
            for (size_t k = 0; k < i.where.size() && k < 3; ++k) s += (k ? ", " : "") + timeText(i.where[k].start);
            if (i.where.size() > 3) s += "...";
            s += ")";
        }
        out.push_back(s + " " + i.suggestion);
    }
    return out;
}

// ---- Estilos y cadena ----

const char* styleKey(Style s) {
    switch (s) {
        case Style::Urban: return "urbano";
        case Style::Pop: return "pop";
        case Style::RnB: return "rnb";
        case Style::Rap: return "rap";
        case Style::Podcast: return "podcast";
        default: return "";
    }
}

const char* styleName(Style s) {
    switch (s) {
        case Style::Urban: return "Urbano (reggaetón, trap)";
        case Style::Pop: return "Pop";
        case Style::RnB: return "R&B / balada";
        case Style::Rap: return "Rap / hip hop";
        case Style::Podcast: return "Voz hablada / podcast";
        default: return "";
    }
}

bool styleFromText(const std::string& t0, Style& out) {
    std::string t;
    for (char c : t0) t += char(std::tolower(static_cast<unsigned char>(c)));
    auto has = [&](const char* w) { return t.find(w) != std::string::npos; };
    if (has("urban") || has("reggaet") || has("regueton") || has("trap") || has("dembow") || has("perreo"))
        out = Style::Urban;
    else if (has("rnb") || has("r&b") || has("r and b") || has("balada") || has("soul"))
        out = Style::RnB;
    else if (has("rap") || has("hip"))
        out = Style::Rap;
    else if (has("podcast") || has("hablad") || has("locuci") || has("narra"))
        out = Style::Podcast;
    else if (has("pop"))
        out = Style::Pop;
    else
        return false;
    return true;
}

namespace {
struct StyleDef {
    double depthDb;  // cuanto por debajo del nivel de la voz va el umbral del compresor
    double ratio, attackMs, releaseMs;
    double presenceDb, airDb;
    double tuneSpeedMs;
};
StyleDef styleDef(Style s) {
    switch (s) {
        case Style::Urban: return {9, 4.0, 6, 90, 2.0, 3.0, 5};
        case Style::Pop: return {7, 3.0, 10, 110, 2.0, 2.5, 25};
        case Style::RnB: return {6, 2.5, 15, 150, 1.5, 2.0, 45};
        case Style::Rap: return {10, 4.5, 4, 80, 2.5, 2.0, 5};
        case Style::Podcast: return {8, 3.0, 8, 120, 1.5, 1.0, 50};
        default: return {7, 3.0, 10, 110, 2.0, 2.0, 25};
    }
}
}  // namespace

ChainPlan planChain(const Report& r, const ChainOptions& o) {
    ChainPlan plan;
    if (!r.ok) {
        plan.error = r.error.empty() ? "Analiza la pista antes" : r.error;
        return plan;
    }
    using namespace fxp;
    const StyleDef sd = styleDef(o.style);
    auto add = [&](FxType t) -> Effect& {
        Effect e;
        e.type = t;
        e.params = fxDefaults(t);
        plan.chain.push_back(e);
        return plan.chain.back();
    };
    auto setp = [](Effect& e, int i, double v) { e.params[size_t(i)] = fxClampParam(e.type, i, float(v)); };

    // 0. Afinacion automatica (antes de todo: trabaja mejor con la voz sin comprimir).
    if (o.autotune) {
        if (r.keyOk) {
            Effect& t = add(FxType::Tune);
            setp(t, TuneKey, r.key);
            setp(t, TuneScale, r.scale);
            setp(t, TuneSpeed, sd.tuneSpeedMs);
            plan.notes.push_back("Afinación automática en " + r.keyText +
                                 fmt(" con %.0f ms de velocidad (", sd.tuneSpeedMs) + styleName(o.style) + ").");
        } else {
            plan.notes.push_back("Sin afinación automática: no se pudo detectar la tonalidad de la toma.");
        }
    }
    // 1. Puerta suave si el ruido es alto.
    if (o.gate && r.snrDb < 30.0 && r.floorDb > -200) {
        Effect& g = add(FxType::Gate);
        setp(g, GateThr, r.floorDb + 8.0);
        setp(g, GateRange, 12.0);
        setp(g, GateRel, 180.0);
        plan.notes.push_back(fmt2("Puerta suave: umbral %.0f dBFS (ruido de fondo + 8 dB), atenúa %.0f dB.",
                                  r.floorDb + 8.0, 12.0));
    }
    // 2. EQ de limpieza
    {
        Effect& e = add(FxType::Eq);
        double hpf = 80.0;
        if (o.style == Style::Podcast)
            hpf = 80.0;
        else if (r.pitchOk)
            hpf = std::clamp(pitch::midiToHz(r.lowMidi) * 0.7, 60.0, 140.0);
        if (r.plosives > 3) hpf = std::min(hpf + 15.0, 160.0);
        setp(e, EqHpf, hpf);
        double mud = -1.5;
        if (r.pitchOk) {
            const double excess = (r.bandDb[BandMud] - r.bandDb[BandPresence]) - 8.0;
            mud = -std::clamp(1.0 + excess * 0.5, 1.0, 4.0);
        }
        setp(e, EqP1F, 350.0);
        setp(e, EqP1G, mud);
        setp(e, EqP1Q, 1.2);
        plan.notes.push_back(fmt2("EQ de limpieza: corte de graves en %.0f Hz y %.1f dB en 350 Hz.", hpf, mud) +
                             (r.plosives > 3 ? " Corte algo más alto por los golpes de aire." : ""));
    }
    // 3. Compresor segun el estilo y la dinamica medida.
    {
        Effect& c = add(FxType::Compressor);
        double ratio = sd.ratio + (r.dynamicsDb > 18.0 ? 1.0 : 0.0);
        // El detector del compresor SURGE sigue los picos: el umbral se mide sobre el pico de la voz.
        const double thr = std::clamp(r.activePeakDb - sd.depthDb, -50.0, -3.0);
        setp(c, CompThr, thr);
        setp(c, CompRatio, ratio);
        setp(c, CompAtk, sd.attackMs);
        setp(c, CompRel, sd.releaseMs);
        // Ganancia de salida: aproximadamente la mitad de la reduccion en las partes fuertes.
        const double gr = sd.depthDb * (1.0 - 1.0 / ratio);
        setp(c, CompMakeup, std::round(gr * 0.5 * 2.0) / 2.0);
        plan.notes.push_back(fmt2("Compresor %.1f:1 con umbral %.0f dBFS", ratio, thr) +
                             fmt(" (picos de la voz en %.0f dBFS; dinámica medida ", r.activePeakDb) +
                             fmt("%.0f dB).", r.dynamicsDb));
    }
    // 4. De-esser despues del compresor (la ganancia de salida sube las eses); umbral medido en las eses.
    {
        Effect& d = add(FxType::DeEsser);
        setp(d, DsFreq, r.sibFreqHz);
        double thr = -30.0, range = 6.0;
        if (r.sibilantEvents > 0 && r.sibPeakP75Db > -200) {
            // Actua en las eses fuertes y deja las vocales: por encima de sus agudos (p90 + 1 dB).
            thr = std::max(r.sibPeakP75Db - 6.0, r.voicedHfP90Db + 1.0);
            thr = std::min(thr, r.sibPeakP75Db - 1.0);
            range = r.sibilanceDb > -6.0 ? 10.0 : (r.sibilanceDb > -12.0 ? 7.0 : 4.0);
        }
        setp(d, DsThr, thr);
        setp(d, DsRange, range);
        plan.notes.push_back(fmt2("De-esser en %.1f kHz, umbral %.0f dB", r.sibFreqHz / 1000.0, thr) +
                             fmt(" (medido en tus eses), reducción máxima %.0f dB.", range));
    }
    // 5. EQ de tono: presencia y aire.
    {
        Effect& e = add(FxType::Eq);
        double pres = sd.presenceDb, air = sd.airDb;
        if (r.pitchOk && r.bandDb[BandPresence] - r.bandDb[BandMid] > 0.0) pres = std::max(0.0, pres - 1.0);
        if (r.sibilanceDb > -6.0) air = std::min(air, 1.0);  // no realzar eses ya fuertes
        if (r.snrDb < 25.0) air = std::min(air, 1.0);         // ni el ruido
        setp(e, EqP3F, o.style == Style::Podcast ? 3000.0 : 3500.0);
        setp(e, EqP3G, pres);
        setp(e, EqP3Q, 0.8);
        setp(e, EqHsF, 10000.0);
        setp(e, EqHsG, air);
        plan.notes.push_back(fmt2("EQ de tono: +%.1f dB de presencia y +%.1f dB de aire.", pres, air));
    }
    if (int(plan.chain.size()) > kMaxInserts) {
        plan.chain.resize(size_t(kMaxInserts));
    }
    plan.ok = true;
    return plan;
}

namespace {
// Sonoridad de la mezcla a mono (la misma medida que analyze()).
double monoLufs(const AudioBuffer& b) {
    AudioBuffer m;
    m.allocate(1, b.frames, b.sampleRate);
    const float inv = 1.0f / float(std::max(1, b.numChannels()));
    for (int c = 0; c < b.numChannels(); ++c)
        for (int64_t i = 0; i < b.frames; ++i) m.channels[0][size_t(i)] += b.channel(c)[i] * inv;
    return integratedLoudness(m);
}
}  // namespace

namespace {
// Percentil 90 del pico de los bloques cantados (mismo criterio que activePeakDb) en otra version del audio.
double voicedPeak(const AudioBuffer& b, const Report& r) {
    std::vector<double> v;
    const size_t nb = r.voicedBlocks.size();
    for (size_t k = 0; k < nb; ++k) {
        if (!r.voicedBlocks[k]) continue;
        const int64_t a = int64_t(k) * r.blockFrames, e = std::min<int64_t>(a + r.blockFrames, b.frames);
        float m = 0;
        for (int c = 0; c < b.numChannels(); ++c)
            for (int64_t i = a; i < e; ++i) m = std::max(m, std::fabs(b.channel(c)[i]));
        v.push_back(linToDb(m));
    }
    return percentile(v, 0.90);
}
}  // namespace

namespace {
// Lo que ve el detector del de-esser en otra version del audio: percentil del pico del paso alto en unos bloques.
double hfPeak(const AudioBuffer& b, const Report& r, const std::vector<unsigned char>& mask, double pct) {
    std::vector<float> x(size_t(b.frames), 0.0f);
    const float inv = 1.0f / float(std::max(1, b.numChannels()));
    for (int c = 0; c < b.numChannels(); ++c)
        for (int64_t i = 0; i < b.frames; ++i) x[size_t(i)] += b.channel(c)[i] * inv;
    const size_t nb = std::min(mask.size(), size_t((b.frames + r.blockFrames - 1) / r.blockFrames));
    auto pk = blockPeakDb(bandSignal(x, b.sampleRate, r.sibFreqHz, 0, 1), r.blockFrames, nb);
    std::vector<double> v;
    for (size_t k = 0; k < nb; ++k)
        if (mask[k]) v.push_back(pk[k]);
    return v.empty() ? -300.0 : percentile(v, pct);
}
}  // namespace

void simulate(const AudioBuffer& raw, const Report& rep, double bpm, ChainPlan& plan, const std::atomic<bool>* cancel) {
    if (!plan.ok || plan.chain.empty()) return;
    // Umbral del compresor medido en lo que le llega (la EQ de limpieza y el de-esser cambian los picos).
    for (size_t i = 0; i < plan.chain.size(); ++i) {
        Effect& c = plan.chain[i];
        if (c.type != FxType::Compressor || i == 0 || rep.voicedBlocks.empty()) continue;
        std::vector<Effect> pre(plan.chain.begin(), plan.chain.begin() + long(i));
        auto in = applyChain(raw, pre, bpm, nullptr, cancel);
        if (!in || (cancel && cancel->load())) return;
        const double pk = voicedPeak(*in, rep);
        const double depth = pk > -200 ? rep.activePeakDb - c.params[fxp::CompThr] : 0.0;
        if (pk > -200 && std::fabs(pk - rep.activePeakDb) > 0.5) {
            c.params[fxp::CompThr] = fxClampParam(c.type, fxp::CompThr, float(pk - depth));
            plan.notes.push_back(fmt2("Umbral del compresor ajustado a %.0f dBFS: tras la EQ los picos de la voz llegan a "
                                      "%.0f dBFS (medido).",
                                      c.params[fxp::CompThr], pk));
        }
        break;
    }
    auto out = applyChain(raw, plan.chain, bpm, nullptr, cancel);
    if (!out || (cancel && cancel->load())) return;
    // La voz debe salir igual de fuerte que entro (no descolocar la mezcla): se mide y se corrige con la
    // ganancia de salida del compresor (los efectos de despues son lineales). Luego se vuelve a medir.
    const double before = monoLufs(raw), first = monoLufs(*out);
    for (Effect& e : plan.chain) {
        if (e.type != FxType::Compressor || before < -70.0 || first < -70.0) continue;
        const float old = e.params[fxp::CompMakeup];
        const double want = old + (before - first);
        e.params[fxp::CompMakeup] = fxClampParam(e.type, fxp::CompMakeup, float(want));
        if (std::fabs(e.params[fxp::CompMakeup] - old) > 0.05f) {
            plan.notes.push_back(fmt("Ganancia de salida del compresor: %+.1f dB, medida para que la voz salga igual de "
                                     "fuerte que entra.",
                                     e.params[fxp::CompMakeup]));
            out = applyChain(raw, plan.chain, bpm, nullptr, cancel);
            if (!out || (cancel && cancel->load())) return;
        }
        break;
    }
    // Umbral del de-esser medido en lo que le llega (compresor y ganancia de salida suben las eses).
    for (size_t i = 0; i < plan.chain.size(); ++i) {
        Effect& d = plan.chain[i];
        if (d.type != FxType::DeEsser || i == 0 || rep.sibBlocks.empty() || rep.sibPeakP75Db < -200) continue;
        std::vector<Effect> pre(plan.chain.begin(), plan.chain.begin() + long(i));
        auto in = applyChain(raw, pre, bpm, nullptr, cancel);
        if (!in || (cancel && cancel->load())) return;
        const double s75 = hfPeak(*in, rep, rep.sibBlocks, 0.75), v90 = hfPeak(*in, rep, rep.voicedBlocks, 0.90);
        if (s75 < -200 || v90 < -200) break;
        const double thr = std::min(std::max(s75 - 6.0, v90 + 1.0), s75 - 1.0);
        if (std::fabs(thr - d.params[fxp::DsThr]) > 0.5) {
            d.params[fxp::DsThr] = fxClampParam(d.type, fxp::DsThr, float(thr));
            plan.notes.push_back(fmt2("Umbral del de-esser ajustado a %.0f dB: tras el compresor tus eses llegan a %.0f dB "
                                      "(medido).",
                                      d.params[fxp::DsThr], s75));
            out = applyChain(raw, plan.chain, bpm, nullptr, cancel);
            if (!out || (cancel && cancel->load())) return;
        }
        break;
    }
    Report after = analyze(*out, cancel);
    if (!after.ok) return;
    plan.simulated = true;
    plan.lufsAfter = after.lufs;
    plan.truePeakAfter = after.truePeakDb;
    plan.dynamicsAfter = after.dynamicsDb;
    plan.sibilanceAfter = after.sibilanceDb;
    if (after.truePeakDb > -1.0)
        plan.notes.push_back(fmt("Picos de %.1f dBTP en la pista con la cadena (antes del fader). La mezcla interna no "
                                 "recorta; el fader o el mastering los dejan por debajo de 0 al exportar.",
                                 after.truePeakDb));
}

Project rawSoloProject(const Project& p, const std::string& trackId) {
    Project s = p;
    s.masterInserts.clear();
    s.masterVolumeDb = 0.0f;
    s.mastering = MasteringInfo{};
    for (Track& t : s.tracks) {
        t.solo = false;
        t.mute = t.id != trackId;
        if (t.id == trackId) {
            t.volumeDb = 0.0f;
            t.pan = 0.0f;
            t.volumeAuto.clear();
            t.paramAuto.clear();
            t.sends.clear();
            t.outputBus.clear();
            t.inserts.clear();
        }
    }
    return s;
}

}  // namespace surge::vocal
