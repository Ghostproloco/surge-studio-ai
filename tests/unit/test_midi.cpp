// Pruebas de la fase 9: instrumentos, clips MIDI, piano roll (edicion) y archivos .mid.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

#include "engine/audio/audio_engine.h"
#include "engine/rendering/renderer.h"
#include "engine/timeline/midi_edit.h"
#include "services/midi/smf.h"
#include "services/projects/project_io.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {

constexpr int kSr = 48000;

// Pista de SURGE Synth con onda senoidal pura (sin osc 2 ni envolvente de filtro).
struct SynthRig {
    Project p;
    MediaPool pool;
    TrackSlots slots;
    std::string tid, cid;
    explicit SynthRig(InstrumentType type = InstrumentType::Synth) {
        p.sampleRate = kSr;
        Track& t = edit::addInstrumentTrack(p, "Synth", type);
        tid = t.id;
        if (type == InstrumentType::Synth) {
            t.instrument.params[instp::SyWave] = 3;
            t.instrument.params[instp::SyMix2] = 0;
            t.instrument.params[instp::SyCutoff] = 18000;
            t.instrument.params[instp::SyEnvAmt] = 0;
            t.instrument.params[instp::SyReso] = 0;
        }
        cid = edit::addMidiClip(p, tid, 0, kSr * 4);
    }
    Clip& clip() { return *p.findClip(cid); }
    void note(double startS, double lenS, int pitch, int vel = 127) {
        midi::addNote(clip(), {int64_t(startS * kSr), int64_t(lenS * kSr), pitch, vel});
    }
    std::vector<float> L, R;
    void render(int64_t pos, int frames, int block = 0) {
        auto g = buildRenderGraph(p, pool, slots);
        Renderer r;
        r.setSampleRate(kSr);
        L.assign(size_t(frames), 0.0f);
        R.assign(size_t(frames), 0.0f);
        const int b = block > 0 ? block : frames;
        for (int d = 0; d < frames; d += b) {
            const int n = std::min(b, frames - d);
            r.render(*g, pos + d, n, L.data() + d, R.data() + d, nullptr);
        }
    }
};

double rms(const std::vector<float>& v, size_t a, size_t b) {
    double s = 0;
    for (size_t i = a; i < b; ++i) s += double(v[i]) * v[i];
    return std::sqrt(s / double(std::max<size_t>(1, b - a)));
}
float peak(const std::vector<float>& v, size_t a, size_t b) {
    float m = 0;
    for (size_t i = a; i < b; ++i) m = std::max(m, std::fabs(v[i]));
    return m;
}
// Frecuencia por cruces por cero ascendentes (con interpolacion).
double freqOf(const std::vector<float>& v, size_t a, size_t b) {
    double first = -1, last = -1;
    int count = 0;
    for (size_t i = a + 1; i < b; ++i)
        if (v[i - 1] < 0.0f && v[i] >= 0.0f) {
            const double t = double(i - 1) + double(-v[i - 1]) / double(v[i] - v[i - 1]);
            if (first < 0) first = t;
            else ++count;
            last = t;
        }
    return count > 0 ? double(count) * kSr / (last - first) : 0.0;
}

}  // namespace

TEST(sinte_nota_suena_a_su_altura_y_se_apaga) {
    SynthRig r;
    r.note(0.0, 0.5, 69);  // La4 = 440 Hz
    r.render(0, int(1.3 * kSr));
    CHECK_NEAR(freqOf(r.L, kSr / 10, kSr * 4 / 10), 440.0, 0.5);
    CHECK(rms(r.L, kSr / 10, kSr * 4 / 10) > 0.05);
    // Liberacion de 250 ms: a -80 dB en ~0,5 s tras soltar.
    CHECK(peak(r.L, size_t(1.1 * kSr), size_t(1.3 * kSr)) < 1e-3f);
    // Las dos salidas iguales (voz mono al centro con ley de balance).
    CHECK_NEAR(r.L[kSr / 5], r.R[kSr / 5], 1e-6);
    // Otra nota: Do5 = 523,25 Hz.
    SynthRig r2;
    r2.note(0.0, 0.5, 72);
    r2.render(0, kSr / 2);
    CHECK_NEAR(freqOf(r2.L, kSr / 10, kSr * 4 / 10), 523.25, 0.5);
}

