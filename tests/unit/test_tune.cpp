// Pruebas de SURGE TUNE: modelo del clip afinado, guardado y calculo de la region.
#include <algorithm>
#include <cmath>

#include "services/projects/project_io.h"
#include "services/tune/clip_tune.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {

constexpr int kSr = 48000;
constexpr double kPi = 3.14159265358979323846;

// Voz sintetica estereo (derecha a mitad de nivel) con altura por tramos (midi <= 0 = silencio).
std::shared_ptr<AudioBuffer> stereoVoice(const std::vector<std::pair<double, double>>& segs) {
    std::vector<float> v;
    double phase = 0.0;
    for (auto& [secs, midi] : segs) {
        const int64_t n = int64_t(secs * kSr);
        for (int64_t i = 0; i < n; ++i) {
            if (midi <= 0) {
                v.push_back(0.0f);
                continue;
            }
            const double f = pitch::midiToHz(midi);
            phase += 2 * kPi * f / kSr;
            if (phase > 2 * kPi * 1000) phase -= 2 * kPi * 1000;
            double s = 0.0;
            for (int k = 1; k * f < 5000.0; ++k) s += std::sin(k * phase) / std::pow(k, 1.2);
            v.push_back(float(s) * 0.15f);
        }
    }
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(2, int64_t(v.size()), kSr);
    for (size_t i = 0; i < v.size(); ++i) {
        b->channels[0][i] = v[i];
        b->channels[1][i] = v[i] * 0.5f;
    }
    return b;
}

// Altura mediana (MIDI) de los analisis con tono entre a y b segundos.
float medianMidi(const pitch::Track& t, double a, double b) {
    std::vector<float> m;
    for (size_t k = 0; k < t.size(); ++k)
        if (t.voiced(k) && t.timeOf(k) >= a && t.timeOf(k) <= b) m.push_back(t.midi[k]);
    if (m.empty()) return 0.0f;
    std::nth_element(m.begin(), m.begin() + long(m.size() / 2), m.end());
    return m[m.size() / 2];
}

}  // namespace

TEST(tune_clip_afinado_ab_y_quitar) {
    Project p;
    p.sampleRate = kSr;
    MediaPool pool;
    auto src = mediaFrom(sine(1, 4 * kSr, kSr, 220, 0.3f), "voz.wav");
    pool.add(src);
    std::string tid = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    std::string cid = edit::addClip(p, tid, *src, 10000);
    Clip* c = p.findClip(cid);
    c->offset = 1000;
    c->length = 48000;

    ClipTune data;
    data.sourceOffset = 500;
    data.length = 60000;
    data.notes = {{0, 10, 57.3f, 57.0f}};
    // La region debe cubrir el clip.
    ClipTune corta = data;
    corta.length = 20000;
    CHECK(!edit::applyClipTune(p, cid, "afinado", corta));
    CHECK(edit::applyClipTune(p, cid, "afinado", data));
    c = p.findClip(cid);
    CHECK(c->mediaId == "afinado");
    CHECK(c->tune.sourceMediaId == src->id);
    CHECK(c->offset == 500);
    CHECK(edit::clipSourceOffset(*c) == 1000);

    // A/B: el original suena en el mismo sitio.
    CHECK(edit::setClipTuneActive(p, cid, false));
    c = p.findClip(cid);
    CHECK(c->mediaId == src->id && c->offset == 1000 && c->start == 10000);
    CHECK(edit::clipSourceOffset(*c) == 1000);
    // Recortado sobre el original mas alla de la region: al volver a la afinada se ajusta.
    c->start = 9000;
    c->offset = 0;
    c->length = 70000;
    CHECK(edit::setClipTuneActive(p, cid, true));
    c = p.findClip(cid);
    CHECK(c->mediaId == "afinado");
    CHECK(c->offset == 0);
    CHECK(c->start == 9500);
    CHECK(c->length == 60000);

    // Volver a afinar un clip ya afinado conserva el original de verdad.
    ClipTune otra = data;
    otra.tunedMediaId = "x";
    CHECK(edit::applyClipTune(p, cid, "afinado2", otra));
    c = p.findClip(cid);
    CHECK(c->tune.sourceMediaId == src->id);
    CHECK(c->tune.tunedMediaId == "afinado2");

    // El id del audio afinado depende de lo que suena, no de la tonalidad.
    ClipTune h1 = data, h2 = data;
    h1.sourceMediaId = h2.sourceMediaId = src->id;
    h2.key = 3;
    h2.scale = 0;
    CHECK(tune::tuneMediaId(h1) == tune::tuneMediaId(h2));
    h2.notes[0].target = 58.0f;
    CHECK(tune::tuneMediaId(h1) != tune::tuneMediaId(h2));
    h2 = h1;
    h2.amount = 0.5f;
    CHECK(tune::tuneMediaId(h1) != tune::tuneMediaId(h2));
    CHECK(tune::tuneMediaId(h1).rfind("tune-", 0) == 0);

    CHECK(edit::removeClipTune(p, cid));
    c = p.findClip(cid);
    CHECK(c->tune.empty());
    CHECK(c->mediaId == src->id && c->offset == 500 && c->start == 9500);
    CHECK(!edit::removeClipTune(p, cid));
}

