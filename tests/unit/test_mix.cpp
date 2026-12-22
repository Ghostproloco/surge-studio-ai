// Mezcla 1.5: bus a bus, sidechain, sobremuestreo, preajustes y automatizacion de parametros.
#include <algorithm>
#include <cmath>
#include <ctime>
#include <memory>
#include <vector>

#include "dsp/effects/fx_processor.h"
#include "engine/rendering/renderer.h"
#include "services/projects/fx_presets.h"
#include "services/projects/project_io.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surge::fxp;
using namespace surgetest;

namespace {

std::vector<float> renderL(const Project& p, const MediaPool& pool, int64_t frames, std::vector<float>* rOut = nullptr) {
    TrackSlots slots;
    auto g = buildRenderGraph(p, pool, slots);
    Renderer r;
    r.setSampleRate(p.sampleRate);
    std::vector<float> L(static_cast<size_t>(frames)), R(static_cast<size_t>(frames));
    r.render(*g, 0, int(frames), L.data(), R.data(), nullptr);
    if (rOut) *rOut = R;
    return L;
}

std::shared_ptr<AudioBuffer> impulseAt(int64_t frames, int64_t at, float v) {
    auto b = constant(2, frames, 48000, 0.0f);
    b->channels[0][size_t(at)] = v;
    b->channels[1][size_t(at)] = v;
    return b;
}

size_t argmaxAbs(const std::vector<float>& x) {
    size_t m = 0;
    for (size_t i = 1; i < x.size(); ++i)
        if (std::fabs(x[i]) > std::fabs(x[m])) m = i;
    return m;
}

float rmsDb(const std::vector<float>& x, size_t a, size_t b) {
    double s = 0;
    for (size_t i = a; i < b; ++i) s += double(x[i]) * x[i];
    return float(10.0 * std::log10(s / double(b - a) + 1e-20));
}

}  // namespace

TEST(bus_a_bus_suma_y_sin_ciclos) {
    Project p;
    p.sampleRate = 48000;
    MediaPool pool;
    auto m = mediaFrom(constant(2, 4800, 48000, 0.4f), "c.wav");
    pool.add(m);
    const std::string tid = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    edit::addClip(p, tid, *m, 0);
    const std::string a = edit::addBus(p, "Voces");
    const std::string b = edit::addBus(p, "Grupo");
    p.findBus(a)->volumeDb = -6.0f;
    p.findBus(b)->volumeDb = -6.0f;
    CHECK(edit::setTrackOutput(p, tid, a));
    CHECK(edit::setBusOutput(p, a, b));
    // Ciclos: a si mismo, o B -> A cuando A ya sale a B.
    CHECK(!edit::setBusOutput(p, a, a));
    CHECK(!edit::setBusOutput(p, b, a));
    CHECK(!edit::setBusOutput(p, a, "no-existe"));
    auto L = renderL(p, pool, 2000);
    const float g6 = std::pow(10.0f, -6.0f / 20.0f);
    CHECK_NEAR(L[1000], 0.4f * g6 * g6, 1e-4);
    // Silenciar el bus de destino silencia lo que le llega del otro bus.
    p.findBus(b)->mute = true;
    L = renderL(p, pool, 2000);
    CHECK_NEAR(L[1000], 0.0f, 1e-6);
    p.findBus(b)->mute = false;
    // Guardar y abrir: la salida del bus se conserva (formato 5).
    const std::string txt = serializeProject(p, pool, "/tmp");
    CHECK(txt.find("\"version\": 5") != std::string::npos);
    Project q;
    std::vector<MediaRef> media;
    std::string err;
    CHECK(deserializeProject(txt, "/tmp", q, media, err));
    CHECK(q.findBus(a) && q.findBus(a)->outputBus == b);
    // Quitar el bus de destino: el otro vuelve al master.
    CHECK(edit::removeBus(p, b));
    CHECK(p.findBus(a)->outputBus.empty());
    L = renderL(p, pool, 2000);
    CHECK_NEAR(L[1000], 0.4f * g6, 1e-4);
}

