// Pruebas de la restauracion de clips: modelo (aplicar, A/B, quitar), guardado y calculo.
#include <cmath>
#include <random>

#include "services/projects/project_io.h"
#include "services/restore/clip_restore.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

TEST(restaurar_clip_ab_quitar_y_afinado) {
    constexpr int kSr = 48000;
    Project p;
    p.sampleRate = kSr;
    auto src = mediaFrom(sine(1, kSr, kSr, 220, 0.3f), "voz.wav");
    std::string tid = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    std::string cid = edit::addClip(p, tid, *src, 0);
    Clip* c = p.findClip(cid);
    c->offset = 100;
    c->length = kSr / 2;
    ClipRestore d;
    d.noise = true;
    d.restoredMediaId = "rest-1";
    CHECK(edit::applyClipRestore(p, cid, d));
    c = p.findClip(cid);
    CHECK(c->mediaId == "rest-1");
    CHECK(c->restore.sourceMediaId == src->id);
    CHECK(c->offset == 100);  // el medio restaurado dura lo mismo: no cambia la posicion
    CHECK(edit::setClipRestoreActive(p, cid, false));
    CHECK(p.findClip(cid)->mediaId == src->id);
    CHECK(edit::setClipRestoreActive(p, cid, true));
    // Aplicar otra vez conserva el original de partida.
    d.restoredMediaId = "rest-2";
    CHECK(edit::applyClipRestore(p, cid, d));
    CHECK(p.findClip(cid)->restore.sourceMediaId == src->id);
    // Con afinacion no se cambia la restauracion.
    p.findClip(cid)->tune.sourceMediaId = "rest-2";
    CHECK(!edit::setClipRestoreActive(p, cid, false));
    CHECK(!edit::removeClipRestore(p, cid));
    p.findClip(cid)->tune = ClipTune{};
    CHECK(edit::removeClipRestore(p, cid));
    CHECK(p.findClip(cid)->mediaId == src->id && p.findClip(cid)->restore.empty());
    CHECK(!edit::removeClipRestore(p, cid));
}

TEST(restaurar_clip_se_guarda_y_se_abre) {
    constexpr int kSr = 48000;
    Project p;
    p.sampleRate = kSr;
    MediaPool pool;
    auto src = mediaFrom(sine(1, kSr, kSr, 220, 0.3f), "voz.wav");
    auto res = mediaFrom(sine(1, kSr, kSr, 220, 0.3f), "voz_restaurado.wav");
    res->path.clear();
    res->derived = res->pendingWrite = true;
    pool.add(src);
    pool.add(res);
    std::string tid = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    std::string cid = edit::addClip(p, tid, *src, 0);
    ClipRestore d;
    d.noise = true;
    d.noiseDb = 18.0f;
    d.noiseSensitivity = 1.5f;
    d.profileStart = 1000;
    d.profileLength = 9600;
    d.clicks = true;
    d.clickSensitivity = 2.0f;
    d.humHz = 60;
    d.humHarmonics = 5;
    d.declip = true;
    d.active = false;
    d.restoredMediaId = res->id;
    CHECK(edit::applyClipRestore(p, cid, d));
    const fs::path dir = fs::temp_directory_path();
    Project q;
    std::vector<MediaRef> refs;
    std::string err;
    CHECK(deserializeProject(serializeProject(p, pool, dir), dir, q, refs, err));
    bool hasSrc = false, hasRes = false;
    for (auto& r : refs) {
        hasSrc = hasSrc || r.id == src->id;
        hasRes = hasRes || r.id == res->id;
    }
    CHECK(hasSrc && hasRes);
    const Clip* c = q.findClip(cid);
    CHECK(c != nullptr);
    if (!c) return;
    const ClipRestore& r = c->restore;
    CHECK(!r.empty() && !r.active);
    CHECK(c->mediaId == src->id);
    CHECK(r.restoredMediaId == res->id);
    CHECK(r.noise && r.clicks && r.declip);
    CHECK_NEAR(r.noiseDb, 18.0, 1e-6);
    CHECK_NEAR(r.noiseSensitivity, 1.5, 1e-6);
    CHECK(r.profileStart == 1000 && r.profileLength == 9600);
    CHECK_NEAR(r.clickSensitivity, 2.0, 1e-6);
    CHECK(r.humHz == 60 && r.humHarmonics == 5);
    // Mismo id calculado tras guardar y abrir (el audio derivado se reconoce).
    CHECK(restore::restoreMediaId(r) == restore::restoreMediaId(p.findClip(cid)->restore));
    // Incoherente: se ignora.
    Project p2 = p;
    p2.findClip(cid)->mediaId = "otro";
    Project q2;
    CHECK(deserializeProject(serializeProject(p2, pool, dir), dir, q2, refs, err));
    CHECK(q2.findClip(cid) != nullptr && q2.findClip(cid)->restore.empty());
}

