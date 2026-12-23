// SURGE PRODUCER: escuchar la canción. Una canción sana, y la misma con un fallo puesto a propósito cada vez: hay que encontrarlo, y no inventar otros.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <sstream>

#include "dsp/effects/biquad.h"
#include "dsp/effects/fx_params.h"
#include "services/export/exporter.h"
#include "services/producer/ear.h"
#include "services/producer/mix_moves.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {

constexpr int kRate = 48000;
constexpr double kPi = 3.14159265358979323846;   // M_PI no existe en MinGW

struct Noise {
    uint32_t s = 7;
    float operator()() {
        s = s * 1664525u + 1013904223u;
        return float(int32_t(s)) / 2147483648.0f;
    }
};

// Veinte segundos a 120: estrofa hasta el 10 y estribillo después, un poco más fuerte.
constexpr double kLong = 20, kHook = 10;
struct Fault {
    double hook = 2;           // lo que levanta el estribillo, en dB
    double boom = 0, hiss = 0.0006, ess = 0.05;
    double late = 0, ends = kLong, after = 0, sour = 0;   // 'after': segundos vacíos al final. 'sour': cuánto se va de tono, en semitonos
    bool gap = false, dull = false, broken = false, against = false, cut = false, thin = false, sharp = false, boxy = false;
};
bool hollow(const Fault& f, double t) { return f.gap && t > 4 && t < 8; }

void filter(std::vector<float>& x, BqType type, double hz, double db = 0) {
    Biquad a, b;
    a.design(type, hz, 0.7, db, kRate);
    b.design(type, hz, 0.7, db, kRate);
    for (float& v : x) v = b.tick(a.tick(v, 0), 0);
}
void colour(std::vector<float>& x, const Fault& f) {
    if (f.dull) filter(x, BqType::LowPass, 1200);
    if (f.thin) filter(x, BqType::HighPass, 400);
    if (f.sharp) {
        filter(x, BqType::HighShelf, 2600, 9);
        for (float& v : x) v *= 0.4f;
    }
}

std::shared_ptr<AudioBuffer> beat(const Fault& f) {
    auto out = std::make_shared<AudioBuffer>();
    out->allocate(2, int64_t((f.late + f.ends + f.after) * kRate), kRate);
    Noise noise;
    Biquad bright;
    bright.design(BqType::HighPass, 5000, 0.7, 0, kRate);
    static const double kChord[4][3] = {{220, 262, 330}, {175, 220, 262}, {262, 330, 392}, {196, 247, 294}};
    for (int64_t i = 0; i < int64_t(f.ends * kRate); ++i) {
        const double t = double(i) / kRate, beatAt = std::fmod(t, 0.5), hat = std::fmod(t, 0.25);
        double v = 0.5 * std::sin(2 * kPi * 55 * beatAt + 3 * (1 - std::exp(-beatAt * 40))) * std::exp(-beatAt * 9);
        double wide = 0;
        v += f.boom * (std::sin(2 * kPi * 55 * t) + 0.8 * std::sin(2 * kPi * 110 * t));   // un bajo que no para
        for (const double hz : kChord[int(t / 2) % 4])
            for (int h = 1; h < 12; ++h) (h % 2 ? v : wide) += 0.035 / h * std::sin(2 * kPi * hz * h * t);
        const double hats = double(bright.tick(noise(), 0)) * 0.11 * std::exp(-hat * 45);
        double g = t >= kHook ? std::pow(10, f.hook / 20) : 1.0;
        if (!f.cut) g *= std::min(1.0, (f.ends - t) / 1.5);   // acaba apagándose
        if (hollow(f, t)) g = 0;
        const int64_t at = i + int64_t(f.late * kRate);
        out->channels[0][size_t(at)] = float(g * (v + hats + 0.6 * wide));
        out->channels[1][size_t(at)] = float((f.against ? -1 : 1) * g * (v + hats - 0.6 * wide));
    }
    colour(out->channels[0], f), colour(out->channels[1], f);
    return out;
}