TEST(bus_a_bus_compensa_la_latencia_del_camino) {
    // Pista 1 -> bus A -> bus B (con limitador true peak, que tiene latencia); pista 2 -> master.
    // Los dos impulsos deben salir en la misma muestra.
    Project p;
    p.sampleRate = 48000;
    MediaPool pool;
    auto m = mediaFrom(impulseAt(9600, 3000, 0.2f), "imp.wav");
    pool.add(m);
    const std::string t1 = edit::addTrack(p, "Uno", TrackRole::Other).id;
    const std::string t2 = edit::addTrack(p, "Dos", TrackRole::Other).id;
    edit::addClip(p, t1, *m, 0);
    edit::addClip(p, t2, *m, 0);
    const std::string a = edit::addBus(p, "A");
    const std::string b = edit::addBus(p, "B");
    edit::addEffect(p.findBus(b)->inserts, FxType::TpLimiter);
    CHECK(fxLatency(FxType::TpLimiter, 48000) > 0);
    edit::setTrackOutput(p, t1, a);
    edit::setBusOutput(p, a, b);
    p.findTrack(t2)->mute = true;
    const size_t i1 = argmaxAbs(renderL(p, pool, 9600));
    p.findTrack(t2)->mute = false;
    p.findTrack(t1)->mute = true;
    const size_t i2 = argmaxAbs(renderL(p, pool, 9600));
    std::printf("  impulso por A->B: %zu, directo: %zu\n", i1, i2);
    CHECK(i1 == i2 && i2 == 3000);
}

TEST(sidechain_el_bombo_baja_el_bajo) {
    Project p;
    p.sampleRate = 48000;
    MediaPool pool;
    auto bass = mediaFrom(sine(2, 48000, 48000, 110.0, 0.3f), "bajo.wav");
    auto kickBuf = constant(2, 48000, 48000, 0.0f);
    for (int64_t i = 12000; i < 16000; ++i)
        for (auto& ch : kickBuf->channels) ch[size_t(i)] = 0.8f * float(std::sin(2.0 * 3.14159265 * 60.0 * double(i) / 48000));
    auto kick = mediaFrom(kickBuf, "bombo.wav");
    pool.add(bass);
    pool.add(kick);
    // El bajo va antes que el bombo en la lista: el render debe ordenar el bombo primero.
    const std::string tb = edit::addTrack(p, "Bajo", TrackRole::Other).id;
    const std::string tk = edit::addTrack(p, "Bombo", TrackRole::Other).id;
    edit::addClip(p, tb, *bass, 0);
    edit::addClip(p, tk, *kick, 0);
    const std::string cid = edit::addEffect(p.findTrack(tb)->inserts, FxType::Compressor);
    Effect* c = edit::findEffect(p, cid);
    CHECK(c);
    c->params[CompThr] = -30.0f;
    c->params[CompRatio] = 20.0f;
    c->params[CompAtk] = 1.0f;
    c->params[CompRel] = 40.0f;
    c->params[CompKnee] = 0.0f;
    c->params[CompMakeup] = 0.0f;
    c->params[CompMix] = 100.0f;
    // Sin sidechain el bajo (-10 dBFS de pico) ya se comprime; con el bombo como fuente, solo baja con el bombo.
    CHECK(edit::setSidechain(p, cid, tk));
    // Ni la propia pista ni un ciclo (compresor del bombo escuchando al bajo).
    CHECK(!edit::setSidechain(p, cid, tb));
    const std::string kc = edit::addEffect(p.findTrack(tk)->inserts, FxType::Compressor);
    CHECK(!edit::setSidechain(p, kc, tb));
    CHECK(edit::fxSupportsSidechain(FxType::Gate) && !edit::fxSupportsSidechain(FxType::Reverb));
    // Con el bombo silenciado sigue mandando (senal antes del fader): solo se oye el bajo.
    p.findTrack(tk)->mute = true;
    auto L = renderL(p, pool, 30000);
    const float before = rmsDb(L, 4000, 11000), during = rmsDb(L, 13000, 15500), after = rmsDb(L, 24000, 30000);
    std::printf("  bajo antes %.1f dB, con el bombo %.1f dB, despues %.1f dB\n", before, during, after);
    CHECK(during < before - 15.0f);
    CHECK(std::fabs(after - before) < 0.5f);
    // Sin sidechain, el mismo compresor aplasta el bajo todo el rato.
    CHECK(edit::setSidechain(p, cid, ""));
    L = renderL(p, pool, 30000);
    CHECK(rmsDb(L, 4000, 11000) < before - 10.0f);
    // Guardar y abrir; y al borrar la pista fuente se quita el sidechain.
    CHECK(edit::setSidechain(p, cid, tk));
    MediaPool none;
    const std::string txt = serializeProject(p, none, "/tmp");
    Project q;
    std::vector<MediaRef> media;
    std::string err;
    CHECK(deserializeProject(txt, "/tmp", q, media, err));
    CHECK(edit::findEffect(q, cid) && edit::findEffect(q, cid)->sidechain == tk);
    CHECK(edit::removeTrack(p, tk));
    CHECK(edit::findEffect(p, cid)->sidechain.empty());
}

