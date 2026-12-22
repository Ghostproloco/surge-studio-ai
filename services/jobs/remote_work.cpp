#include "services/jobs/remote_work.h"

#include <stdexcept>

#include "engine/audio/media_decoder.h"
#include "json.hpp"
#include "services/jobs/job_manager.h"
#include "services/jobs/remote_voice.h"
#include "services/projects/project_io.h"

namespace surge::remote {

using nlohmann::json;
using beat::BeatBuild;
using beat::BeatRequest;
using beat::BuildOptions;

namespace {

std::string out(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }

// Los efectos viajan dentro de un proyecto vacio: es el formato que ya se sabe guardar y leer.
std::string projectText(const Project& p) { return serializeProject(p, MediaPool(), fs::path()); }
bool readProject(const std::string& text, Project& p) {
    std::vector<MediaRef> media;
    std::string error;
    return deserializeProject(text, fs::path(), p, media, error);
}

json analysisOut(const MasterAnalysis& a) {
    return {{"silent", a.silent}, {"lufs", a.lufs}, {"tp", a.truePeakDb}, {"sp", a.samplePeakDb}, {"loud", a.loudBlockDb}, {"bands", std::vector<double>(a.bandDb, a.bandDb + kMasterBands)}, {"slope", a.slope}};
}
void analysisIn(const json& j, MasterAnalysis& a) {
    a.silent = j.at("silent"), a.lufs = j.at("lufs"), a.truePeakDb = j.at("tp"), a.samplePeakDb = j.at("sp"), a.loudBlockDb = j.at("loud"), a.slope = j.at("slope");
    for (int i = 0; i < kMasterBands; ++i) a.bandDb[i] = j.at("bands").at(size_t(i));
}

Pack runBeat(const Pack& order, std::atomic<double>* progress) {
    const json j = json::parse(order.text);
    BeatRequest r;
    if (!beat::requestFromText(j.at("recipe"), r)) throw std::runtime_error("La receta de la instrumental no se entiende");
    BuildOptions o;
    o.sampleRate = j.at("rate"), o.balance = j.at("balance"), o.master = j.at("master"), o.targetLufs = j.at("lufs"), o.ceilingDb = j.at("ceiling"), o.listen = j.at("listen");
    for (const json& x : j.at("only")) o.only.push_back(beat::Part(x.get<int>()));
    const Beat b = makeBeat(r, o, j.at("listenRate"), j.at("columns"), nullptr, progress);
    return {out({{"ok", b.build.ok}, {"error", b.build.error}, {"notes", b.build.notes}, {"lufs", b.build.lufs}, {"tp", b.build.truePeakDb}, {"wave", b.wave}, {"project", projectText(b.build.project)}}), b.heard};
}

Pack runMaster(const Pack& order, std::atomic<double>* progress) {
    if (!order.audio) throw std::runtime_error("Falta la mezcla");
    const json j = json::parse(order.text);
    MasterSettings s;
    s.targetLufs = j.at("lufs"), s.ceilingDb = j.at("ceiling"), s.tonal = j.at("tonal"), s.glue = j.at("glue");
    const MasterPlan p = planMaster(*order.audio, s, j.at("bpm"), nullptr, progress);
    Project chain;
    chain.masterInserts = p.chain;
    return {out({{"ok", p.ok}, {"error", p.error}, {"notes", p.notes}, {"before", analysisOut(p.before)}, {"lufs", p.lufsAfter}, {"tp", p.truePeakAfter}, {"sp", p.samplePeakAfter}, {"gain", p.gainDb},
                 {"gr", p.maxGrDb}, {"low", p.lowShelfDb}, {"high", p.highShelfDb}, {"thr", p.compThresholdDb}, {"chain", projectText(chain)}}), nullptr};
}

Pack runTempo(const Pack& order, std::atomic<double>* progress) {
    if (!order.audio) throw std::runtime_error("Falta el audio");
    const Heard h = listen(*order.audio, json::parse(order.text).at("key"), nullptr, progress);
    const auto& t = h.tempo;
    const auto& k = h.key;
    return {out({{"ok", t.ok}, {"bpm", t.bpm}, {"raw", t.bpmRaw}, {"beat", t.firstDownbeat}, {"sure", t.confidence}, {"others", t.alternatives},
                 {"key", {{"ok", k.ok}, {"key", k.key}, {"minor", k.minor}, {"sure", k.confidence}, {"key2", k.secondKey}, {"minor2", k.secondMinor}, {"cents", k.tuningCents}}}}), nullptr};
}

}  // namespace

Pack run(const std::string& kind, const Pack& order, std::atomic<double>* progress) {
    if (kind == "beat") return runBeat(order, progress);
    if (kind == "master") return runMaster(order, progress);
    if (kind == "tempo") return runTempo(order, progress);
    if (Pack answer; runVoice(kind, order, progress, answer)) return answer;
    throw std::runtime_error("Encargo desconocido: " + kind);
}

Beat makeBeat(const BeatRequest& r, const BuildOptions& o, int listenRate, int columns, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    Beat b;
    b.build = beat::build(r, o, cancel, progress);
    if (!b.build.audio) return b;
    b.wave = beat::wavePeaks(*b.build.audio, columns);
    b.heard = atRate(b.build.audio, listenRate);
    b.build.audio.reset();
    return b;
}

Pack beatOrder(const BeatRequest& r, const BuildOptions& o, int listenRate, int columns) {
    json only = json::array();
    for (beat::Part x : o.only) only.push_back(int(x));
    return {out({{"recipe", beat::requestToText(r)}, {"rate", o.sampleRate}, {"balance", o.balance}, {"master", o.master}, {"lufs", o.targetLufs}, {"ceiling", o.ceilingDb}, {"listen", o.listen}, {"only", only},
                 {"listenRate", listenRate}, {"columns", columns}}), nullptr};
}

bool beatAnswer(const Pack& answer, const BeatRequest& r, Beat& b) {
    const json j = json::parse(answer.text, nullptr, false);
    try {
        b.build.ok = j.at("ok"), b.build.error = j.at("error"), b.build.lufs = j.at("lufs"), b.build.truePeakDb = j.at("tp");
        b.build.notes = j.at("notes").get<std::vector<std::string>>();
        b.wave = j.at("wave").get<std::vector<float>>();
        b.build.plan = beat::compose(r);  // sale igual que alli, y asi no viaja
        b.heard = answer.audio;
        return !b.build.ok || readProject(j.at("project"), b.build.project);
    } catch (const std::exception&) { return false; }
}

std::string masterOrder(const MasterSettings& s, double bpm) { return out({{"lufs", s.targetLufs}, {"ceiling", s.ceilingDb}, {"tonal", s.tonal}, {"glue", s.glue}, {"bpm", bpm}}); }

bool masterAnswer(const Pack& answer, MasterPlan& p) {
    const json j = json::parse(answer.text, nullptr, false);
    try {
        p.ok = j.at("ok"), p.error = j.at("error"), p.notes = j.at("notes").get<std::vector<std::string>>();
        analysisIn(j.at("before"), p.before);
        p.lufsAfter = j.at("lufs"), p.truePeakAfter = j.at("tp"), p.samplePeakAfter = j.at("sp"), p.gainDb = j.at("gain"), p.maxGrDb = j.at("gr");
        p.lowShelfDb = j.at("low"), p.highShelfDb = j.at("high"), p.compThresholdDb = j.at("thr");
        Project chain;
        if (!readProject(j.at("chain"), chain)) return false;
        p.chain = chain.masterInserts;
        return true;
    } catch (const std::exception&) { return false; }
}

Heard listen(const AudioBuffer& mono, bool wantKey, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    const auto part = [&](double from, double size) {
        return [=](float p) {
            if (progress) progress->store(from + size * p);
            pulse();
            return !(cancel && cancel->load());
        };
    };
    Heard h;
    if (mono.channels.empty()) return h;
    const float* const x = mono.channels[0].data();
    h.tempo = analysis::detectTempo(x, mono.frames, mono.sampleRate, part(0, 0.6));
    if (wantKey) h.key = analysis::detectMixKey(x, mono.frames, mono.sampleRate, h.tempo.ok ? &h.tempo : nullptr, part(0.6, 0.4));
    return h;
}

std::string tempoOrder(bool wantKey) { return out({{"key", wantKey}}); }

bool tempoAnswer(const Pack& answer, Heard& h) {
    const json j = json::parse(answer.text, nullptr, false);
    try {
        h.tempo.ok = j.at("ok"), h.tempo.bpm = j.at("bpm"), h.tempo.bpmRaw = j.at("raw"), h.tempo.firstDownbeat = j.at("beat"), h.tempo.confidence = j.at("sure");
        h.tempo.alternatives = j.at("others").get<std::vector<double>>();
        const json& k = j.at("key");
        h.key.ok = k.at("ok"), h.key.key = k.at("key"), h.key.minor = k.at("minor"), h.key.confidence = k.at("sure"), h.key.secondKey = k.at("key2"), h.key.secondMinor = k.at("minor2"), h.key.tuningCents = k.at("cents");
        return true;
    } catch (const std::exception&) { return false; }
}

}  // namespace surge::remote