TEST(sinte_igual_con_cualquier_tamano_de_bloque) {
    SynthRig r;
    r.clip().notes.clear();
    auto& prm = r.p.findTrack(r.tid)->instrument.params;
    prm = instrumentDefaults(InstrumentType::Synth);  // sierra, filtro con envolvente
    for (int k = 0; k < 8; ++k) r.note(0.05 * k + 0.0013 * k, 0.07, 48 + k * 3, 60 + k * 8);
    r.render(0, kSr);
    const auto whole = r.L;
    r.render(0, kSr, 67);
    double maxd = 0;
    for (size_t i = 0; i < whole.size(); ++i) maxd = std::max(maxd, double(std::fabs(whole[i] - r.L[i])));
    CHECK(maxd < 1e-6);
    CHECK(rms(whole, 0, whole.size()) > 0.01);
}

TEST(sinte_salto_arranca_la_nota_en_curso) {
    SynthRig r;
    r.note(0.0, 2.0, 60);
    r.render(kSr, kSr / 10);  // empieza a mitad de la nota
    CHECK(rms(r.L, 0, size_t(kSr / 50)) > 0.05);
    CHECK_NEAR(freqOf(r.L, 0, r.L.size()), 261.63, 1.0);
    // Una nota que empieza antes del clip no suena (el clip la recorta por delante).
    SynthRig r2;
    r2.note(0.0, 1.0, 60);
    edit::trimClipStart(r2.p, r2.cid, kSr / 2, INT64_MAX / 4);
    r2.render(0, kSr);
    CHECK(peak(r2.L, 0, r2.L.size()) == 0.0f);
}

TEST(sinte_velocidad_y_clip_silenciado) {
    SynthRig fuerte, suave;
    fuerte.note(0, 0.3, 60, 127);
    suave.note(0, 0.3, 60, 40);
    fuerte.render(0, kSr / 4);
    suave.render(0, kSr / 4);
    CHECK(rms(suave.L, 0, suave.L.size()) < rms(fuerte.L, 0, fuerte.L.size()) * 0.6);
    fuerte.clip().muted = true;
    fuerte.render(0, kSr / 4);
    CHECK(peak(fuerte.L, 0, fuerte.L.size()) == 0.0f);
}

TEST(sinte_muchas_notas_sin_valores_invalidos) {
    SynthRig r;
    auto& prm = r.p.findTrack(r.tid)->instrument.params;
    prm = instrumentDefaults(InstrumentType::Synth);
    prm[instp::SyReso] = 100;
    prm[instp::SyCutoff] = 18000;
    prm[instp::SyEnvAmt] = 100;
    for (int k = 0; k < 40; ++k) r.note(0.001 * k, 0.5, 20 + k * 2);  // mas que voces
    r.render(0, kSr);
    bool finite = true;
    for (float v : r.L) finite = finite && std::isfinite(v);
    CHECK(finite);
    CHECK(peak(r.L, 0, r.L.size()) < 8.0f);
}

TEST(sampler_cambia_la_altura_desde_la_nota_raiz) {
    SynthRig r(InstrumentType::Sampler);
    auto m = mediaFrom(sine(1, kSr, kSr, 440.0, 0.5f), "la.wav");
    r.pool.add(m);
    Track& t = *r.p.findTrack(r.tid);
    t.instrument.sampleMediaId = m->id;
    t.instrument.params[instp::SaRoot] = 69;
    r.note(0.0, 0.4, 81);  // una octava arriba
    r.note(1.0, 0.4, 69);  // la raiz
    r.render(0, int(1.5 * kSr));
    CHECK_NEAR(freqOf(r.L, kSr / 20, kSr * 3 / 10), 880.0, 1.0);
    CHECK_NEAR(freqOf(r.L, size_t(1.05 * kSr), size_t(1.3 * kSr)), 440.0, 0.5);
    // A la altura raiz la amplitud es la del audio (0,5) con velocidad maxima.
    CHECK_NEAR(peak(r.L, size_t(1.1 * kSr), size_t(1.3 * kSr)), 0.5, 0.02);
    // Liberacion de 150 ms: silencio antes de la siguiente nota.
    CHECK(peak(r.L, size_t(0.8 * kSr), size_t(0.99 * kSr)) < 1e-3f);
}

