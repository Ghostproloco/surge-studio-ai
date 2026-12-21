// Pruebas de grabacion: captura alineada, cuenta previa, metronomo, monitorizacion y
// medicion de latencia con un retardo simulado (bucle salida -> entrada por software).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <vector>

#include "dsp/analysis/latency.h"
#include "engine/audio/audio_engine.h"
#include "engine/audio/media_decoder.h"
#include "services/export/wav_writer.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {
// Entrada sintetica: rampa conocida, para comprobar que la captura no pierde ni repite muestras.
float rampAt(int64_t i, int c) { return float((i * 7 + c * 3) % 1000) / 1000.0f - 0.5f; }

void fillRamp(std::vector<float>& in, int64_t start, int frames) {
    in.resize(size_t(frames) * 2);
    for (int i = 0; i < frames; ++i) {
        in[2 * size_t(i)] = rampAt(start + i, 0);
        in[2 * size_t(i) + 1] = rampAt(start + i, 1);
    }
}
}  // namespace

TEST(cola_spsc_conserva_orden_al_dar_la_vuelta) {
    SpscFloatRing ring(16);
    std::vector<float> got;
    float v = 0;
    for (int round = 0; round < 10; ++round) {
        float data[7];
        for (float& d : data) d = v++;
        CHECK(ring.write(data, 7) == 7);
        float out[7];
        CHECK(ring.read(out, 7) == 7);
        got.insert(got.end(), out, out + 7);
    }
    bool ok = true;
    for (size_t i = 0; i < got.size(); ++i) ok = ok && got[i] == float(i);
    CHECK(ok);
    float big[20] = {};
    CHECK(ring.write(big, 20) == 16);  // llena: no sobrescribe
    CHECK(ring.available() == 16);
}

TEST(grabacion_captura_todo_desde_la_posicion_de_inicio) {
    AudioEngine e;
    e.seek(4800);
    e.setRecording(true);
    e.play();
    std::vector<float> out(2048), in;
    int64_t fed = 0;
    for (int b = 0; b < 20; ++b) {
        fillRamp(in, fed, 1024);
        e.audioCallback(out.data(), in.data(), 1024);
        fed += 1024;
    }
    CHECK(e.recordStartPosition() == 4800);
    std::vector<float> cap;
    e.drainCapture(cap);
    CHECK(cap.size() == size_t(fed) * 2);
    bool ok = true;
    for (int64_t i = 0; i < fed && ok; ++i) ok = cap[2 * size_t(i)] == rampAt(i, 0) && cap[2 * size_t(i) + 1] == rampAt(i, 1);
    CHECK(ok);
    CHECK(e.droppedCaptureFrames() == 0);
    e.setRecording(false);
    fillRamp(in, fed, 1024);
    e.audioCallback(out.data(), in.data(), 1024);
    cap.clear();
    CHECK(e.drainCapture(cap) == 0);
}

TEST(grabacion_detenida_no_captura) {
    AudioEngine e;
    e.setRecording(true);  // armado pero sin reproducir
    std::vector<float> out(1024), in;
    fillRamp(in, 0, 512);
    e.audioCallback(out.data(), in.data(), 512);
    std::vector<float> cap;
    CHECK(e.drainCapture(cap) == 0);
    CHECK(e.recordStartPosition() == -1);
}

TEST(cuenta_previa_suena_sin_avanzar_ni_grabar) {
    AudioEngine e;
    e.setMetronome(false, 120.0, 4, 0.0f);  // la cuenta previa suena aunque el metronomo este apagado
    e.setRecording(true);
    const int64_t countIn = 48000 * 2;  // 4 tiempos a 120 ppm
    e.playWithCountIn(countIn);
    std::vector<float> out(2 * 1000), in;
    int64_t fed = 0;
    double clickEnergy = 0;
    while (fed < countIn) {
        const int n = int(std::min<int64_t>(1000, countIn - fed));
        fillRamp(in, fed, n);
        e.audioCallback(out.data(), in.data(), n);
        for (int i = 0; i < n * 2; ++i) clickEnergy += double(out[size_t(i)]) * out[size_t(i)];
        fed += n;
        CHECK(e.position() == 0);
    }
    CHECK(clickEnergy > 1.0);
    std::vector<float> cap;
    CHECK(e.drainCapture(cap) == 0);  // nada de la cuenta previa en la toma
    CHECK(!e.inCountIn());
    fillRamp(in, fed, 1000);
    e.audioCallback(out.data(), in.data(), 1000);
    CHECK(e.position() == 1000);
    CHECK(e.recordStartPosition() == 0);
    CHECK(e.drainCapture(cap) == 2000);
    CHECK(cap[0] == rampAt(fed, 0));
}