std::shared_ptr<AudioBuffer> singing(const Fault& f) {
    auto out = std::make_shared<AudioBuffer>();
    out->allocate(1, int64_t((f.late + f.ends + f.after) * kRate), kRate);
    Noise noise;
    Biquad ess, air;
    ess.design(BqType::HighPass, 5800, 0.9, 0, kRate);
    air.design(BqType::LowPass, 9000, 0.9, 0, kRate);
    static const double kNotes[8] = {220, 262, 247, 220, 330, 294, 262, 247};
    double phase = 0;
    for (int64_t i = 0; i < int64_t(f.ends * kRate); ++i) {
        const double t = double(i) / kRate, in = std::fmod(t, 0.75);
        const int note = int(t / 0.75) % 8;
        const double hz = kNotes[note] * std::pow(2, (note % 2 ? 1 : -1) * f.sour / 12) * (1 + 0.004 * std::sin(2 * kPi * 5.5 * t));
        phase += 2 * kPi * hz / kRate;
        const double open = std::clamp(std::min(in / 0.03, (0.55 - in) / 0.05), 0.0, 1.0);   // canta 0,55 s y calla 0,2
        double v = 0;
        for (int h = 1; h <= 30; ++h) {   // con formantes, como una «a»
            const double at = hz * h, shape = f.boxy ? 1 / (1 + std::pow((at - 400) / 120, 2)) + 0.02 : 1 / (1 + std::pow((at - 700) / 250, 2)) + 0.6 / (1 + std::pow((at - 1200) / 300, 2)) + 0.35 / (1 + std::pow((at - 2800) / 700, 2)) + 0.05;
            v += shape / std::sqrt(double(h)) * std::sin(phase * h);
        }
        const bool s = int(t / 0.75) % 2 == 0 && in > 0.56 && in < 0.65;
        double g = t >= kHook ? std::pow(10, f.hook / 20) : 1.0;
        if (!f.cut) g *= std::min(1.0, (f.ends - t) / 1.5);
        if (hollow(f, t)) g = 0;
        const double hush = double(air.tick(ess.tick(noise(), 0), 0));
        float x = float(g * (0.16 * open * v + (s ? 2 * f.ess * hush : 0.0)) + (hollow(f, t) ? 0.0 : f.hiss * double(noise())));
        if (f.broken) x = std::clamp(x, -0.12f, 0.12f) * 8.2f;
        out->channels[0][size_t(i + int64_t(f.late * kRate))] = x;
    }
    colour(out->channels[0], f);
    return out;
}

struct Tune {
    Project p;
    MediaPool pool;
    std::string voice, music;
    double late = 0;

    explicit Tune(const Fault& f = {}) : late(f.late) {
        p.bpm = 120;
        p.key = "Am";
        voice = add("Voz", TrackRole::LeadVocal, singing(f));
        music = add("Beat", TrackRole::Instrumental, beat(f));
        edit::addEffect(p.findTrack(voice)->inserts, f.boxy ? FxType::Compressor : FxType::Eq);   // ya está tratada
        if (f.broken) p.findTrack(voice)->volumeDb = -17;
    }
    std::string add(const char* name, TrackRole role, std::shared_ptr<AudioBuffer> audio) {
        const auto m = mediaFrom(std::move(audio), std::string(name) + ".wav");
        pool.add(m);
        const std::string id = edit::addTrack(p, name, role).id;
        edit::addClip(p, id, *m, 0);
        return id;
    }
    ear::Opinion hear() const {
        ear::Listener ears(p, pool);
        while (ears.step()) {}
        std::map<std::string, vocal::Report> takes;
        for (const std::string& id : ear::voices(p)) {
            TrackSlots slots;
            const Project raw = vocal::rawSoloProject(p, id);
            const auto g = buildRenderGraph(raw, pool, slots);
            takes[id] = vocal::analyze(*renderOffline(*g, 0, raw.contentEnd()));
        }
        return ear::judge(p, ears.finish(), takes, {{"Verso", late, late + kHook}, {"Estribillo", late + kHook, late + kLong}});
    }
    // Masterizada para publicarla, para que no falte nada.
    void master() {
        ear::Listener ears(p, pool);
        while (ears.step()) {}
        edit::addEffect(p.masterInserts, FxType::Limiter);
        p.masterInserts.back().params[fxp::LimGain] = float(-14 - ears.finish().level.integratedLufs);
        p.masterInserts.back().params[fxp::LimCeil] = -1;
        p.mastering.active = true;
        p.mastering.targetLufs = -14;
    }
};