TEST(sampler_sonar_entera_ignora_soltar) {
    SynthRig r(InstrumentType::Sampler);
    auto m = mediaFrom(sine(2, kSr / 2, kSr, 220.0, 0.5f), "golpe.wav");
    r.pool.add(m);
    Track& t = *r.p.findTrack(r.tid);
    t.instrument.sampleMediaId = m->id;
    t.instrument.params[instp::SaRoot] = 60;
    t.instrument.params[instp::SaOneShot] = 1;
    r.note(0.0, 0.01, 60);  // nota muy corta
    r.render(0, kSr);
    CHECK(rms(r.L, size_t(0.3 * kSr), size_t(0.45 * kSr)) > 0.1);   // sigue sonando
    CHECK(peak(r.L, size_t(0.55 * kSr), size_t(kSr)) == 0.0f);    // y acaba con la muestra
    // Sin muestra: silencio sin fallos.
    t.instrument.sampleMediaId.clear();
    r.render(0, kSr / 4);
    CHECK(peak(r.L, 0, r.L.size()) == 0.0f);
}

TEST(instrumento_notas_en_vivo) {
    InstrumentProcessor ip(InstrumentType::Synth, kSr);
    InstParams p = instrumentDefaults(InstrumentType::Synth);
    std::vector<float> L(4800), R(4800);
    CHECK(!ip.active());
    CHECK(ip.pushLive(true, 64, 0.9f));
    CHECK(ip.active());
    ip.render(nullptr, 0, 0, 4800, false, p, {}, L.data(), R.data());
    CHECK(ip.activeVoices() == 1);
    CHECK(rms(L, 1000, 4800) > 0.01);
    CHECK(ip.pushLive(false, 64, 0.0f));
    for (int k = 0; k < 20; ++k) {
        std::fill(L.begin(), L.end(), 0.0f);
        ip.render(nullptr, 0, 0, 4800, false, p, {}, L.data(), R.data());
    }
    CHECK(!ip.active());
    // La cola se llena sin bloquearse.
    int ok = 0;
    for (int k = 0; k < 400; ++k) ok += ip.pushLive(true, 60, 0.5f) ? 1 : 0;
    CHECK(ok == 256);
    ip.allLiveOff();
    ip.render(nullptr, 0, 0, 4800, false, p, {}, L.data(), R.data());
    CHECK(ip.activeVoices() <= kInstVoices);
}

TEST(motor_parado_toca_el_teclado_en_vivo) {
    Project p;
    p.sampleRate = kSr;
    MediaPool pool;
    TrackSlots slots;
    InstrumentRegistry reg;
    const std::string tid = edit::addInstrumentTrack(p, "Synth", InstrumentType::Synth).id;
    AudioEngine engine;
    engine.publish(buildRenderGraph(p, pool, slots, nullptr, &reg));
    std::vector<float> buf(1024 * 2);
    engine.audioCallback(buf.data(), 1024);
    CHECK(peak(buf, 0, buf.size()) == 0.0f);
    InstrumentProcessor* ip = reg.find(tid);
    CHECK(ip != nullptr);
    ip->pushLive(true, 60, 1.0f);
    engine.audioCallback(buf.data(), 1024);
    CHECK(peak(buf, 0, buf.size()) > 0.01f);
    CHECK(engine.position() == 0);  // el transporte no avanza
    // Silenciar la pista tambien silencia lo que se toca en vivo.
    p.tracks[0].mute = true;
    engine.publish(buildRenderGraph(p, pool, slots, nullptr, &reg));
    for (int k = 0; k < 4; ++k) engine.audioCallback(buf.data(), 1024);
    CHECK(peak(buf, 0, buf.size()) < 1e-4f);
}

TEST(grafo_cola_del_instrumento) {
    SynthRig r;
    r.note(0, 0.5, 60);
    r.p.findTrack(r.tid)->instrument.params[instp::SyRel] = 2000;
    auto g = buildRenderGraph(r.p, r.pool, r.slots);
    CHECK(g->tailFrames >= int64_t(3.9 * kSr));
    CHECK(g->tracks.size() == 1);
    CHECK(g->tracks[0].notes.size() == 1);
}