namespace {


std::vector<float> satRun(int os, int type, float driveDb, double hz, int n) {
    auto proc = createFxProcessor(FxType::Saturation, 48000);
    FxParams p = fxDefaults(FxType::Saturation);
    p[SatOs] = float(os);
    p[SatType] = float(type);
    p[SatDrive] = driveDb;
    std::vector<float> L(static_cast<size_t>(n)), R(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) L[size_t(i)] = R[size_t(i)] = 0.5f * float(std::sin(2.0 * 3.14159265358979 * hz * i / 48000));
    for (int i = 0; i < n; i += 256) proc->process(L.data() + i, R.data() + i, std::min(256, n - i), p, FxContext{});
    return L;
}

}  // namespace

TEST(saturacion_sobremuestreo_reduce_el_aliasing) {
    // Seno de 7 kHz con 18 dB de saturacion. En 48 kHz solo caben sus armonicos de 7 y 21 kHz (y continua);
    // todo lo demas que salga es aliasing (armonicos por encima de Nyquist que vuelven doblados). Se mide
    // la energia que queda al quitar esos tonos, en una ventana de 1 s exacto (ciclos enteros).
    const int n = 4800 + 48000;
    for (int type : {0, 3}) {
        float res[3];
        for (int os = 0; os < 3; ++os) {
            auto y = satRun(os, type, 18.0f, 7000.0, n);
            std::vector<double> r(y.begin() + 4800, y.end());
            const size_t N = r.size();
            double mean = 0;
            for (double v : r) mean += v;
            mean /= double(N);
            for (double& v : r) v -= mean;
            double total = 0;
            for (double v : r) total += v * v;
            for (double hz : {7000.0, 21000.0}) {
                double c = 0, sn = 0;
                for (size_t i = 0; i < N; ++i) {
                    const double ph = 2.0 * 3.14159265358979 * hz * double(i) / 48000.0;
                    c += r[i] * std::cos(ph);
                    sn += r[i] * std::sin(ph);
                }
                c *= 2.0 / double(N);
                sn *= 2.0 / double(N);
                for (size_t i = 0; i < N; ++i) {
                    const double ph = 2.0 * 3.14159265358979 * hz * double(i) / 48000.0;
                    r[i] -= c * std::cos(ph) + sn * std::sin(ph);
                }
            }
            double resid = 0;
            for (double v : r) resid += v * v;
            res[os] = float(10.0 * std::log10(resid / total + 1e-30));
        }
        std::printf("  tipo %s: aliasing respecto a la senal: sin sobremuestreo %.1f dB, 2x %.1f dB, 4x %.1f dB\n",
                    type == 0 ? "suave" : "dura", res[0], res[1], res[2]);
        CHECK(res[1] < res[0] - 15.0f);
        CHECK(res[2] < res[1] - 3.0f || res[2] < -90.0f);
    }
}