std::string codes(const ear::Opinion& o) {
    std::string s;
    for (const ear::Finding& f : o.findings) s += (s.empty() ? "" : " ") + f.code;
    return s;
}
const ear::Finding* find(const ear::Opinion& o, const std::string& code) {
    for (const ear::Finding& f : o.findings)
        if (f.code == code) return &f;
    return nullptr;
}
bool only(const ear::Opinion& o, const std::string& code) {   // ese fallo y ninguno más
    const bool ok = o.findings.size() == 1 && o.findings[0].code == code;
    if (!ok) std::printf("  se esperaba «%s» y sale: %s\n", code.c_str(), codes(o).c_str());
    return ok;
}

}  // namespace

TEST(producer_escucha_una_cancion_sana) {
    Tune t;
    t.master();
    const ear::Opinion o = t.hear();
    if (!o.findings.empty()) std::printf("  sobra: %s\n", codes(o).c_str());
    CHECK(o.findings.empty());
    CHECK(o.clarity > 0.48 && o.clarity < 0.86);
    CHECK(o.parted && o.lift > 1.2 && o.lift < 2.8);
    CHECK(o.good.size() >= 5);
    CHECK(o.verdict.find("bien") != std::string::npos);
    // Lo que mide es lo mismo que mide la exportación.
    TrackSlots slots;
    const auto g = buildRenderGraph(t.p, t.pool, slots);
    const LevelReport whole = measureLevels(*renderOffline(*g, 0, t.p.contentEnd() + g->tailFrames));
    CHECK_NEAR(whole.integratedLufs, o.lufs, 0.05);
    CHECK_NEAR(whole.samplePeakDb, o.peakDb, 0.01);
}

TEST(producer_escucha_encuentra_lo_de_la_mezcla) {
    Tune t;
    t.master();
    const Project sane = t.p;
    const auto with = [&](const std::function<void(Project&)>& f) {
        t.p = sane;
        f(t.p);
        return t.hear();
    };
    const auto lower = [&](float db) { return [&, db](Project& p) { p.findTrack(t.voice)->volumeDb += db; }; };

    const ear::Opinion low = with(lower(-12));
    CHECK(find(low, "masked") && !find(low, "over"));
    if (const ear::Finding* f = find(low, "masked")) {   // y su arreglo la deja entenderse
        CHECK(f->steps.size() == 1 && f->steps[0].command == "track.nudge_volume" && f->steps[0].arg.find(t.voice) != std::string::npos);
        t.p.findTrack(t.voice)->volumeDb += float(std::atof(f->steps[0].arg.c_str()));
        const ear::Opinion after = t.hear();
        CHECK(!find(after, "masked") && after.clarity > 0.48);
        CHECK(ear::change(low, after).find("se entiende mejor") != std::string::npos);
    }
    // Si a la voz no le queda sitio para subir, baja lo demás.
    const ear::Opinion high = with([&](Project& p) { p.findTrack(t.voice)->volumeDb = 5, p.findTrack(t.music)->volumeDb = 17, p.masterVolumeDb -= 14; });
    if (const ear::Finding* f = find(high, "masked")) CHECK(f->steps[0].arg.find(t.music) != std::string::npos && f->steps[0].arg[0] == '-');
    else CHECK(false);

    CHECK(find(with(lower(16)), "voiceover"));
    const ear::Opinion over = with([](Project& p) { p.masterVolumeDb += 14; });
    CHECK(!over.findings.empty() && over.findings[0].code == "over" && over.findings[0].level == ear::Level::Bad);
    CHECK(only(with([](Project& p) { p.masterVolumeDb -= 9, p.masterInserts.clear(), p.mastering = {}; }), "loud"));
    CHECK(only(with([](Project& p) { p.masterVolumeDb -= 5; }), "stale"));   // la mezcla ha cambiado después de masterizarla
    CHECK(only(with([&](Project& p) { p.findTrack(t.music)->solo = true; }), "solo"));   // y se escucha entera igual
    const ear::Opinion silent = with([](Project& p) { for (Track& x : p.tracks) x.mute = true; });
    CHECK(only(silent, "silent") && silent.findings[0].steps.size() == 4);
    const auto tuned = [&](int key, int scale) { return [&, key, scale](Project& p) { auto& fx = p.findTrack(t.voice)->inserts; edit::addEffect(fx, FxType::Tune); fx.back().params[fxp::TuneKey] = float(key), fx.back().params[fxp::TuneScale] = float(scale), fx.back().params[fxp::TuneMix] = 0; }; };
    CHECK(only(with(tuned(1, 1)), "tune"));     // Do# mayor en una canción en La menor
    CHECK(with(tuned(0, 1)).findings.empty());  // Do mayor es su relativo: las mismas notas
    const ear::Opinion bare = with([&](Project& p) { p.findTrack(t.voice)->inserts.clear(); });
    CHECK(only(bare, "dry") && bare.findings[0].steps.back().command == "vocal.chain");
}

