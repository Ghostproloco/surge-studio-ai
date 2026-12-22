// Los encargos al trabajador del navegador: van y vuelven en texto, y el resultado tiene que ser el mismo que hacerlo aqui.
#include <cmath>

#include "services/jobs/remote_voice.h"
#include "services/jobs/remote_work.h"
#include "services/projects/project_io.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;

namespace {

// Un proyecto sin lo que cambia cada vez: los identificadores y las fechas.
std::string shape(const Project& p) {
    std::string s = serializeProject(p, MediaPool(), fs::path()), out;
    for (size_t i = 0; i < s.size(); ++i) {
        size_t n = 0;
        while (i + n < s.size() && (std::isxdigit(static_cast<unsigned char>(s[i + n])) || s[i + n] == '-')) ++n;
        if (n >= 16) i += n - 1, out += '#';
        else out += s[i];
    }
    return out;
}

// Una voz de mentira: notas con vibrato y, entre ellas, un soplo flojo como una respiración.
std::shared_ptr<AudioBuffer> singing(int channels, double seconds) {
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(channels, int64_t(seconds * 48000), 48000);
    uint32_t r = 7;
    double phase = 0, air = 0;
    for (int64_t i = 0; i < b->frames; ++i) {
        const int64_t in = i % 48000, note = i / 48000;
        const double hz = 220.0 * std::pow(2.0, double((note * 5) % 12) / 12.0) * (1 + 0.004 * std::sin(0.0007 * double(i)));
        phase += 2 * 3.14159265358979 * hz / 48000;
        double v = 0;
        if (in < 33600) {
            for (int k = 1; k < 9; ++k) v += std::sin(phase * k) / k;
            v *= 0.12 * std::min({1.0, double(in) / 900.0, double(33600 - in) / 900.0});
        } else if (in > 36000 && in < 46000) {
            r = r * 1664525u + 1013904223u;
            air += 0.12 * (double(r >> 8) / 8388608.0 - 1.0 - air);  // un soplo, no una ese
            v = 0.05 * air * std::min(1.0, std::min(double(in - 36000), double(46000 - in)) / 1500.0);
        }
        r = r * 1664525u + 1013904223u;
        v += 0.0003 * (double(r >> 8) / 8388608.0 - 1.0);
        for (auto& c : b->channels) c[size_t(i)] = float(v);
    }
    return b;
}

}  // namespace

TEST(encargo_de_estirar_afinar_y_limpiar_sale_igual_que_aqui) {
    const auto voice = singing(2, 6);
    const auto quiet = [](float) { return true; };
    Clip c;
    c.id = "clip", c.length = voice->frames;
    c.stretch.sourceMediaId = "a", c.stretch.sourceFrames = voice->frames, c.stretch.ratio = 1.1837, c.stretch.semitones = -2.5, c.stretch.mode = 1;
    c.restore.sourceMediaId = "a", c.restore.noise = c.restore.clicks = c.restore.declip = true, c.restore.noiseDb = 9.5f, c.restore.humHz = 50;
    c.tune.sourceMediaId = "a", c.tune.length = voice->frames, c.tune.amount = 0.83f, c.tune.flatten = 0.21f, c.tune.transitionMs = 23.7f;
    AudioBuffer mono;
    mono.sampleRate = 48000, mono.frames = voice->frames, mono.channels = {voice->channels[0]};
    const tune::Analysis notes = remote::hearNotes(mono, quiet);
    c.tune.notes = tune::toTuneNotes(notes.notes);
    for (TuneNote& n : c.tune.notes) n.target = std::round(n.center) + 0.37f;
    CHECK(c.tune.notes.size() >= 4);
    for (const auto op : {remote::Recipe::Stretch, remote::Recipe::Tune, remote::Recipe::Restore}) {
        const remote::Recipe r{op, c, nullptr};
        const remote::Derived here = remote::makeDerived(r, *voice, quiet);
        remote::Derived there;
        CHECK(remote::derivedAnswer(remote::run("derived", {remote::derivedOrder(r), voice}, nullptr), there));
        CHECK(here.audio && there.audio && there.audio->sampleRate == here.audio->sampleRate && there.audio->channels == here.audio->channels);
        CHECK(there.report.clicks == here.report.clicks && there.report.clipRuns == here.report.clipRuns && there.report.clipSamples == here.report.clipSamples);
    }
}

