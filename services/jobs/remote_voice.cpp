#include "services/jobs/remote_voice.h"

#include <algorithm>
#include <stdexcept>

#include "json.hpp"
#include "services/jobs/job_manager.h"
#include "services/projects/project_io.h"
#include "services/stretch/clip_render.h"

namespace surge {
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(TuneNote, first, last, center, target)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ClipTune, sourceMediaId, tunedMediaId, sourceOffset, length, active, key, scale, amount, flatten, transitionMs, notes)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ClipStretch, sourceMediaId, stretchedMediaId, sourceFrames, ratio, semitones, mode, reverse)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ClipRestore, sourceMediaId, restoredMediaId, active, noise, noiseDb, noiseSensitivity, profileStart, profileLength, clicks, clickSensitivity, humHz, humHarmonics, declip)
}  // namespace surge
namespace surge::vocal {
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(TimeRange, start, end)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Issue, severity, code, text, suggestion, where)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Report, ok, error, seconds, sampleRate, samplePeakDb, truePeakDb, lufs, activeDb, activePeakDb, floorDb, snrDb, dynamicsDb, dcOffset, clipEvents, voiceRatio, voicedRatio, pitchOk,
                                   lowMidi, highMidi, medianMidi, keyOk, key, scale, keyText, meanDetuneCents, sungRatio, sibilantEvents, sibilantsPerMin, sibilanceDb, sibFreqHz, sibPeakP75Db, voicedHfP90Db, breaths, plosives, bandDb,
                                   issues, blockFrames, voicedBlocks, sibBlocks, breathRanges, plosiveTimes, clipTimes, sibilantRanges, breathAll)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ChainOptions, style, autotune, gate)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(PartOptions, key, scale, keyKnown)
}  // namespace surge::vocal
namespace surge::pitch {
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Note, first, last, center, target)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(KeyGuess, key, scale, score, ok)
}  // namespace surge::pitch
namespace surge::restore {
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Report, clicks, clipRuns, clipSamples)
}  // namespace surge::restore
namespace surge::smartedit {
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Range, start, end)
}  // namespace surge::smartedit