TEST(producer_escucha_encuentra_lo_grabado) {
    const auto hear = [](const Fault& f) {
        Tune t(f);
        t.master();
        return t.hear();
    };
    struct Case {
        const char* code;
        std::function<void(Fault&)> spoil;
    };
    const Case cases[] = {
        {"lift", [](Fault& f) { f.hook = -3; }},
        {"boomy", [](Fault& f) { f.boom = 0.5; }},
        {"dark", [](Fault& f) { f.dull = true; }},
        {"mono", [](Fault& f) { f.against = true; }},
        {"gap", [](Fault& f) { f.gap = true; }},
        {"head", [](Fault& f) { f.late = 2.5; }},
        {"abrupt", [](Fault& f) { f.cut = true, f.ends = kLong - 0.2; }},
        {"noise", [](Fault& f) { f.hiss = 0.03; }},
        {"clip", [](Fault& f) { f.broken = true; }},
        {"sibilance", [](Fault& f) { f.ess = 0.5; }},
        {"tail", [](Fault& f) { f.after = 6; }},
        {"thin", [](Fault& f) { f.thin = true; }},
        {"harsh", [](Fault& f) { f.sharp = true; }},
        {"mud", [](Fault& f) { f.boxy = true; }},
        {"pitch", [](Fault& f) { f.sour = 0.38; }},
    };
    for (const Case& c : cases) {
        Fault f;
        c.spoil(f);
        const ear::Opinion o = hear(f);
        const ear::Finding* const x = find(o, c.code);
        if (!x) std::printf("  no encuentra «%s»: %s\n", c.code, codes(o).c_str());
        CHECK(x != nullptr);
        if (o.findings.size() > 1) std::printf("  con «%s» salen: %s\n", c.code, codes(o).c_str());
        CHECK(o.findings.size() <= (std::string(c.code) == "harsh" ? 3 : 2));   // un fallo así puede traer otro detrás: con tantos agudos, también pinchan las eses
        if (x && std::string(c.code) == "gap") CHECK(x->where.size() == 1 && std::fabs(x->where[0].from - 4) < 0.3 && std::fabs(x->where[0].to - 8) < 0.3);
    }
}