TEST(tune_se_guarda_y_se_abre) {
    Project p;
    p.sampleRate = kSr;
    MediaPool pool;
    auto src = mediaFrom(sine(1, kSr, kSr, 220, 0.3f), "voz.wav");
    auto tuned = mediaFrom(sine(1, kSr / 2, kSr, 220, 0.3f), "voz_afinado.wav");
    tuned->path.clear();  // aun no escrito en disco
    tuned->derived = tuned->pendingWrite = true;
    pool.add(src);
    pool.add(tuned);
    std::string tid = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    std::string cid = edit::addClip(p, tid, *src, 0);
    p.findClip(cid)->length = kSr / 2;
    ClipTune data;
    data.length = kSr / 2;
    data.key = 2;
    data.scale = 1;
    data.amount = 0.75f;
    data.flatten = 0.5f;
    data.transitionMs = 80.0f;
    data.notes = {{0, 30, 57.3f, 57.0f}, {40, 90, 60.1f, 62.0f}};
    CHECK(edit::applyClipTune(p, cid, tuned->id, data));
    CHECK(edit::setClipTuneActive(p, cid, false));

    const fs::path dir = fs::temp_directory_path();
    std::string text = serializeProject(p, pool, dir);
    Project q;
    std::vector<MediaRef> refs;
    std::string err;
    CHECK(deserializeProject(text, dir, q, refs, err));
    // Se guardan el original y la version afinada (sin ruta: se vuelve a calcular).
    bool hasSrc = false, hasTuned = false;
    for (auto& r : refs) {
        if (r.id == src->id) hasSrc = true;
        if (r.id == tuned->id) {
            hasTuned = true;
            CHECK(r.relativePath.empty() && r.absolutePath.empty());
        }
    }
    CHECK(hasSrc && hasTuned);
    const Clip* c = q.findClip(cid);
    CHECK(c != nullptr);
    if (!c) return;
    const ClipTune& tu = c->tune;
    CHECK(!tu.empty());
    CHECK(!tu.active);
    CHECK(c->mediaId == src->id);
    CHECK(tu.tunedMediaId == tuned->id);
    CHECK(tu.length == kSr / 2);
    CHECK(tu.key == 2 && tu.scale == 1);
    CHECK_NEAR(tu.amount, 0.75, 1e-6);
    CHECK_NEAR(tu.flatten, 0.5, 1e-6);
    CHECK_NEAR(tu.transitionMs, 80.0, 1e-6);
    CHECK(tu.notes.size() == 2);
    if (tu.notes.size() == 2) {
        CHECK(tu.notes[1].first == 40 && tu.notes[1].last == 90);
        CHECK_NEAR(tu.notes[1].center, 60.1, 1e-5);
        CHECK_NEAR(tu.notes[1].target, 62.0, 1e-5);
    }

    // Datos incoherentes (el clip no usa ninguno de los dos medios): se ignora la afinacion.
    Project p2 = p;
    p2.findClip(cid)->mediaId = "otro";
    Project r;
    CHECK(deserializeProject(serializeProject(p2, pool, dir), dir, r, refs, err));
    CHECK(r.findClip(cid) != nullptr && r.findClip(cid)->tune.empty());
}