TEST(encargo_de_escuchar_una_voz_sale_igual_que_aqui) {
    const auto voice = singing(1, 8);
    const auto quiet = [](float) { return true; };
    // Las notas.
    const tune::Analysis a = remote::hearNotes(*voice, quiet);
    tune::Analysis b;
    CHECK(remote::notesAnswer(remote::run("notes", {"{}", voice}, nullptr), b));
    CHECK(b.track.hop == a.track.hop && b.track.sampleRate == a.track.sampleRate && b.track.midi == a.track.midi && b.track.clarity == a.track.clarity && b.track.rms == a.track.rms);
    CHECK(a.notes.size() >= 6 && b.notes.size() == a.notes.size() && b.key.ok == a.key.ok && b.key.key == a.key.key && b.key.score == a.key.score);
    for (size_t i = 0; i < std::min(a.notes.size(), b.notes.size()); ++i) CHECK(a.notes[i].first == b.notes[i].first && a.notes[i].last == b.notes[i].last && a.notes[i].center == b.notes[i].center);
    // Dónde respira, en dos trozos seguidos.
    const std::vector<int64_t> lengths = {48000 * 3, 48000 * 5};
    const remote::Breaths x = remote::hearBreaths(*voice, lengths, nullptr, nullptr);
    remote::Breaths y;
    CHECK(remote::breathsAnswer(remote::run("breaths", {remote::breathsOrder(lengths), voice}, nullptr), y));
    CHECK(x.size() == 2 && y.size() == 2 && !x[0].empty() && !x[1].empty());
    for (size_t k = 0; k < std::min(x.size(), y.size()); ++k) {
        CHECK(x[k].size() == y[k].size());
        for (size_t i = 0; i < std::min(x[k].size(), y[k].size()); ++i) CHECK(x[k][i].start == y[k][i].start && x[k][i].end == y[k][i].end);
    }
    // El análisis con su cadena, y la cadena sola a partir de un análisis ya hecho.
    remote::VoiceAsk q;
    q.plan = true, q.options.style = vocal::Style::Rap, q.bpm = 93;
    const remote::VoiceHeard h = remote::hearVoice(*voice, q, nullptr, nullptr);
    remote::VoiceHeard g;
    CHECK(remote::voiceAnswer(remote::run("voice", {remote::voiceOrder(q), voice}, nullptr), g));
    CHECK(h.report.ok && h.planned && g.planned && g.report.lufs == h.report.lufs && g.report.snrDb == h.report.snrDb && g.report.bandDb[2] == h.report.bandDb[2] && g.report.keyText == h.report.keyText);
    CHECK(vocal::describe(g.report) == vocal::describe(h.report) && g.report.voicedBlocks == h.report.voicedBlocks && g.report.breathAll.size() == h.report.breathAll.size());
    CHECK(g.plan.ok && g.plan.notes == h.plan.notes && g.plan.lufsAfter == h.plan.lufsAfter && g.plan.dynamicsAfter == h.plan.dynamicsAfter && g.plan.chain.size() == h.plan.chain.size());
    for (size_t i = 0; i < std::min(g.plan.chain.size(), h.plan.chain.size()); ++i) CHECK(g.plan.chain[i].type == h.plan.chain[i].type && g.plan.chain[i].params == h.plan.chain[i].params);
    q.known = std::make_shared<vocal::Report>(h.report);
    remote::VoiceHeard only;
    CHECK(remote::voiceAnswer(remote::run("voice", {remote::voiceOrder(q), voice}, nullptr), only));
    CHECK(only.planned && only.plan.notes == h.plan.notes && only.plan.lufsAfter == h.plan.lufsAfter);
    // Dobles y armonías.
    const std::vector<vocal::PartKind> kinds = {vocal::PartKind::DoubleLeft, vocal::PartKind::ThirdUp};
    vocal::PartOptions o;
    const vocal::PartsResult m = vocal::makeParts(*voice, kinds, o);
    vocal::PartsResult n;
    CHECK(remote::partsAnswer(remote::run("parts", {remote::partsOrder(kinds, o), voice}, nullptr), n));
    CHECK(m.ok && n.ok && n.keyText == m.keyText && n.parts.size() == 2);
    for (size_t i = 0; i < std::min(m.parts.size(), n.parts.size()); ++i)
        CHECK(n.parts[i].kind == m.parts[i].kind && n.parts[i].role == m.parts[i].role && n.parts[i].note == m.parts[i].note && n.parts[i].pan == m.parts[i].pan && n.parts[i].audio && n.parts[i].audio->channels == m.parts[i].audio->channels);
}