TEST(metronomo_suena_en_cada_tiempo) {
    AudioEngine e;
    e.setMetronome(true, 120.0, 4, 0.0f);
    e.play();
    std::vector<float> all;
    std::vector<float> out(2 * 512);
    for (int b = 0; b < 200; ++b) {  // ~2,1 s
        e.audioCallback(out.data(), 512);
        all.insert(all.end(), out.begin(), out.end());
    }
    auto energy = [&](int64_t from, int64_t to) {
        double s = 0;
        for (int64_t i = from; i < to; ++i) s += double(all[2 * size_t(i)]) * all[2 * size_t(i)];
        return s;
    };
    CHECK(energy(512, 1440) > 0.1);       // clic del tiempo 1 (tras la rampa del primer bloque)
    CHECK(energy(1440, 24000) < 1e-9);    // silencio entre clics
    CHECK(energy(24000, 25440) > 0.1);    // tiempo 2
    CHECK(energy(72000, 73440) > 0.1);    // tiempo 4
    // El primer tiempo del compas es mas agudo: mas cruces por cero que el tiempo 2.
    auto crossings = [&](int64_t from) {
        int c = 0;
        for (int64_t i = from + 1; i < from + 1440; ++i)
            if ((all[2 * size_t(i)] >= 0) != (all[2 * size_t(i - 1)] >= 0)) ++c;
        return c;
    };
    CHECK(crossings(96000) > crossings(24000));
}

TEST(monitorizacion_suma_la_entrada_a_la_salida) {
    AudioEngine e;
    std::vector<float> out(2 * 256), in(2 * 256, 0.25f);
    e.audioCallback(out.data(), in.data(), 256);
    CHECK(out[10] == 0.0f);
    e.setMonitoring(true, -6.0f);
    e.audioCallback(out.data(), in.data(), 256);
    CHECK_NEAR(out[10], 0.25 * std::pow(10.0, -6.0 / 20.0), 1e-4);
    float l = 0, r = 0;
    e.takeInputPeaks(l, r);
    CHECK_NEAR(l, 0.25, 1e-6);
    CHECK_NEAR(r, 0.25, 1e-6);
    e.takeInputPeaks(l, r);
    CHECK(l == 0.0f);
}

TEST(latencia_detecta_retardo_simulado) {
    auto t = makeLatencyTestSignal(48000);
    const int64_t delay = 1234;
    std::vector<float> cap(size_t(t.signal.frames + t.maxLatency + 4800), 0.0f);
    uint32_t s = 12345;
    for (size_t i = 0; i < cap.size(); ++i) {
        s = s * 1664525u + 1013904223u;
        cap[i] = (float(s >> 8) / 16777216.0f - 0.5f) * 0.02f;  // ruido de fondo
        const int64_t k = int64_t(i) - delay;
        if (k >= 0 && k < t.signal.frames) cap[i] += -0.3f * t.signal.channels[0][size_t(k)];  // invertida y atenuada
    }
    auto r = measureLatency(t, cap);
    CHECK(r.valid);
    CHECK(r.frames == delay);
    CHECK(r.inverted);
    CHECK(r.burstsFound == r.burstsTotal);
    CHECK_NEAR(r.ms, 1234.0 / 48.0, 1e-9);
}

TEST(latencia_sin_senal_no_se_da_por_medida) {
    auto t = makeLatencyTestSignal(48000);
    std::vector<float> cap(size_t(t.signal.frames + t.maxLatency), 0.0f);
    uint32_t s = 7;
    for (auto& v : cap) {
        s = s * 1664525u + 1013904223u;
        v = (float(s >> 8) / 16777216.0f - 0.5f) * 0.2f;
    }
    auto r = measureLatency(t, cap);
    CHECK(!r.valid);
    CHECK(!r.message.empty());
}

