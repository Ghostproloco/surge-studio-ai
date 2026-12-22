// Pruebas de grabacion: captura alineada, cuenta previa, metronomo, monitorizacion y
// medicion de latencia con un retardo simulado (bucle salida -> entrada por software).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <vector>

#include "services/projects/project_io.h"
#include "dsp/analysis/latency.h"
#include "engine/audio/audio_engine.h"
#include "engine/audio/media_decoder.h"
#include "engine/rendering/renderer.h"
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

TEST(cola_spsc_que_crece_no_pierde_nada) {
    SpscFloatRing ring(16, 128);
    std::vector<float> in, got(200);
    for (int i = 0; i < 128; ++i) in.push_back(float(i));
    float skip[5];
    CHECK(ring.write(in.data(), 5) == 5 && ring.read(skip, 5) == 5);  // para que dé la vuelta
    CHECK(ring.write(in.data(), 10) == 10);
    CHECK(ring.write(in.data() + 10, 90) == 90);  // crece con lo que ya había dentro
    CHECK(ring.write(nullptr, 3) == 3);           // silencio
    CHECK(ring.write(in.data() + 103, 60) == 25);  // hasta su límite
    CHECK((ring.read(got.data(), 200)) == (size_t(128)));
    bool ok = true;
    for (size_t i = 0; i < 128; ++i) ok = ok && got[i] == (i >= 100 && i < 103 ? 0.0f : float(i));
    CHECK(ok);
}

TEST(grabacion_que_desborda_no_se_descoloca) {
    // Nadie recoge lo grabado durante un rato (la ventana tapada, el equipo ahogado): se pierde un trozo, pero lo que viene
    // después sigue en su sitio, con uno y con dos canales.
    for (int ch : {1, 2}) {
        AudioEngine e;
        e.setInputChannels(ch);
        e.setRecording(true);
        e.play();
        const int n = 48000;
        const int64_t blocks = (int64_t(1) << 22) / (n * ch) + 3;
        std::vector<float> out(size_t(n) * 2), in(size_t(n) * size_t(ch)), got;
        for (int64_t b = 0; b < blocks; ++b) {
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < ch; ++c) in[size_t(i * ch + c)] = rampAt(b * n + i, c) + 2;  // nunca cero: el silencio se distingue
            e.audioCallback(out.data(), in.data(), n);
        }
        e.drainCapture(got);
        for (int64_t b = blocks; b < blocks + 2; ++b) {
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < ch; ++c) in[size_t(i * ch + c)] = rampAt(b * n + i, c) + 2;
            e.audioCallback(out.data(), in.data(), n);
        }
        e.drainCapture(got);
        CHECK(e.droppedCaptureFrames() > 0);
        CHECK((int64_t(got.size())) == ((blocks + 2) * n * ch));
        int64_t silent = 0, wrong = 0;
        for (int64_t i = 0; i < int64_t(got.size()) / ch; ++i)
            for (int c = 0; c < ch; ++c) {
                const float v = got[size_t(i * ch + c)];
                if (v == 0) ++silent;
                else if (std::fabs(v - rampAt(i, c) - 2) > 1e-6f) ++wrong;
            }
        CHECK((wrong) == (int64_t(0)));
        CHECK((silent) == (int64_t(e.droppedCaptureFrames()) * ch));
    }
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
    CHECK(o->end() > 4000);  // sobresale, pero menos de medio segundo: se calla entero y queda como la toma 1
    CHECK(o->muted && o->takeGroup == a->takeGroup && o->takeNo == 1);
    CHECK(a->takeNo == 2 && b->takeNo == 3);
    auto alts = edit::takeAlternatives(p, ids[1]);
    CHECK(alts.size() == 3 && alts[0] == oldId && alts[1] == ids[0] && alts[2] == ids[1]);
    CHECK(edit::chooseTake(p, ids[1]));
    CHECK(p.findClip(ids[0])->muted && !p.findClip(ids[1])->muted);
    CHECK(edit::chooseTake(p, oldId) && !p.findClip(oldId)->muted && p.findClip(ids[1])->muted);

    // Segunda grabacion que tapa por completo la anterior: todo al mismo grupo, numeracion seguida.
    auto ids2 = edit::addRecordedTakes(p, tid, *rec, edit::recordSegments(1000, 0, 3000, false, 0, 0, 1), "Voz");
    CHECK(ids2.size() == 1);
    const Clip* c = p.findClip(ids2[0]);
    CHECK(c->takeNo == 4 && !c->muted);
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