TEST(saturacion_misma_latencia_en_los_tres_modos_y_proyectos_viejos_sin_sobremuestreo) {
    CHECK(fxLatency(FxType::Saturation, 48000) == 46);
    for (int os = 0; os < 3; ++os) {
        auto proc = createFxProcessor(FxType::Saturation, 48000);
        CHECK(proc->latency() == 46);
        FxParams p = fxDefaults(FxType::Saturation);
        p[SatOs] = float(os);
        p[SatDrive] = 0.0f;
        std::vector<float> L(512, 0.0f), R(512, 0.0f);
        L[100] = R[100] = 0.05f;
        proc->process(L.data(), R.data(), 512, p, FxContext{});
        CHECK(argmaxAbs(L) == 146);
    }
    // Efecto nuevo: 2x. Proyecto guardado antes de la 1.5 (sin la clave): sin sobremuestreo, como sonaba.
    CHECK(fxDefaults(FxType::Saturation)[SatOs] == 1.0f);
    Project p;
    p.sampleRate = 48000;
    const std::string tid = edit::addTrack(p, "Guitarra", TrackRole::Other).id;
    const std::string sid = edit::addEffect(p.findTrack(tid)->inserts, FxType::Saturation);
    MediaPool none;
    std::string txt = serializeProject(p, none, "/tmp");
    Project q;
    std::vector<MediaRef> media;
    std::string err;
    CHECK(deserializeProject(txt, "/tmp", q, media, err));
    CHECK(edit::findEffect(q, sid)->params[SatOs] == 1.0f);
    const size_t k = txt.find("\"oversample\"");
    CHECK(k != std::string::npos);
    const size_t comma = txt.rfind(',', k);
    txt.erase(comma, txt.find_first_of(",}", k) - comma);
    CHECK(txt.find("oversample") == std::string::npos);
    Project old;
    CHECK(deserializeProject(txt, "/tmp", old, media, err));
    CHECK(edit::findEffect(old, sid)->params[SatOs] == 0.0f);
}

TEST(preajustes_de_efecto_y_de_cadena) {
    const fs::path dir = tempDir("preajustes");
    Project p;
    p.sampleRate = 48000;
    const std::string a = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    const std::string b = edit::addTrack(p, "Bombo", TrackRole::Other).id;
    Track* t = p.findTrack(a);
    edit::addVocalChain(t->inserts);
    const std::string cid = edit::addEffect(t->inserts, FxType::Compressor);
    Effect* c = edit::findEffect(p, cid);
    c->params[CompThr] = -27.5f;
    c->params[CompRatio] = 6.0f;
    CHECK(edit::setSidechain(p, cid, b));
    std::string err;
    CHECK(saveEffectPreset(dir, "Voz agresiva", *c, err));
    CHECK(saveChainPreset(dir, "Mi cadena / voz", t->inserts, err));  // la barra no puede ir en el nombre de archivo
    CHECK(!saveEffectPreset(dir, "   ", *c, err));
    auto list = listPresets(dir);
    CHECK(list.size() == 2);
    CHECK(!list[0].chain && list[0].name == "Voz agresiva" && list[0].type == FxType::Compressor);
    CHECK(list[1].chain && list[1].name == "Mi cadena / voz");
    // Efecto: se aplica a otro compresor; conserva su id y no trae el sidechain.
    const std::string c2 = edit::addEffect(p.findTrack(b)->inserts, FxType::Compressor);
    PresetEntry info;
    std::vector<Effect> fx;
    CHECK(loadPreset(list[0].path, info, fx, err));
    CHECK(fx.size() == 1 && fx[0].sidechain.empty() && fx[0].id != cid);
    Effect* e2 = edit::findEffect(p, c2);
    CHECK(applyEffectPreset(*e2, fx[0]));
    CHECK(e2->id == c2 && e2->params[CompThr] == -27.5f && e2->params[CompRatio] == 6.0f);
    Effect gate;
    gate.type = FxType::Gate;
    CHECK(!applyEffectPreset(gate, fx[0]));
    // Cadena: mismos tipos y parametros, ids nuevos.
    CHECK(loadPreset(list[1].path, info, fx, err));
    CHECK(fx.size() == t->inserts.size());
    for (size_t i = 0; i < fx.size(); ++i) {
        CHECK(fx[i].type == t->inserts[i].type && fx[i].params == t->inserts[i].params);
        CHECK(fx[i].id != t->inserts[i].id && fx[i].sidechain.empty());
    }
    // Guardar con el mismo nombre sustituye; borrar.
    c->params[CompThr] = -10.0f;
    CHECK(saveEffectPreset(dir, "Voz agresiva", *c, err));
    CHECK(listPresets(dir).size() == 2);
    CHECK(loadPreset(list[0].path, info, fx, err) && fx[0].params[CompThr] == -10.0f);
    CHECK(deletePreset(list[0].path, err));
    CHECK(listPresets(dir).size() == 1);
    // Un archivo que no es un preajuste no se lista ni se carga.
    std::string e3;
    CHECK(writeFileAtomic(dir / "basura.surgepreset", "{\"format\":\"otra-cosa\"}", e3));
    CHECK(listPresets(dir).size() == 1);
    CHECK(!loadPreset(dir / "basura.surgepreset", info, fx, err));
}