TEST(latencia_por_el_motor_con_bucle_simulado) {
    // Bucle salida -> entrada con un retardo fijo, en bloques como un dispositivo real.
    AudioEngine e;
    auto t = makeLatencyTestSignal(48000);
    const int delay = 777, block = 256;
    std::deque<float> line(size_t(delay) * 2, 0.0f);
    e.startLatencyTest(&t.signal, t.maxLatency + 4800);
    std::vector<float> out(size_t(block) * 2), in(size_t(block) * 2), cap;
    int guard = 0;
    // El primer bloque de entrada se entrega antes de conocer la salida (como en un duplex real).
    while (e.latencyTestRunning() && guard++ < 10000) {
        for (int i = 0; i < block * 2; ++i) in[size_t(i)] = line[size_t(i)];
        e.audioCallback(out.data(), in.data(), block);
        for (int i = 0; i < block * 2; ++i) {
            line.pop_front();
            line.push_back(out[size_t(i)]);
        }
        e.drainCapture(cap);
    }
    CHECK(!e.latencyTestRunning());
    auto r = measureLatency(t, strongestChannel(cap));
    CHECK(r.valid);
    CHECK(r.frames == delay);
    CHECK(!r.inverted);
}

TEST(tomas_sin_loop_compensan_la_latencia) {
    auto s = edit::recordSegments(48000, 300, 48300, false, 0, 0, 100);
    CHECK(s.size() == 1);
    CHECK(s[0].start == 48000 && s[0].offset == 300 && s[0].length == 48000);
    CHECK(edit::recordSegments(0, 500, 400, false, 0, 0, 1).empty());  // todo era latencia
}

TEST(tomas_con_loop_una_por_vuelta) {
    // Loop de 1000 a 2000, se empieza en 1500; latencia 10; 2 vueltas y media tras el primer tramo.
    auto s = edit::recordSegments(1500, 10, 10 + 500 + 1000 + 1000 + 300, true, 1000, 2000, 100);
    CHECK(s.size() == 4);
    CHECK(s[0].start == 1500 && s[0].offset == 10 && s[0].length == 500);
    CHECK(s[1].start == 1000 && s[1].offset == 510 && s[1].length == 1000);
    CHECK(s[2].start == 1000 && s[2].offset == 1510 && s[2].length == 1000);
    CHECK(s[3].start == 1000 && s[3].offset == 2510 && s[3].length == 300);
    // El ultimo tramo demasiado corto se descarta.
    auto s2 = edit::recordSegments(1000, 0, 2050, true, 1000, 2000, 100);
    CHECK(s2.size() == 2);
}

TEST(tomas_crea_grupo_y_elige) {
    Project p;
    p.sampleRate = 48000;
    auto old = mediaFrom(constant(1, 3000, 48000, 0.1f), "vieja.wav");
    auto rec = mediaFrom(constant(1, 5000, 48000, 0.2f), "toma.wav");
    std::string tid = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    std::string oldId = edit::addClip(p, tid, *old, 1200);  // 1200..4200, dentro del loop
    auto segs = edit::recordSegments(1000, 0, 4500, true, 1000, 4000, 100);
    CHECK(segs.size() == 2);  // 3000 + 1500
    auto ids = edit::addRecordedTakes(p, tid, *rec, segs, "Voz");
    CHECK(ids.size() == 2);
    const Clip* a = p.findClip(ids[0]);
    const Clip* b = p.findClip(ids[1]);
    CHECK(a && b);
    CHECK(!a->muted);  // la unica vuelta completa
    CHECK(b->muted);
    CHECK(a->takeGroup == b->takeGroup && !a->takeGroup.empty());
    const Clip* o = p.findClip(oldId);
    CHECK(o->end() > 4000);  // no queda tapado del todo: sigue sonando y fuera del grupo
    CHECK(!o->muted && o->takeGroup.empty());
    auto alts = edit::takeAlternatives(p, ids[1]);
    CHECK(alts.size() == 2 && alts[0] == ids[0] && alts[1] == ids[1]);
    CHECK(edit::chooseTake(p, ids[1]));
    CHECK(p.findClip(ids[0])->muted && !p.findClip(ids[1])->muted);
    CHECK(!edit::chooseTake(p, oldId));

    // Segunda grabacion que tapa por completo la anterior: todo al mismo grupo, numeracion seguida.
    auto ids2 = edit::addRecordedTakes(p, tid, *rec, edit::recordSegments(1000, 0, 3000, false, 0, 0, 1), "Voz");
    CHECK(ids2.size() == 1);
    const Clip* c = p.findClip(ids2[0]);
    CHECK(c->takeNo == 3 && !c->muted);
    CHECK(p.findClip(ids[0])->muted && p.findClip(ids[1])->muted);
    CHECK(p.findClip(ids[0])->takeGroup == c->takeGroup);
}