TEST(midi_edicion_de_notas) {
    Clip c;
    c.midi = true;
    c.start = 1000;
    c.offset = 0;
    c.length = 10000;
    const int a = midi::addNote(c, {100, 200, 60, 100});
    const int b = midi::addNote(c, {500, 5, 130, 0});  // se limita
    CHECK(c.notes[size_t(b)].pitch == 127);
    CHECK(c.notes[size_t(b)].velocity == 1);
    CHECK(c.notes[size_t(b)].length == midi::kMinNoteLength);
    // Mover limitado: el grupo se mueve igual.
    CHECK(midi::moveNotes(c, {a, b}, -1000, 5));
    CHECK(c.notes[size_t(a)].start == 0);
    CHECK(c.notes[size_t(b)].start == 400);
    CHECK(c.notes[size_t(a)].pitch == 60);  // la otra ya estaba en 127
    CHECK(!midi::moveNotes(c, {a, b}, -5, 1));
    CHECK(midi::resizeNotes(c, {a}, -10000));
    CHECK(c.notes[size_t(a)].length == midi::kMinNoteLength);
    CHECK(midi::setVelocity(c, {a, b}, 90));
    CHECK(midi::addVelocity(c, {a}, 100));
    CHECK(c.notes[size_t(a)].velocity == 127);
    CHECK(midi::noteAt(c, 405, 127) == b);
    CHECK(midi::noteAt(c, 405, 60) == -1);
    CHECK(midi::notesInRect(c, 0, 100, 0, 127).size() == 1);
    CHECK(midi::notesInRect(c, 0, 1000, 127, 0).size() == 2);
    CHECK(midi::deleteNotes(c, {a, a, 7}) == 1);
    CHECK(c.notes.size() == 1);
}

TEST(midi_pintar_una_rampa_de_velocidad) {
    Clip c;
    c.midi = true;
    c.length = 10000;
    for (int i = 0; i < 6; ++i) midi::addNote(c, {i * 1000, 500, 60 + i, 100});
    // De un tirón, de la primera a la última: cada una coge la altura de la línea en su sitio.
    CHECK(midi::paintVelocity(c, {}, 0, 20, 5000, 120, 50));
    for (int i = 0; i < 6; ++i) CHECK(c.notes[size_t(i)].velocity == 20 + 20 * i);
    // Hacia atrás sale lo mismo.
    CHECK(!midi::paintVelocity(c, {}, 5000, 120, 0, 20, 50));
    // Solo por donde pasa, con algo de margen.
    CHECK(midi::paintVelocity(c, {}, 1960, 64, 2960, 64, 50));
    CHECK(c.notes[1].velocity == 40 && c.notes[2].velocity == 64 && c.notes[3].velocity == 64 && c.notes[4].velocity == 100);
    // Un clic en una nota, y un acorde entero.
    midi::addNote(c, {4000, 500, 72, 90});
    CHECK(midi::paintVelocity(c, {}, 4010, 33, 4010, 33, 50));
    CHECK(c.notes[4].velocity == 33 && c.notes[6].velocity == 33 && c.notes[5].velocity == 120);
    // Con varias elegidas, solo esas. Y nunca fuera de 1 a 127.
    CHECK(midi::paintVelocity(c, {0, 5}, 0, -40, 5000, 300, 0));
    CHECK(c.notes[0].velocity == 1 && c.notes[5].velocity == 127 && c.notes[1].velocity == 40);
}

TEST(midi_cuantizar_a_la_rejilla_de_la_linea_temporal) {
    Clip c;
    c.midi = true;
    c.start = 300;  // origen del clip fuera de la rejilla
    c.length = 100000;
    midi::addNote(c, {1180, 1000, 60, 100});  // absoluto 1480 -> 1000
    midi::addNote(c, {1820, 900, 62, 100});   // absoluto 2120 -> 2000
    CHECK(midi::quantizeNotes(c, midi::allNotes(c), 1000) == 2);
    CHECK(c.start + c.notes[0].start == 1000);
    CHECK(c.start + c.notes[1].start == 2000);
    CHECK(c.notes[0].length == 1000);  // sin 'ends' la duracion no cambia
    CHECK(c.notes[1].length == 900);
    // Mitad de fuerza.
    Clip d;
    d.midi = true;
    d.length = 100000;
    midi::addNote(d, {1400, 100, 60, 100});
    midi::quantizeNotes(d, {0}, 1000, 0.5f);
    CHECK(d.notes[0].start == 1200);
    // Con finales.
    midi::quantizeNotes(d, {0}, 1000, 1.0f, true);
    CHECK(d.notes[0].start == 1000);
    CHECK(d.notes[0].length == 1000);  // 100 muestras: una celda como minimo
}