TEST(restaurar_clip_calcula_todo_el_archivo) {
    constexpr int kSr = 48000;
    // Estereo: tono + ruido + zumbido de 50 Hz + un clic en cada canal.
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(2, kSr * 2, kSr);
    std::mt19937 rng(9);
    std::normal_distribution<float> nd(0.0f, 0.003f);
    for (int c = 0; c < 2; ++c)
        for (int64_t i = 0; i < b->frames; ++i) {
            const double t = double(i) / kSr;
            const double tone = i > kSr / 2 ? 0.2 * std::sin(2 * 3.14159265358979 * 330 * t) : 0.0;
            b->channels[size_t(c)][size_t(i)] = float(tone + 0.02 * std::sin(2 * 3.14159265358979 * 50 * t)) + nd(rng);
        }
    b->channels[0][kSr] += 0.5f;
    b->channels[1][kSr + 7000] -= 0.5f;
    ClipRestore r;
    r.sourceMediaId = "voz";
    r.noise = r.clicks = true;
    r.humHz = 50;
    // El id cambia con los ajustes que cambian el sonido y no con los que no se usan.
    const std::string id0 = restore::restoreMediaId(r);
    ClipRestore r2 = r;
    r2.noiseDb = 20;
    CHECK(restore::restoreMediaId(r2) != id0);
    ClipRestore r3 = r;
    r3.active = false;
    CHECK(restore::restoreMediaId(r3) == id0);
    CHECK(id0.rfind("rest-", 0) == 0);
    CHECK(restore::detectHumIn(*b) == 50);

    restore::Report rep;
    float lastProg = 0.0f;
    bool monotonic = true;
    auto out = restore::renderRestored(*b, r, &rep, [&](float f) {
        monotonic = monotonic && f >= lastProg - 1e-6f;
        lastProg = f;
        return true;
    });
    CHECK(out != nullptr);
    if (!out) return;
    CHECK(out->frames == b->frames && out->numChannels() == 2 && out->sampleRate == kSr);
    CHECK(rep.clicks == 2);
    CHECK(monotonic);
    CHECK_NEAR(lastProg, 1.0, 1e-6);
    // Silencio inicial (solo ruido y zumbido): bastante mas bajo despues.
    double eIn = 0, eOut = 0;
    for (int64_t i = 2000; i < kSr / 2 - 2000; ++i) {
        eIn += double(b->channels[0][size_t(i)]) * b->channels[0][size_t(i)];
        eOut += double(out->channels[0][size_t(i)]) * out->channels[0][size_t(i)];
    }
    const double dropDb = 10 * std::log10(eIn / std::max(eOut, 1e-30));
    std::printf("  [info] clip restaurado: fondo %.1f dB mas bajo, %d clics\n", dropDb, rep.clicks);
    CHECK(dropDb > 15.0);
    // Cancelar devuelve nullptr.
    CHECK(restore::renderRestored(*b, r, nullptr, [](float) { return false; }) == nullptr);
}