namespace surge::remote {

using nlohmann::json;

namespace {

std::string out(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }

// Los efectos viajan dentro de un proyecto vacio: es el formato que ya se sabe guardar y leer.
std::string projectText(const Project& p) { return serializeProject(p, MediaPool(), fs::path()); }
Project projectFrom(const std::string& text) {
    Project p;
    std::vector<MediaRef> media;
    std::string error;
    if (!deserializeProject(text, fs::path(), p, media, error)) throw std::runtime_error(error);
    return p;
}

std::function<bool(float)> tell(std::atomic<double>* progress) {
    return [progress](float f) {
        if (progress) progress->store(f);
        pulse();
        return true;
    };
}

const AudioBuffer& audioOf(const Pack& order) {
    if (!order.audio || order.audio->channels.empty()) throw std::runtime_error("Falta el audio");
    return *order.audio;
}

template <class T> bool read(const Pack& answer, const T& take) {
    try {
        take(json::parse(answer.text));
        return true;
    } catch (const std::exception&) { return false; }
}

}  // namespace

bool runVoice(const std::string& kind, const Pack& order, std::atomic<double>* progress, Pack& answer) {
    if (kind == "derived") {
        const json j = json::parse(order.text);
        Recipe r;
        r.op = Recipe::Op(j.at("op").get<int>());
        if (r.op == Recipe::Stretch) r.clip.stretch = j.at("how").get<ClipStretch>();
        else if (r.op == Recipe::Tune) r.clip.tune = j.at("how").get<ClipTune>();
        else r.clip.restore = j.at("how").get<ClipRestore>();
        const Derived d = makeDerived(r, audioOf(order), tell(progress));
        answer = {out(json(d.report)), d.audio};
    } else if (kind == "notes") {
        tune::Analysis a = hearNotes(audioOf(order), tell(progress));
        // Las curvas van como si fueran audio: son miles de numeros.
        auto curves = std::make_shared<AudioBuffer>();
        curves->sampleRate = a.track.sampleRate;
        curves->frames = int64_t(a.track.size());
        answer.text = out({{"hop", a.track.hop}, {"notes", a.notes}, {"key", a.key}});
        curves->channels = {std::move(a.track.midi), std::move(a.track.clarity), std::move(a.track.rms)};
        answer.audio = curves;
    } else if (kind == "breaths") {
        answer.text = out(json(hearBreaths(audioOf(order), json::parse(order.text).get<std::vector<int64_t>>(), nullptr, progress)));
    } else if (kind == "voice") {
        const json j = json::parse(order.text);
        VoiceAsk q;
        q.plan = j.at("plan"), q.options = j.at("options"), q.bpm = j.at("bpm");
        if (j.contains("known")) q.known = std::make_shared<vocal::Report>(j.at("known").get<vocal::Report>());
        const VoiceHeard h = hearVoice(audioOf(order), q, nullptr, progress);
        Project chain;
        chain.masterInserts = h.plan.chain;
        json r = {{"planned", h.planned}, {"ok", h.plan.ok}, {"error", h.plan.error}, {"notes", h.plan.notes}, {"simulated", h.plan.simulated}, {"lufs", h.plan.lufsAfter}, {"tp", h.plan.truePeakAfter},
                  {"dynamics", h.plan.dynamicsAfter}, {"sibilance", h.plan.sibilanceAfter}, {"chain", projectText(chain)}};
        if (!q.known) r["report"] = h.report;
        answer.text = out(r);
    } else if (kind == "parts") {
        const json j = json::parse(order.text);
        const vocal::PartsResult r = vocal::makeParts(audioOf(order), j.at("kinds").get<std::vector<vocal::PartKind>>(), j.at("options").get<vocal::PartOptions>(), nullptr, progress);
        json parts = json::array();
        auto voices = std::make_shared<AudioBuffer>();
        voices->sampleRate = order.audio->sampleRate;
        for (const vocal::PartResult& p : r.parts) {
            parts.push_back({{"kind", p.kind}, {"ok", p.ok}, {"error", p.error}, {"note", p.note}, {"volume", p.volumeDb}, {"pan", p.pan}, {"role", p.role}, {"audio", p.audio != nullptr}});
            if (p.audio) voices->channels.push_back(p.audio->channels[0]), voices->frames = p.audio->frames;
        }
        answer.text = out({{"ok", r.ok}, {"error", r.error}, {"key", r.key}, {"scale", r.scale}, {"keyText", r.keyText}, {"parts", parts}});
        if (!voices->channels.empty()) answer.audio = voices;
    } else {
        return false;
    }
    return true;
}

Derived makeDerived(const Recipe& r, const AudioBuffer& source, const std::function<bool(float)>& progress) {
    Derived d;
    switch (r.op) {
        case Recipe::Stretch: d.audio = stretch::renderClip(source, r.clip.stretch, progress); break;
        case Recipe::Tune: d.audio = tune::renderTuned(source, r.clip.tune, r.track.get(), progress); break;
        case Recipe::Restore: d.audio = restore::renderRestored(source, r.clip.restore, &d.report, progress); break;
    }
    return d;
}

std::string derivedOrder(const Recipe& r) {
    const json how = r.op == Recipe::Stretch ? json(r.clip.stretch) : r.op == Recipe::Tune ? json(r.clip.tune) : json(r.clip.restore);
    return out({{"op", int(r.op)}, {"how", how}});
}

bool derivedAnswer(const Pack& answer, Derived& d) {
    d.audio = answer.audio;
    return read(answer, [&](const json& j) { d.report = j.get<restore::Report>(); });
}

tune::Analysis hearNotes(const AudioBuffer& mono, const std::function<bool(float)>& progress) {
    tune::Analysis a;
    if (!tune::analyzeRegion(mono, 0, mono.frames, a, progress)) a = {};
    return a;
}

bool notesAnswer(const Pack& answer, tune::Analysis& a) {
    if (!answer.audio || answer.audio->channels.size() != 3) return false;
    a.track.sampleRate = answer.audio->sampleRate;
    a.track.midi = answer.audio->channels[0], a.track.clarity = answer.audio->channels[1], a.track.rms = answer.audio->channels[2];
    return read(answer, [&](const json& j) {
        a.track.hop = j.at("hop");
        a.notes = j.at("notes").get<std::vector<pitch::Note>>();
        a.key = j.at("key").get<pitch::KeyGuess>();
    });
}

Breaths hearBreaths(const AudioBuffer& mono, const std::vector<int64_t>& lengths, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    Breaths all;
    int64_t at = 0;
    for (const int64_t n : lengths) {
        if ((cancel && cancel->load()) || n < 0 || at + n > mono.frames) break;
        all.push_back(smartedit::breaths(mono.channels[0].data() + at, n, mono.sampleRate, cancel));
        at += n;
        if (progress) progress->store(double(at) / double(std::max<int64_t>(1, mono.frames)));
        pulse();
    }
    return all;
}

std::string breathsOrder(const std::vector<int64_t>& lengths) { return out(json(lengths)); }

bool breathsAnswer(const Pack& answer, Breaths& b) {
    return read(answer, [&](const json& j) { b = j.get<Breaths>(); });
}

VoiceHeard hearVoice(const AudioBuffer& raw, const VoiceAsk& q, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    VoiceHeard h;
    h.report = q.known ? *q.known : vocal::analyze(raw, cancel, progress);
    if (!q.plan || !h.report.ok || (cancel && cancel->load())) return h;
    h.plan = vocal::planChain(h.report, q.options);
    vocal::simulate(raw, h.report, q.bpm, h.plan, cancel);
    h.planned = true;
    return h;
}

std::string voiceOrder(const VoiceAsk& q) {
    json j = {{"plan", q.plan}, {"options", q.options}, {"bpm", q.bpm}};
    if (q.known) j["known"] = *q.known;
    return out(j);
}

bool voiceAnswer(const Pack& answer, VoiceHeard& h) {
    return read(answer, [&](const json& j) {
        if (j.contains("report")) h.report = j.at("report").get<vocal::Report>();
        h.planned = j.at("planned"), h.plan.ok = j.at("ok"), h.plan.error = j.at("error"), h.plan.notes = j.at("notes").get<std::vector<std::string>>();
        h.plan.simulated = j.at("simulated"), h.plan.lufsAfter = j.at("lufs"), h.plan.truePeakAfter = j.at("tp"), h.plan.dynamicsAfter = j.at("dynamics"), h.plan.sibilanceAfter = j.at("sibilance");
        h.plan.chain = projectFrom(j.at("chain")).masterInserts;
    });
}

std::string partsOrder(const std::vector<vocal::PartKind>& kinds, const vocal::PartOptions& o) { return out({{"kinds", kinds}, {"options", o}}); }

bool partsAnswer(const Pack& answer, vocal::PartsResult& r) {
    return read(answer, [&](const json& j) {
        r.ok = j.at("ok"), r.error = j.at("error"), r.key = j.at("key"), r.scale = j.at("scale").get<pitch::Scale>(), r.keyText = j.at("keyText");
        size_t c = 0;
        for (const json& x : j.at("parts")) {
            vocal::PartResult p;
            p.kind = x.at("kind").get<vocal::PartKind>(), p.ok = x.at("ok"), p.error = x.at("error"), p.note = x.at("note"), p.volumeDb = x.at("volume"), p.pan = x.at("pan"), p.role = x.at("role").get<TrackRole>();
            if (x.at("audio").get<bool>()) {
                if (!answer.audio || c >= answer.audio->channels.size()) throw std::runtime_error("falta una voz");
                p.audio = std::make_shared<AudioBuffer>();
                p.audio->sampleRate = answer.audio->sampleRate, p.audio->frames = answer.audio->frames;
                p.audio->channels = {answer.audio->channels[c++]};
            }
            r.parts.push_back(std::move(p));
        }
    });
}

}  // namespace surge::remote