TEST(midi_clip_dividido_y_reglas_de_pista) {
    Project p;
    p.sampleRate = kSr;
    const std::string it = edit::addInstrumentTrack(p, "I", InstrumentType::Synth).id;
    const std::string at = edit::addTrack(p, "A", TrackRole::Other).id;
    const std::string cid = edit::addMidiClip(p, it, 1000, 9000);
    CHECK(edit::addMidiClip(p, at, 0, 100).empty());  // no en pistas de audio
    Clip* c = p.findClip(cid);
    midi::addNote(*c, {0, 2000, 60, 100});     // abs 1000..3000
    midi::addNote(*c, {4000, 2000, 64, 100});  // abs 5000..7000
    const std::string right = edit::splitClip(p, cid, 6000);
    CHECK(!right.empty());
    auto l = midi::audibleNotes(*p.findClip(cid));
    auto r = midi::audibleNotes(*p.findClip(right));
    CHECK(l.size() == 2);
    CHECK(l[1].end == 6000);  // cortada en el final del clip
    CHECK(r.empty());         // la nota que empezo antes no se repite
    // Mover a una pista de audio no se puede; en grupo solo se mueve en el tiempo.
    CHECK(!edit::moveClip(p, cid, at, 0));
    CHECK(edit::moveClips(p, {cid}, 500, 1));
    CHECK(edit::trackIndexOfClip(p, cid) == 0);
    CHECK(p.findClip(cid)->start == 1500);
    // Pegar debajo de la ultima pista crea una pista de instrumento.
    auto cb = edit::copyClips(p, {cid});
    auto ids = edit::pasteClips(p, cb, 2, 0);
    CHECK(ids.size() == 1);
    CHECK(p.tracks.size() == 3);
    CHECK(p.tracks[2].isInstrument());
    // Pegar en una pista de audio: se ignora.
    CHECK(edit::pasteClips(p, cb, 1, 0).empty());
}

TEST(proyecto_con_instrumentos_se_guarda_y_abre) {
    MediaPool pool;
    Project p;
    p.id = newId();
    p.sampleRate = kSr;
    Track& t = edit::addInstrumentTrack(p, "Bajo ñ", InstrumentType::Sampler);
    const std::string tid = t.id;
    auto m = mediaFrom(sine(1, 4800, kSr, 110, 0.5f), "bajo.wav");
    pool.add(m);
    t.instrument.sampleMediaId = m->id;
    t.instrument.params[instp::SaRoot] = 45;
    t.instrument.params[instp::SaOneShot] = 1;
    const std::string cid = edit::addMidiClip(p, tid, 4800, 96000, "Linea");
    midi::addNote(*p.findClip(cid), {10, 4800, 45, 99});
    midi::addNote(*p.findClip(cid), {9600, 2400, 47, 12});
    Track& a = edit::addTrack(p, "Voz", TrackRole::LeadVocal);
    (void)a;
    const auto dir = tempDir("midi_proj");
    const std::string json = serializeProject(p, pool, dir);
    Project q;
    std::vector<MediaRef> refs;
    std::string err;
    CHECK(deserializeProject(json, dir, q, refs, err));
    CHECK(json.find("\"version\": 3") != std::string::npos);
    CHECK(q.tracks.size() == 2);
    CHECK(q.tracks[0].isInstrument());
    CHECK(!q.tracks[1].isInstrument());
    CHECK(q.tracks[0].instrument.type == InstrumentType::Sampler);
    CHECK(q.tracks[0].instrument.sampleMediaId == m->id);
    CHECK(q.tracks[0].instrument.params[instp::SaRoot] == 45.0f);
    CHECK(q.tracks[0].instrument.params[instp::SaOneShot] == 1.0f);
    const Clip* qc = q.findClip(cid);
    CHECK(qc && qc->midi);
    CHECK(qc && qc->notes == p.findClip(cid)->notes);
    bool sampleSaved = false;
    for (auto& r : refs) sampleSaved = sampleSaved || r.id == m->id;
    CHECK(sampleSaved);
    // Sin instrumentos se sigue guardando en un formato que abren versiones anteriores.
    Project old;
    edit::addTrack(old, "Voz", TrackRole::LeadVocal);
    CHECK(serializeProject(old, pool, dir).find("\"version\": 1") != std::string::npos);
    // Un clip MIDI en una pista de audio (archivo manipulado) se descarta al abrir.
    std::string bad = json;
    const auto pos = bad.find("\"kind\": \"instrument\"");
    CHECK(pos != std::string::npos);
    bad.replace(pos, std::string("\"kind\": \"instrument\"").size(), "\"kind\": \"audio\"");
    Project b;
    CHECK(deserializeProject(bad, dir, b, refs, err));
    CHECK(!b.tracks[0].isInstrument());
    CHECK(b.tracks[0].clips.empty());
}