TEST(tune_calcula_la_region_alineada_y_afinada) {
    // 0,2 s de silencio, 0,8 s a 57,4 (La3 desafinado +40 cents), 0,2 s silencio, 0,6 s a 59,7.
    auto src = stereoVoice({{0.2, 0}, {0.8, 57.4}, {0.2, 0}, {0.6, 59.7}, {0.2, 0}});
    const int64_t off = 4800, len = src->frames - 9600;

    tune::Analysis an;
    CHECK(tune::analyzeRegion(*src, off, len, an));
    CHECK(an.notes.size() == 2);
    if (an.notes.size() != 2) return;
    CHECK_NEAR(an.notes[0].center, 57.4, 0.05);
    CHECK_NEAR(an.notes[1].center, 59.7, 0.05);
    pitch::snapNotes(an.notes, 9, pitch::Scale::Minor);  // La menor
    CHECK_NEAR(an.notes[0].target, 57.0, 1e-6);
    CHECK_NEAR(an.notes[1].target, 60.0, 1e-6);

    ClipTune tu;
    tu.sourceOffset = off;
    tu.length = len;
    tu.notes = tune::toTuneNotes(an.notes);
    auto out = tune::renderTuned(*src, tu, &an.track);
    CHECK(out != nullptr);
    if (!out) return;
    CHECK(out->frames == len && out->numChannels() == 2 && out->sampleRate == kSr);
    CHECK(!out->hasNonFinite());
    tune::Analysis res;
    CHECK(tune::analyzeRegion(*out, 0, len, res));
    // Centro de cada nota (lejos de los bordes): llega al objetivo.
    CHECK_NEAR(medianMidi(res.track, 0.2, 0.8), 57.0, 0.05);
    CHECK_NEAR(medianMidi(res.track, 1.25, 1.65), 60.0, 0.05);
    // El canal derecho sigue a mitad de nivel (mismo proceso en los dos canales).
    double l = 0, r = 0;
    for (int64_t i = 0; i < len; ++i) {
        l += double(out->channels[0][size_t(i)]) * out->channels[0][size_t(i)];
        r += double(out->channels[1][size_t(i)]) * out->channels[1][size_t(i)];
    }
    CHECK_NEAR(std::sqrt(r / l), 0.5, 0.01);

    // Sin correccion (cantidad 0) la region sale igual que el original: alineada, sin retardo.
    ClipTune cero = tu;
    cero.amount = 0.0f;
    auto same = tune::renderTuned(*src, cero, &an.track);
    CHECK(same != nullptr);
    if (!same) return;
    double err = 0, ref = 0;
    for (int64_t i = 0; i < len; ++i) {
        const double d = same->channels[0][size_t(i)] - src->channels[0][size_t(off + i)];
        err += d * d;
        ref += double(src->channels[0][size_t(off + i)]) * src->channels[0][size_t(off + i)];
    }
    CHECK(10.0 * std::log10(ref / std::max(err, 1e-30)) > 60.0);

    // Sin analisis previo se vuelve a analizar y el resultado es el mismo.
    auto again = tune::renderTuned(*src, tu, nullptr);
    CHECK(again != nullptr);
    if (!again) return;
    double md = 0;
    for (int64_t i = 0; i < len; ++i)
        md = std::max(md, double(std::fabs(again->channels[0][size_t(i)] - out->channels[0][size_t(i)])));
    CHECK(md < 1e-6);

    // Cancelar devuelve nullptr.
    CHECK(tune::renderTuned(*src, tu, &an.track, [](float) { return false; }) == nullptr);
}