TEST(producer_escucha_y_no_se_equivoca) {
    // Lo que una revisión encontró: avisos que no eran verdad, y arreglos que no arreglaban o que no se habían pedido.
    Fault weak;
    weak.hook = -3;
    Tune t(weak);
    t.master();
    ear::Listener ears(t.p, t.pool);
    while (ears.step()) {}
    const ear::Song song = ears.finish();
    // Varios estribillos: se suben todos, cada uno por su nombre.
    const ear::Opinion hooks = ear::judge(t.p, song, {}, {{"Verso", 0, 10}, {"Estribillo 1", 10, 15}, {"Estribillo 2", 15, 20}});
    const ear::Finding* lift = find(hooks, "lift");
    CHECK(lift && lift->steps[0].arg.find(" Estribillo 1|Estribillo 2") != std::string::npos && lift->fix.find("los estribillos") != std::string::npos);
    // Y si mejora pero sigue flojo, no se dice que levanta.
    ear::Opinion better = hooks;
    better.lift = hooks.lift + 1;
    CHECK(better.lift < -0.2 && ear::change(hooks, better).find("ya no suena tan flojo") != std::string::npos);

    // Afinar va en gustos: tiene su botón, pero «Arreglar todo» no lo hace. Y a quien habla no se le propone.
    Fault off;
    off.sour = 0.38;
    Tune sour(off);
    sour.p.key.clear();
    const ear::Opinion o = sour.hear();
    const ear::Finding* pitch = find(o, "pitch");
    CHECK(pitch && pitch->taste && pitch->steps.back().arg.rfind("tune key=", 0) == 0);   // la canción no tiene tonalidad: la de lo que canta
    for (const ProducerStep& s : ear::everything(sour.p, o)) CHECK(s.command != "fx.add");
    std::map<std::string, vocal::Report> takes;
    vocal::Report spoken;
    spoken.ok = true, spoken.meanDetuneCents = 28, spoken.sungRatio = 0.1;
    spoken.issues.push_back({vocal::Severity::Info, "pitch", "", "", {}});
    takes[sour.voice] = spoken;
    CHECK(!find(ear::judge(sour.p, song, takes, {}), "pitch"));
    takes[sour.voice].sungRatio = 0.8;
    CHECK(find(ear::judge(sour.p, song, takes, {}), "pitch"));

    // Lo que ya se ha reparado no se ofrece otra vez.
    vocal::Report cracked;
    cracked.ok = true, cracked.clipEvents = 9;
    cracked.issues.push_back({vocal::Severity::Problem, "clip", "", "", {}});
    takes[sour.voice] = cracked;
    const ear::Opinion raw = ear::judge(sour.p, song, takes, {});
    CHECK(find(raw, "clip") && !find(raw, "clip")->steps.empty());
    CHECK(std::none_of(raw.good.begin(), raw.good.end(), [](const std::string& g) { return g == "no se rompe"; }));   // y no a la vez que se rompe en nueve sitios
    ClipRestore done;
    done.sourceMediaId = "x", done.declip = true;
    sour.p.findTrack(sour.voice)->clips[0].restore = done;
    const ear::Opinion again = ear::judge(sour.p, song, takes, {});
    CHECK(find(again, "clip") && find(again, "clip")->steps.empty());

    // Una voz en una pista cualquiera, si su nombre lo dice; y con su cadena en el bus, no está sin tratar.
    Tune plain;
    plain.p.findTrack(plain.voice)->role = TrackRole::Other;
    plain.p.findTrack(plain.voice)->name = "Mi voz";
    CHECK(ear::voices(plain.p).size() == 1 && ear::roleOf(*plain.p.findTrack(plain.voice)) == TrackRole::LeadVocal);
    plain.p.findTrack(plain.voice)->inserts.clear();
    CHECK(find(plain.hear(), "dry"));
    const std::string bus = edit::addBus(plain.p, "Voces");
    edit::addEffect(plain.p.findBus(bus)->inserts, FxType::Compressor);
    plain.p.findTrack(plain.voice)->outputBus = bus;
    CHECK(!find(plain.hear(), "dry"));

    // Un sonido por un solo lado no son «los dos lados en contra».
    Tune side;
    const auto left = std::make_shared<AudioBuffer>(*beat({}));
    std::fill(left->channels[1].begin(), left->channels[1].end(), 0.0f);
    side.p.findTrack(side.music)->clips.clear();
    side.p.findTrack(side.voice)->mute = true;
    side.add("Guitarra", TrackRole::Other, left);
    CHECK(!find(side.hear(), "mono"));

    // El máster apagado no es un máster viejo.
    Tune bypass;
    bypass.master();
    bypass.p.mastering.fxIds = {bypass.p.masterInserts.back().id};
    bypass.p.mastering.lufsAfter = -14;
    bypass.p.masterInserts.back().enabled = false;
    const ear::Opinion quiet = bypass.hear();
    CHECK(find(quiet, "stale") && find(quiet, "stale")->title.find("apagado") != std::string::npos && find(quiet, "stale")->steps.empty());
}