TEST(smf_escribir_y_leer) {
    smf::File f;
    f.ppq = 480;
    f.tsNum = 3;
    f.tsDen = 8;
    f.tempos = {{0, 97.5}, {1920, 140.0}};
    smf::Track t;
    t.name = "Melodia";
    t.notes = {{0, 480, 60, 100, 0}, {0, 240, 64, 90, 0}, {480, 480, 60, 30, 0}, {960, 1, 36, 127, 9}};
    f.tracks.push_back(t);
    const auto bytes = smf::write(f);
    smf::File g;
    std::string err;
    CHECK(smf::read(bytes, g, err));
    CHECK(g.format == 1);
    CHECK(g.ppq == 480);
    CHECK(g.tsNum == 3 && g.tsDen == 8);
    CHECK(g.tempos.size() == 2);
    CHECK_NEAR(g.tempos[0].bpm, 97.5, 0.01);
    CHECK(g.tempos[1].tick == 1920);
    CHECK(g.tracks.size() == 2);  // pista de tempo + la de notas
    CHECK(g.tracks[1].name == "Melodia");
    CHECK(g.tracks[1].notes.size() == 4);
    // Misma nota repetida pegada: la primera acaba donde empieza la segunda.
    int sixty = 0;
    for (auto& n : g.tracks[1].notes)
        if (n.pitch == 60) {
            CHECK(n.lenTicks == 480);
            ++sixty;
        }
    CHECK(sixty == 2);
    CHECK(g.tracks[1].notes.back().channel == 9);
}

TEST(smf_estado_en_curso_y_velocidad_cero) {
    // Formato 0 a mano: estado en curso, nota-on con velocidad 0 como nota-off, dos canales,
    // un controlador, un sysex y un trozo desconocido.
    std::vector<uint8_t> d = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96,
                              'X', 'Y', 'Z', 'W', 0, 0, 0, 2, 1, 2};
    std::vector<uint8_t> trk = {
        0x00, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20,  // 120 bpm
        0x00, 0x90, 60, 100,                       // canal 1
        0x00, 64, 80,                              // estado en curso
        0x00, 0xB0, 7, 100,                        // controlador (se ignora)
        0x00, 0xF0, 0x02, 0x7E, 0xF7,              // sysex
        0x60, 0x90, 60, 0,                         // nota-off por velocidad 0 (tras 96 pulsos)
        0x00, 64, 0,
        0x00, 0x91, 50, 70,                        // canal 2
        0x83, 0x00, 0x81, 50, 0,                   // 384 pulsos despues (VLQ de 2 bytes)
        0x00, 0xFF, 0x2F, 0x00};
    d.insert(d.end(), {'M', 'T', 'r', 'k', 0, 0, 0, uint8_t(trk.size())});
    d.insert(d.end(), trk.begin(), trk.end());
    smf::File f;
    std::string err;
    CHECK(smf::read(d, f, err));
    CHECK(f.format == 0);
    CHECK(f.tracks.size() == 1);
    CHECK(f.tracks[0].notes.size() == 3);
    CHECK(f.tracks[0].notes[0].lenTicks == 96);
    CHECK(f.tracks[0].notes[2].channel == 1);
    CHECK(f.tracks[0].notes[2].lenTicks == 384);
    // Importar: una pista por canal, notas por pulsos al tempo del proyecto (no al del archivo).
    Project p;
    p.sampleRate = kSr;
    p.bpm = 60.0;  // una negra = 1 s
    auto ids = smf::importToProject(f, p, 0, "archivo");
    CHECK(ids.size() == 2);
    CHECK(p.tracks.size() == 2);
    CHECK(p.tracks[0].isInstrument());
    const Clip& c = p.tracks[0].clips.at(0);
    auto abs = midi::audibleNotes(c);
    CHECK(abs.size() == 2);
    CHECK(abs[0].start == 0);
    CHECK(abs[0].end == kSr);  // 96 pulsos = 1 negra = 1 s
    const Clip& c2 = p.tracks[1].clips.at(0);
    auto abs2 = midi::audibleNotes(c2);
    CHECK(abs2.size() == 1);
    CHECK(abs2[0].start == kSr);
    CHECK(abs2[0].end == 5 * kSr);
    CHECK(c2.start == 0);  // compas de la primera nota (4/4 a 60 bpm = 4 s)
    CHECK(c2.length >= 5 * kSr);
}