TEST(automatizacion_de_panorama_y_de_parametros) {
    Project p;
    p.sampleRate = 48000;
    MediaPool pool;
    auto m = mediaFrom(constant(1, 96000, 48000, 0.25f), "mono.wav");
    pool.add(m);
    const std::string tid = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    edit::addClip(p, tid, *m, 0);
    Track* t = p.findTrack(tid);
    // Objetivos: volumen, panorama y los parametros continuos (no el selector de tipo de la saturacion).
    const std::string sid = edit::addEffect(t->inserts, FxType::Saturation);
    auto targets = automationTargets(*t);
    CHECK(targets.size() >= 2 && targets[0].target.empty() && targets[1].target == "pan");
    bool hasOut = false, hasType = false;
    for (auto& a : targets) {
        hasOut = hasOut || a.target == "fx/" + sid + "/output";
        hasType = hasType || a.target == "fx/" + sid + "/type";
    }
    CHECK(hasOut && !hasType);
    CHECK(edit::setLanePoint(*t, "fx/no-existe/output", 0, 1.0f) < 0);
    // Panorama de izquierda a derecha en el primer segundo.
    CHECK(edit::setLanePoint(*t, "pan", 0, -1.0f) == 0);
    CHECK(edit::setLanePoint(*t, "pan", 48000, 5.0f) == 1);  // se limita a +1
    CHECK(automationPoints(*t, "pan")->back().db == 1.0f);
    // Salida de la saturacion: de -24 dB a 0 dB en el segundo 0..1 (drive 0, casi lineal con 0,25).
    Effect* s = edit::findEffect(p, sid);
    s->params[fxp::SatDrive] = 0.0f;
    s->params[fxp::SatType] = 1.0f;  // cinta: x/(1+|x|) -> 0,25 sale a 0,2 (se compara con la propia curva)
    edit::setLanePoint(*t, "fx/" + sid + "/output", 0, -24.0f);
    edit::setLanePoint(*t, "fx/" + sid + "/output", 48000, 0.0f);
    std::vector<float> R;
    auto L = renderL(p, pool, 96000, &R);
    const float base = 0.25f / 1.25f;  // curva "cinta"
    auto lvl = [&](size_t i) { return 20.0f * std::log10(std::sqrt(L[i] * L[i] + R[i] * R[i]) / base + 1e-12f); };
    // Panorama: al principio todo a la izquierda, al final a la derecha, en medio igual.
    CHECK(std::fabs(R[200]) < 0.02f * std::fabs(L[200]));
    CHECK(std::fabs(L[60000]) < 1e-4f && R[60000] > 0.1f);
    std::printf("  panorama a 0,5 s: L %.4f R %.4f\n", L[24000], R[24000]);
    CHECK(std::fabs(L[24000] - R[24000]) < 0.05f * L[24000]);
    // Nivel: sigue la rampa (con el suavizado de 30 ms, a mitad de rampa queda ~0,6 dB por detras).
    std::printf("  nivel a 0,25 s %.2f dB (rampa -18), a 0,75 s %.2f dB (rampa -6), a 1,5 s %.2f dB\n", lvl(12000),
                lvl(36000), lvl(72000));
    CHECK(std::fabs(lvl(12000) + 18.0f) < 1.0f);
    CHECK(std::fabs(lvl(36000) + 6.0f) < 1.0f);
    CHECK(std::fabs(lvl(72000)) < 0.1f);
    // Guardar y abrir (formato 5) y misma senal.
    MediaPool none;
    const std::string txt = serializeProject(p, none, "/tmp");
    CHECK(txt.find("\"version\": 5") != std::string::npos && txt.find("paramAutomation") != std::string::npos);
    Project q;
    std::vector<MediaRef> media;
    std::string err;
    CHECK(deserializeProject(txt, "/tmp", q, media, err));
    const Track* qt = q.findTrack(tid);
    CHECK(qt && qt->paramAuto.size() == 2);
    CHECK(automationPoints(*qt, "fx/" + sid + "/output") && automationPoints(*qt, "fx/" + sid + "/output")->size() == 2);
    // Quitar un punto y luego el efecto: su automatizacion desaparece.
    CHECK(edit::removeLanePoint(*t, "pan", 0));
    CHECK(automationPoints(*t, "pan")->size() == 1);
    CHECK(edit::removeEffect(p, sid));
    t = p.findTrack(tid);
    CHECK(t->paramAuto.size() == 1 && t->paramAuto[0].target == "pan");
    CHECK(edit::clearLane(*t, "pan") && t->paramAuto.empty());
    // Escalas: logaritmica para frecuencias.
    AutoTargetInfo f;
    f.target = "x";
    f.min = 20.0f;
    f.max = 20000.0f;
    f.log = true;
    CHECK_NEAR(autoNormOf(f, 632.456f), 0.5f, 1e-3);
    CHECK_NEAR(autoValueOfNorm(f, autoNormOf(f, 1000.0f)), 1000.0f, 0.5);
}