TEST(producer_escucha_distingue_el_ruido_de_la_voz) {
    // Quien canta sin parar no deja huecos: lo más flojo es su propia voz. Con pausas y soplido, el ruido sí se oye.
    const auto take = [](double pauses, double hiss) {   // cuánto calla de cada dos segundos
        AudioBuffer a;
        a.allocate(1, 8 * kRate, kRate);
        Noise noise;
        double phase = 0;
        for (int64_t i = 0; i < a.frames; ++i) {
            const double t = double(i) / kRate, in = std::fmod(t, 2.0);
            phase += 2 * kPi * (200 + 30 * std::sin(t)) / kRate;
            const double level = in > 2.0 - pauses ? 0 : std::pow(10, (-7 + 7 * std::sin(t * 9)) / 20);   // sube y baja 14 dB
            double v = 0;
            for (int h = 1; h < 12; ++h) v += std::sin(phase * h) / h;
            a.channels[0][size_t(i)] = float(0.15 * level * v + hiss * double(noise()));
        }
        const vocal::Report r = vocal::analyze(a);
        return std::any_of(r.issues.begin(), r.issues.end(), [](const vocal::Issue& i) { return i.code == "noise"; });
    };
    CHECK(!take(0, 0));
    CHECK(!take(0, 0.0001));
    CHECK(take(0.6, 0.02));
    CHECK(!take(0.6, 0.0001));
    CHECK(take(0.15, 0.02));      // apenas calla: se oye en esos huecos
    CHECK(!take(0.15, 0.0001));   // y si ahí no suena nada, está limpia
    // Un coro de tres notas no da tono, y calla del todo entre frases: tampoco es ruido.
    AudioBuffer choir;
    choir.allocate(1, 12 * kRate, kRate);
    for (int64_t i = 0; i < choir.frames; ++i) {
        const double t = double(i) / kRate, in = std::fmod(t, 3.0);
        if (in < 1.5)
            for (const double hz : {233.1, 293.7, 349.2}) choir.channels[0][size_t(i)] += float(0.12 * std::exp(-in * 0.6) * std::sin(2 * kPi * hz * t));
    }
    const vocal::Report r = vocal::analyze(choir);
    CHECK(std::none_of(r.issues.begin(), r.issues.end(), [](const vocal::Issue& i) { return i.code == "noise"; }));
}