TEST(smf_proyecto_exportar_e_importar_igual) {
    Project p;
    p.sampleRate = kSr;
    p.bpm = 128.0;
    const std::string tid = edit::addInstrumentTrack(p, "Acordes", InstrumentType::Synth).id;
    const std::string cid = edit::addMidiClip(p, tid, 0, int64_t(p.samplesPerBar() * 2));
    const int64_t beat = int64_t(std::llround(p.samplesPerBeat()));
    for (int k = 0; k < 8; ++k) midi::addNote(*p.findClip(cid), {k * beat, beat / 2, 60 + k, 20 + k * 10});
    auto f = smf::exportFromProject(p);
    CHECK(f.tracks.size() == 1);
    CHECK(f.tracks[0].notes.size() == 8);
    CHECK(f.tracks[0].notes[3].tick == 3 * 960);
    CHECK(f.tracks[0].notes[3].lenTicks == 480);
    smf::File g;
    std::string err;
    CHECK(smf::read(smf::write(f), g, err));
    Project q;
    q.sampleRate = kSr;
    q.bpm = 128.0;
    smf::importToProject(g, q, 0, "x");
    CHECK(q.tracks.size() == 1);
    auto a = midi::audibleNotes(p.tracks[0].clips[0]);
    auto b = midi::audibleNotes(q.tracks[0].clips[0]);
    CHECK(a.size() == b.size());
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
        CHECK(std::llabs(a[i].start - b[i].start) <= 1);
        CHECK(std::llabs(a[i].end - b[i].end) <= 1);
        CHECK(a[i].pitch == b[i].pitch && a[i].velocity == b[i].velocity);
    }
    auto one = smf::exportClip(p, cid);
    CHECK(one.tracks.size() == 1 && one.tracks[0].notes.size() == 8);
}

TEST(smf_archivos_danados_dan_error_sin_fallar) {
    smf::File f;
    std::string err;
    CHECK(!smf::read({}, f, err));
    CHECK(!err.empty());
    std::vector<uint8_t> smpte = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 1, 0xE7, 0x28};
    CHECK(!smf::read(smpte, f, err));
    CHECK(err.find("SMPTE") != std::string::npos);
    std::vector<uint8_t> f2 = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 2, 0, 1, 0, 96};
    CHECK(!smf::read(f2, f, err));
    // Pista cortada en cualquier punto y bytes al azar: error o lectura parcial, nunca un fallo.
    smf::File good;
    good.tracks.push_back({"t", {{0, 100, 60, 100, 0}, {50, 100, 62, 100, 3}}});
    const auto bytes = smf::write(good);
    for (size_t cut = 0; cut < bytes.size(); ++cut) {
        std::vector<uint8_t> part(bytes.begin(), bytes.begin() + long(cut));
        smf::read(part, f, err);
    }
    std::mt19937 rng(7);
    for (int k = 0; k < 300; ++k) {
        auto b = bytes;
        for (int j = 0; j < 4; ++j) b[22 + rng() % (b.size() - 22)] = uint8_t(rng());
        smf::read(b, f, err);
    }
    CHECK(true);
}

TEST(sinte_coste_con_todas_las_voces) {
    SynthRig r;
    auto& prm = r.p.findTrack(r.tid)->instrument.params;
    prm = instrumentDefaults(InstrumentType::Synth);
    for (int k = 0; k < kInstVoices; ++k) r.note(0.0, 10.0, 40 + k * 3);
    const auto t0 = surgetest::CpuClock::now();
    r.render(0, 10 * kSr, 256);
    const double s = std::chrono::duration<double>(surgetest::CpuClock::now() - t0).count();
    std::printf("  [info] SURGE Synth, %d voces, 10 s de audio en %.2f s (%.0fx tiempo real)\n", kInstVoices, s,
                10.0 / s);
    CHECK(s < 10.0);
}