TEST(encargo_de_instrumental_sale_igual_que_aqui) {
    const beat::BeatRequest r = beat::parseRequest("bucle de 4 compases de trap oscuro con campanas", nullptr, 7).request;
    beat::BuildOptions o;
    o.sampleRate = 44100, o.listen = true, o.threads = 1;
    std::atomic<double> p{0};
    const remote::Beat here = remote::makeBeat(r, o, 48000, 40, nullptr, nullptr);
    const remote::Pack back = remote::run("beat", remote::beatOrder(r, o, 48000, 40), &p);
    remote::Beat there;
    CHECK(remote::beatAnswer(back, r, there));
    CHECK(here.build.ok && there.build.ok && p.load() == 1.0);
    CHECK(there.build.plan.title == here.build.plan.title && there.build.notes == here.build.notes);
    CHECK(std::fabs(there.build.lufs - here.build.lufs) < 1e-9 && std::fabs(there.build.truePeakDb - here.build.truePeakDb) < 1e-9);
    CHECK(shape(there.build.project) == shape(here.build.project));
    CHECK(there.wave == here.wave && there.wave.size() == 40);
    CHECK(there.heard && there.heard->sampleRate == 48000 && there.heard->channels == here.heard->channels);
    CHECK(!there.build.audio && !here.build.audio);
    // Un cambio pequeño: solo se miden las partes que cambian, y no se vuelve a oír.
    o.listen = false, o.only = {beat::Part::Lead};
    CHECK(remote::beatAnswer(remote::run("beat", remote::beatOrder(r, o, 48000, 0), nullptr), r, there));
    CHECK(there.build.ok && !there.heard && shape(there.build.project) == shape(beat::build(r, o).project));
}

TEST(encargo_de_master_sale_igual_que_aqui) {
    auto mix = std::make_shared<AudioBuffer>();
    mix->allocate(2, 48000 * 6, 48000);
    for (int64_t i = 0; i < mix->frames; ++i)
        for (size_t c = 0; c < 2; ++c) mix->channels[c][size_t(i)] = float(0.2 * std::sin(0.03 * double(i)) + 0.1 * std::sin(0.4 * double(i) + double(c)) * (i % 24000 < 3000));
    MasterSettings s;
    s.targetLufs = -12, s.ceilingDb = -1.5, s.glue = false;
    const MasterPlan here = planMaster(*mix, s, 97);
    remote::Pack order{remote::masterOrder(s, 97), mix};
    MasterPlan there;
    CHECK(remote::masterAnswer(remote::run("master", order, nullptr), there));
    CHECK(here.ok && there.ok && there.notes == here.notes && there.lufsAfter == here.lufsAfter && there.truePeakAfter == here.truePeakAfter && there.maxGrDb == here.maxGrDb);
    CHECK(there.before.lufs == here.before.lufs && there.before.bandDb[3] == here.before.bandDb[3]);
    CHECK(there.chain.size() == here.chain.size());
    for (size_t i = 0; i < std::min(there.chain.size(), here.chain.size()); ++i) CHECK(there.chain[i].type == here.chain[i].type && there.chain[i].params == here.chain[i].params);
}

TEST(encargo_de_tempo_sale_igual_que_aqui) {
    AudioBuffer a;
    a.allocate(1, 48000 * 12, 48000);
    for (int64_t i = 0; i < a.frames; ++i) a.channels[0][size_t(i)] = float(std::exp(-double(i % 24000) / 900.0) * std::sin(0.05 * double(i % 24000)));  // un golpe cada medio segundo: 120
    const remote::Heard here = remote::listen(a, true, nullptr, nullptr);
    remote::Heard there;
    CHECK(remote::tempoAnswer(remote::run("tempo", {remote::tempoOrder(true), std::make_shared<AudioBuffer>(a)}, nullptr), there));
    CHECK(here.tempo.ok && std::fabs(here.tempo.bpm - 120) < 0.5);
    CHECK(there.tempo.bpm == here.tempo.bpm && there.tempo.firstDownbeat == here.tempo.firstDownbeat && there.tempo.alternatives == here.tempo.alternatives);
    CHECK(there.key.ok == here.key.ok && there.key.key == here.key.key && there.key.confidence == here.key.confidence);
}

TEST(encargo_que_no_se_entiende_se_dice) {
    bool threw = false;
    try { remote::run("otra cosa", {"{}", nullptr}, nullptr); } catch (const std::exception&) { threw = true; }
    remote::Beat b;
    MasterPlan m;
    remote::Heard h;
    CHECK(threw && !remote::beatAnswer({"basura", nullptr}, {}, b) && !remote::masterAnswer({"{}", nullptr}, m) && !remote::tempoAnswer({"", nullptr}, h));
}