TEST(toma_wav_incremental_es_valida_y_completa) {
    auto dir = tempDir("toma");
    fs::path f = dir / "toma.wav";
    WavStreamWriter w;
    std::string err;
    CHECK(w.open(f, 2, 48000, err));
    std::vector<float> in;
    int64_t fed = 0;
    for (int b = 0; b < 150; ++b) {
        fillRamp(in, fed, 512);
        CHECK(w.append(in.data(), 512));
        fed += 512;
    }
    // Antes de cerrar ya es legible (cabecera actualizada cada segundo).
    {
        std::string e2;
        MediaInfo info;
        auto mid = decodeMedia(f, 0, e2, nullptr, &info);
        CHECK(mid != nullptr);
        CHECK(mid && mid->frames >= 48000 && mid->frames <= fed);
    }
    CHECK(w.close(err));
    MediaInfo info;
    auto back = decodeMedia(f, 0, err, nullptr, &info);
    CHECK(back && back->frames == fed && back->numChannels() == 2 && back->sampleRate == 48000);
    bool ok = back != nullptr;
    for (int64_t i = 0; ok && i < fed; ++i)
        ok = back->channel(0)[i] == rampAt(i, 0) && back->channel(1)[i] == rampAt(i, 1);
    CHECK(ok);
}

TEST(toma_por_bucle_simulado_queda_en_el_tiempo_exacto) {
    // Metronomo + cuenta previa sonando por un "cable" con retardo D: tras compensar D, cada clic
    // de la toma debe caer exactamente en su tiempo. Bloques de tamano raro para cruzar limites.
    for (int block : {256, 333, 1024}) {
        AudioEngine e;
        const int D = 1501;
        e.setMetronome(true, 120.0, 4, 0.0f);
        e.setRecording(true);
        e.playWithCountIn(48000);  // dos tiempos de cuenta previa
        std::deque<float> line(size_t(D) * 2, 0.0f);
        std::vector<float> out(size_t(block) * 2), in(size_t(block) * 2), cap;
        for (int64_t done = 0; done < 48000 + 3 * 24000 + D; done += block) {
            for (int i = 0; i < block * 2; ++i) in[size_t(i)] = line[size_t(i)];
            e.audioCallback(out.data(), in.data(), block);
            for (int i = 0; i < block * 2; ++i) {
                line.pop_front();
                line.push_back(out[size_t(i)]);
            }
            e.drainCapture(cap);
        }
        CHECK(e.recordStartPosition() == 0);
        auto segs = edit::recordSegments(e.recordStartPosition(), D, int64_t(cap.size() / 2), false, 0, 0, 1);
        CHECK(segs.size() == 1);
        std::vector<int64_t> onsets;
        for (int64_t j = 0; segs.size() == 1 && j < segs[0].length; ++j)
            if (std::fabs(cap[2 * size_t(segs[0].offset + j)]) > 1e-4f) {
                onsets.push_back(segs[0].start + j);
                j += 12000;
            }
        CHECK(onsets.size() >= 3);
        bool ok = !onsets.empty();
        // El clic es un seno que empieza en 0: la primera muestra distinta de cero es la 1 de cada tiempo.
        for (size_t k = 0; k < onsets.size(); ++k) ok = ok && onsets[k] == int64_t(k) * 24000 + 1;
        CHECK(ok);
        if (!ok)
            for (auto o : onsets) std::printf("    bloque %d: clic en %lld\n", block, (long long)o);
        // El primer clic tras la cuenta previa suena entero (sin la rampa de arranque del transporte).
        float firstPeak = 0;
        for (int j = 0; j < 1440 && segs.size() == 1; ++j)
            firstPeak = std::max(firstPeak, std::fabs(cap[2 * size_t(segs[0].offset + j)]));
        CHECK(firstPeak > 0.3f);
    }
}