TEST(pinchazo_recorta_tomas_a_la_region) {
    // Captura desde 3000 (1000 de preroll) hasta 7000; region 4000..6000; fundido de 100.
    auto segs = edit::recordSegments(3000, 0, 4000, false, 0, 0, 1);
    auto ps = edit::punchSegments(segs, 4000, 6000, 100, 10);
    CHECK(ps.size() == 1);
    CHECK(ps[0].start == 3900 && ps[0].offset == 900 && ps[0].length == 2200);
    // Con latencia, el desplazamiento en el archivo la incluye.
    ps = edit::punchSegments(edit::recordSegments(3000, 50, 4050, false, 0, 0, 1), 4000, 6000, 100, 10);
    CHECK(ps.size() == 1 && ps[0].start == 3900 && ps[0].offset == 950);
    // Si la captura empieza tarde (sin preroll) no se inventa audio antes.
    ps = edit::punchSegments(edit::recordSegments(4200, 0, 4000, false, 0, 0, 1), 4000, 6000, 100, 10);
    CHECK(ps.size() == 1 && ps[0].start == 4200 && ps[0].offset == 0 && ps[0].length == 1900);
    // Loop alrededor del pinchazo: una toma por vuelta, todas recortadas a la region.
    ps = edit::punchSegments(edit::recordSegments(3000, 0, 4000 * 3, true, 3000, 7000, 1), 4000, 6000, 100, 10);
    CHECK(ps.size() == 3);
    for (auto& s : ps) CHECK(s.start == 3900 && s.length == 2200);
    CHECK(ps[1].offset == 4900 && ps[2].offset == 8900);
    // Toma que no llega a la region: nada.
    CHECK(edit::punchSegments(edit::recordSegments(1000, 0, 2000, false, 0, 0, 1), 4000, 6000, 100, 10).empty());
}

TEST(pinchazo_cambia_solo_la_region_y_conserva_la_anterior) {
    Project p;
    p.sampleRate = 48000;
    MediaPool pool;
    auto old = mediaFrom(constant(1, 10000, 48000, 0.1f), "vieja.wav");
    auto rec = mediaFrom(constant(1, 4000, 48000, 0.2f), "toma.wav");
    pool.add(old);
    pool.add(rec);
    const std::string tid = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    edit::addClip(p, tid, *old, 0);
    auto ps = edit::punchSegments(edit::recordSegments(3000, 0, 4000, false, 0, 0, 1), 4000, 6000, 100, 10);
    auto ids = edit::addPunchTakes(p, tid, *rec, ps, "Voz", 4000, 6000);
    CHECK(ids.size() == 1);
    const Track* t = p.findTrack(tid);
    // Antes, dentro (toma anterior, en silencio), despues y la toma nueva.
    int sounding = 0, muted = 0;
    const Clip* inner = nullptr;
    for (auto& c : t->clips) {
        if (c.muted) {
            ++muted;
            inner = &c;
        } else {
            ++sounding;
        }
    }
    CHECK(t->clips.size() == 4 && sounding == 3 && muted == 1);
    CHECK(inner && inner->start == 4000 && inner->end() == 6000 && inner->mediaId == old->id);
    const Clip* n = p.findClip(ids[0]);
    CHECK(n && inner && n->takeGroup == inner->takeGroup && n->takeNo == 2 && inner->takeNo == 1);
    // Lo que suena: 0,1 fuera, 0,2 dentro (ley de panorama al centro: x 0,7071), y un fundido en los bordes.
    TrackSlots slots;
    auto g = buildRenderGraph(p, pool, slots);
    Renderer r;
    r.setSampleRate(48000);
    std::vector<float> L(10000), R(10000);
    r.render(*g, 0, 10000, L.data(), R.data(), nullptr);
    const float k = 0.70710678f;
    CHECK_NEAR(L[2000], 0.1f * k, 1e-4);
    CHECK_NEAR(L[5000], 0.2f * k, 1e-4);
    CHECK_NEAR(L[8000], 0.1f * k, 1e-4);
    // En pleno fundido (de igual potencia): ni lo de antes solo ni la suma de los dos sin fundir.
    CHECK(L[3950] > 0.1f * k + 1e-3 && L[3950] < 0.3f * k - 1e-2);
    // Elegir la toma anterior vuelve a dejar el audio original.
    CHECK(edit::chooseTake(p, inner->id));
    g = buildRenderGraph(p, pool, slots);
    r.render(*g, 0, 10000, L.data(), R.data(), nullptr);
    CHECK_NEAR(L[5000], 0.1f * k, 1e-4);
    CHECK_NEAR(L[3950], 0.1f * k, 1e-4);
}