TEST(producer_escucha_el_bajo_en_un_movil) {
    // Un 808 limpio son solo graves: en un móvil no está. Con saturación sí. Y si nadie pregunta por el móvil, no se dice.
    const auto low = [](bool dirty) {
        auto a = std::make_shared<AudioBuffer>();
        a->allocate(1, int64_t(kLong * kRate), kRate);
        for (int64_t i = 0; i < a->frames; ++i) {
            const double t = double(i) / kRate, in = std::fmod(t, 1.0), v = std::sin(2 * kPi * (int(t / 2) % 2 ? 49.0 : 41.2) * in) * std::exp(-in * 2);
            a->channels[0][size_t(i)] = float((dirty ? 0.6 * std::tanh(5 * v) : 0.6 * v) * std::min(1.0, (kLong - t) / 1.5));
        }
        return a;
    };
    for (const bool dirty : {false, true}) {
        Tune t;
        const std::string id = t.add("808", TrackRole::Bass, low(dirty));
        const ear::Opinion all = t.hear(), phone = ear::about(all, "movil");
        std::printf("  [info] 808 %s: %+.1f dB en un móvil\n", dirty ? "saturado" : "limpio", all.bassOnPhone);
        CHECK(!find(all, "phone") && (find(phone, "phone") != nullptr) == !dirty);
        CHECK((phone.verdict.find("también el bajo") != std::string::npos) == dirty);
        if (dirty || phone.findings.empty()) continue;
        CHECK(only(phone, "phone") && phone.findings[0].steps.size() == 2 && phone.findings[0].steps[0].arg == id && phone.findings[0].steps[1].command == "fx.add");
        const auto rumble = [&] {   // lo fuerte que suena el bajo en unos altavoces buenos
            Project q = t.p;
            for (Track& x : q.tracks) x.mute = x.id != id;
            TrackSlots slots;
            const auto g = buildRenderGraph(q, t.pool, slots);
            const auto a = renderOffline(*g, 0, q.contentEnd());
            double sum = 0;
            for (const float v : a->channels[0]) sum += double(v) * double(v);
            return 10 * std::log10(sum);
        };
        const double before = rumble();
        // «fx.add saturation drive=24 mix=45 output=-12»
        std::istringstream words(phone.findings[0].steps[1].arg);
        std::string word;
        words >> word;
        edit::addEffect(t.p.findTrack(id)->inserts, FxType::Saturation);
        while (words >> word) CHECK(moves::setFx(t.p, id, "saturation", word.substr(0, word.find('=')), float(std::atof(word.c_str() + word.find('=') + 1))).ok);
        const ear::Opinion after = t.hear();
        std::printf("  [info] con %s: %+.1f dB en un móvil, y %+.1f dB en total\n", phone.findings[0].steps[1].arg.c_str(), after.bassOnPhone, rumble() - before);
        CHECK(ear::about(after, "movil").findings.empty() && ear::change(phone, after).find("el bajo ya se oye en un móvil") != std::string::npos);
        CHECK(std::fabs(rumble() - before) < 2);   // sin que suba
        // Y si aun así va bajo, no se le pone otra encima: se sube.
        t.p.findTrack(id)->volumeDb = -12;
        const ear::Opinion low = ear::about(t.hear(), "movil");
        CHECK(only(low, "phone") && low.findings[0].steps.size() == 1 && low.findings[0].steps[0].command == "track.nudge_volume");
    }
}

TEST(producer_escucha_contesta_lo_que_se_pregunta) {
    Tune t;
    t.p.findTrack(t.voice)->volumeDb -= 12;
    t.p.masterVolumeDb += 14;
    const ear::Opinion all = t.hear();
    CHECK(find(all, "over") && find(all, "masked"));
    const ear::Opinion voice = ear::about(all, "voz");
    CHECK(find(voice, "masked") && !find(voice, "over") && voice.verdict.find("voz") != std::string::npos);
    CHECK(only(ear::about(all, "recortes"), "over"));
    CHECK(ear::about(all, "movil").findings.empty() && ear::about(all, "movil").verdict.find("móvil") != std::string::npos);
    CHECK(ear::about(all, "volumen").verdict.find("LUFS") != std::string::npos);
    CHECK(codes(ear::about(all, "todo")) == codes(all));

    // Todo de una vez: el mastering al final, y entonces no hace falta bajar el volumen general.
    const std::vector<ProducerStep> steps = ear::everything(t.p, all);
    CHECK(steps.size() == 2 && steps[0].command == "track.nudge_volume" && steps[1].command == "master.auto");
    ear::Opinion after = all;
    after.lufs = -14, after.peakDb = -1, after.clarity = 0.6;
    const std::string said = ear::change(all, after);
    CHECK(said.find("se entiende mejor") != std::string::npos && said.find("ya no se pasa del tope") != std::string::npos && said.find("volumen de Spotify") != std::string::npos);
}