TEST(rendimiento_saturacion_con_sobremuestreo) {
    // Coste de 10 s estereo a 48 kHz en cada modo (informativo; exige al menos 20 veces tiempo real).
    const int n = 480000;
    std::vector<float> L(static_cast<size_t>(n)), R(static_cast<size_t>(n));
    for (int os = 0; os < 3; ++os) {
        for (int i = 0; i < n; ++i) L[size_t(i)] = R[size_t(i)] = 0.5f * float(std::sin(0.05 * i));
        auto proc = createFxProcessor(FxType::Saturation, 48000);
        FxParams p = fxDefaults(FxType::Saturation);
        p[SatOs] = float(os);
        p[SatDrive] = 12.0f;
        // Tiempo de procesador, no de reloj: con el equipo ocupado en otra cosa la prueba dice lo mismo.
        const std::clock_t t0 = std::clock();
        for (int i = 0; i < n; i += 256) proc->process(L.data() + i, R.data() + i, std::min(256, n - i), p, FxContext{});
        const double ms = 1000.0 * double(std::clock() - t0) / CLOCKS_PER_SEC;
        std::printf("  saturacion %s: %.1f ms por 10 s de audio (%.0f veces tiempo real)\n",
                    os == 0 ? "sin sobremuestreo" : os == 1 ? "2x" : "4x", ms, 10000.0 / ms);
        CHECK(ms < 500.0);
    }
}