TEST(grabacion_entrada_de_cuatro_canales) {
    // Interfaz de 4 entradas: la captura trae los 4 intercalados, picos por canal y la monitorizacion
    // usa las entradas 1 y 2.
    AudioEngine e;
    e.setInputChannels(4);
    CHECK(e.inputChannels() == 4);
    e.setRecording(true);
    e.play();
    const int n = 512;
    std::vector<float> out(2 * n), in(4 * n);
    int64_t fed = 0;
    for (int b = 0; b < 6; ++b) {
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < 4; ++c) in[size_t(i) * 4 + size_t(c)] = rampAt(fed + i, c) * (c == 3 ? 0.5f : 1.0f);
        e.audioCallback(out.data(), in.data(), n);
        fed += n;
    }
    std::vector<float> cap;
    e.drainCapture(cap);
    CHECK(cap.size() == size_t(fed) * 4);
    bool ok = true;
    for (int64_t i = 0; i < fed && ok; ++i)
        for (int c = 0; c < 4; ++c)
            ok = ok && cap[size_t(i) * 4 + size_t(c)] == rampAt(i, c) * (c == 3 ? 0.5f : 1.0f);
    CHECK(ok);
    float pk[AudioEngine::kMaxInputChannels] = {};
    CHECK(e.takeInputPeaksAll(pk, AudioEngine::kMaxInputChannels) == 4);
    CHECK(pk[0] > 0.45f && pk[3] > 0.2f && pk[3] < 0.26f);
    // Monitorizacion: entrada 1 a la izquierda y 2 a la derecha.
    e.setRecording(false);
    e.pause();
    for (int i = 0; i < n; ++i)
        for (int c = 0; c < 4; ++c) in[size_t(i) * 4 + size_t(c)] = 0.1f * float(c + 1);
    e.setMonitoring(true, 0.0f);
    std::fill(out.begin(), out.end(), 0.0f);
    e.audioCallback(out.data(), in.data(), n);
    CHECK_NEAR(out[200], 0.1f, 1e-5);
    CHECK_NEAR(out[201], 0.2f, 1e-5);
    // Un microfono mono (1 canal) se oye por los dos lados.
    AudioEngine m;
    m.setInputChannels(1);
    m.setMonitoring(true, 0.0f);
    std::vector<float> in1(n, 0.3f), out1(2 * n, 0.0f);
    m.audioCallback(out1.data(), in1.data(), n);
    CHECK_NEAR(out1[100], 0.3f, 1e-5);
    CHECK_NEAR(out1[101], 0.3f, 1e-5);
    float l = 0, r = 0;
    m.takeInputPeaks(l, r);
    CHECK_NEAR(l, 0.3f, 1e-6);
    CHECK_NEAR(r, 0.3f, 1e-6);
}

TEST(entrada_de_cada_pista) {
    Track t;
    int f = 0, n = 0;
    // Segun Ajustes: estereo, entrada 1, entrada 2.
    trackInputRoute(t, 0, 2, f, n);
    CHECK(f == 0 && n == 2);
    trackInputRoute(t, 1, 2, f, n);
    CHECK(f == 0 && n == 1);
    trackInputRoute(t, 2, 8, f, n);
    CHECK(f == 1 && n == 1);
    // Propia de la pista.
    t.inputChannel = 5;
    trackInputRoute(t, 0, 8, f, n);
    CHECK(f == 5 && n == 1);
    t.inputStereo = true;
    t.inputChannel = 6;
    trackInputRoute(t, 0, 8, f, n);
    CHECK(f == 6 && n == 2);
    // La interfaz tiene menos canales de los que pide: se ajusta al final.
    trackInputRoute(t, 0, 4, f, n);
    CHECK(f == 2 && n == 2);
    // Microfono mono: su unico canal.
    trackInputRoute(t, 0, 1, f, n);
    CHECK(f == 0 && n == 1);
    CHECK(inputRouteName(2, 1) == "Entrada 3");
    CHECK(inputRouteName(0, 2) == "Entradas 1-2 (estereo)");
}

TEST(comping_elige_toma_por_tramos) {
    // Tres vueltas de loop grabadas (0,1 / 0,2 / 0,3): por defecto suena la ultima.
    const int64_t L = 12000;
    Project p;
    p.sampleRate = 48000;
    MediaPool pool;
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(1, 3 * L, 48000);
    for (int64_t i = 0; i < 3 * L; ++i) b->channels[0][size_t(i)] = 0.1f * float(1 + i / L);
    auto media = mediaFrom(b, "vueltas.wav");
    pool.add(media);
    const std::string tid = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    auto ids = edit::addRecordedTakes(p, tid, *media, edit::recordSegments(0, 0, 3 * L, true, 0, L, 10), "Voz");
    CHECK(ids.size() == 3);
    CHECK(edit::trackTakeNumbers(*p.findTrack(tid)) == std::vector<int>({1, 2, 3}));
    const float k = 0.70710678f;
    TrackSlots slots;
    Renderer r;
    r.setSampleRate(48000);
    std::vector<float> Lb(static_cast<size_t>(L)), Rb(static_cast<size_t>(L));
    auto render = [&] {
        auto g = buildRenderGraph(p, pool, slots);
        r.render(*g, 0, L, Lb.data(), Rb.data(), nullptr);
    };
    auto sounding = [&](int64_t pos) {
        int n = 0;
        for (auto& c : p.findTrack(tid)->clips)
            if (!c.muted && c.start <= pos && pos < c.end()) ++n;
        return n;
    };
    render();
    CHECK_NEAR(Lb[4500], 0.3f * k, 1e-4);

    // Tramo 3000-6000 de la toma 1.
    auto chosen = edit::compRange(p, tid, 1, 3000, 6000, 100);
    CHECK(chosen.size() == 1);
    render();
    CHECK_NEAR(Lb[1000], 0.3f * k, 1e-4);
    CHECK_NEAR(Lb[4500], 0.1f * k, 1e-4);
    CHECK_NEAR(Lb[8000], 0.3f * k, 1e-4);
    // Fundidos cruzados de 100 muestras en las dos uniones (nunca tres clips a la vez).
    CHECK(sounding(2950) == 2 && sounding(5950) == 2 && sounding(3000) == 1 && sounding(6000) == 1);
    CHECK(Lb[2950] > 0.1f * k + 1e-3 && Lb[2950] < 0.3f * k * 1.42f);
    // Alternativas del tramo: las tres tomas, no los vecinos del fundido.
    CHECK(edit::takeAlternatives(p, chosen[0]).size() == 3);

    // Otro tramo pegado (6000-9000, toma 2): la union de 6000 se rehace, sin solapes de mas.
    CHECK(edit::compRange(p, tid, 2, 6000, 9000, 100).size() == 1);
    render();
    CHECK_NEAR(Lb[4500], 0.1f * k, 1e-4);
    CHECK_NEAR(Lb[7500], 0.2f * k, 1e-4);
    CHECK_NEAR(Lb[10000], 0.3f * k, 1e-4);
    CHECK(sounding(5950) == 2 && sounding(5899) == 1 && sounding(8950) == 2);

    // Volver a elegir el mismo tramo es estable.
    edit::compRange(p, tid, 2, 6000, 9000, 100);
    CHECK(sounding(5950) == 2 && sounding(5899) == 1 && sounding(6000) == 1);
    // Una toma que no existe no cambia nada.
    CHECK(edit::compRange(p, tid, 7, 0, 1000, 100).empty());
}

TEST(tomas_encima_de_otra_mas_larga_suena_solo_la_nueva) {
    const int64_t S = 48000;
    Project p;
    p.sampleRate = int(S);
    MediaPool pool;
    auto one = mediaFrom(constant(1, 8 * S, int(S), 0.1f), "una.wav"), two = mediaFrom(constant(1, 5 * S, int(S), 0.3f), "dos.wav");
    pool.add(one), pool.add(two);
    const std::string tid = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    const auto rec = [&](const MediaItem& m, int64_t at) { return edit::addRecordedTakes(p, tid, m, edit::recordSegments(at, 0, m.buffer->frames, false, 0, 0, 1), "Voz"); };
    const auto a = rec(*one, 0), b = rec(*two, S);  // la nueva va de 1 a 6 s, en medio de la de 8
    CHECK(a.size() == 1 && b.size() == 1);
    const Clip* const n = p.findClip(b[0]);
    CHECK(n->takeNo == 2 && !n->muted && n->name == "Voz - toma 2");
    CHECK(edit::trackTakeNumbers(*p.findTrack(tid)) == std::vector<int>({1, 2}));
    for (const Clip& c : p.findTrack(tid)->clips) CHECK(c.takeGroup == n->takeGroup && c.takeNo == (c.id == b[0] ? 2 : 1));
    TrackSlots slots;
    Renderer r;
    r.setSampleRate(int(S));
    std::vector<float> L(size_t(8 * S)), R(size_t(8 * S));
    const auto render = [&] { r.render(*buildRenderGraph(p, pool, slots), 0, 8 * S, L.data(), R.data(), nullptr); };
    render();
    const float k = 0.70710678f;
    for (const double at : {0.2, 0.9, 6.1, 7.8}) CHECK_NEAR(L[size_t(at * S)], 0.1f * k, 1e-4);  // lo que sobresale sigue
    for (const double at : {1.1, 3.0, 5.9}) CHECK_NEAR(L[size_t(at * S)], 0.3f * k, 1e-4);       // y donde se ha grabado, solo lo nuevo
    float most = 0;
    for (float x : L) most = std::max(most, x);
    CHECK(most < 0.3f * k * 1.42f);  // en las uniones, fundido cruzado: nunca la suma
    // Y se puede volver a la primera en el tramo.
    CHECK(!edit::compRange(p, tid, 1, 2 * S, 4 * S, 480).empty());
    render();
    CHECK_NEAR(L[size_t(3 * S)], 0.1f * k, 1e-4);
    CHECK_NEAR(L[size_t(5 * S)], 0.3f * k, 1e-4);
}

TEST(tomas_una_nueva_no_corta_un_beat_ni_lo_de_al_lado) {
    const int64_t S = 48000;
    Project p;
    p.sampleRate = int(S);
    auto beat = mediaFrom(constant(1, 20 * S, int(S), 0.1f), "beat.wav"), take = mediaFrom(constant(1, 4 * S, int(S), 0.3f), "toma.wav");
    const std::string b = edit::addTrack(p, "Beat", TrackRole::Instrumental).id, v = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    const std::string bid = edit::addClip(p, b, *beat, 0), before = edit::addClip(p, v, *take, 0), after = edit::addClip(p, v, *take, 8 * S);
    const auto segs = edit::recordSegments(4 * S, 0, 4 * S, false, 0, 0, 1);
    CHECK(edit::addRecordedTakes(p, b, *take, segs, "Voz").size() == 1);  // por error, en la pista del beat: suenan los dos
    CHECK(!p.findClip(bid)->muted && p.findClip(bid)->length == 20 * S);
    CHECK(edit::addRecordedTakes(p, v, *take, segs, "Voz").size() == 1);  // justo entre dos frases
    CHECK(!p.findClip(before)->muted && !p.findClip(after)->muted && p.findTrack(v)->clips.size() == 3);
    CHECK(p.findClip(before)->length == 4 * S && p.findClip(after)->start == 8 * S);
}

TEST(loop_empezado_antes_suena_la_ultima_vuelta_completa) {
    // Se graba desde 0 con loop 1000-3000: la primera toma es mas larga (incluye lo de antes del loop) y la
    // ultima queda a medias. Debe sonar la ultima vuelta completa (toma 3).
    Project p;
    p.sampleRate = 48000;
    auto media = mediaFrom(constant(1, 7500, 48000, 0.1f), "vueltas.wav");
    const std::string tid = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    auto segs = edit::recordSegments(0, 0, 7500, true, 1000, 3000, 10);
    CHECK(segs.size() == 4);
    auto ids = edit::addRecordedTakes(p, tid, *media, segs, "Voz");
    CHECK(ids.size() == 4);
    const Clip* c3 = p.findClip(ids[2]);
    CHECK(c3 && !c3->muted && c3->takeNo == 3);
    for (size_t i = 0; i < ids.size(); ++i)
        if (i != 2) CHECK(p.findClip(ids[i])->muted);
}

TEST(pinchazo_y_entrada_se_guardan_en_el_proyecto) {
    Project p;
    p.sampleRate = 48000;
    p.punchEnabled = true;
    p.punchIn = 96000;
    p.punchOut = 192000;
    Track& a = edit::addTrack(p, "Voz", TrackRole::LeadVocal);
    a.inputChannel = 2;
    a.inputStereo = true;
    edit::addTrack(p, "Coros", TrackRole::Other);  // sin entrada propia: segun Ajustes
    MediaPool pool;
    const std::string txt = serializeProject(p, pool, "/tmp");
    Project q;
    std::vector<MediaRef> media;
    std::string err;
    CHECK(deserializeProject(txt, "/tmp", q, media, err));
    CHECK(q.punchEnabled && q.punchIn == 96000 && q.punchOut == 192000);
    CHECK(q.tracks.size() == 2);
    CHECK(q.tracks[0].inputChannel == 2 && q.tracks[0].inputStereo);
    CHECK(q.tracks[1].inputChannel == -1 && !q.tracks[1].inputStereo);
}
