#include "services/projects/project_io.h"
#include "engine/timeline/clip_stretch.h"
#include "services/projects/fx_presets.h"
#include "services/settings/settings.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <set>

#include "json.hpp"
#include "surge_version.h"

namespace surge {

using nlohmann::json;

static const char* kSubfolders[] = {"Audio/Originals", "Audio/Recordings", "Audio/Converted", "Audio/Edited",
                                    "Audio/Frozen",    "Models",           "Presets",         "Automation",
                                    "Revisions",       "Cache",            "Exports",         "Backups"};

std::string sanitizeFileName(const std::string& name) {
    std::string out;
    for (char c : name) {
        unsigned char u = static_cast<unsigned char>(c);
        if (u < 32 || std::string("<>:\"/\\|?*").find(c) != std::string::npos)
            out += '_';
        else
            out += c;
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    if (out.empty()) out = "Proyecto";
    return out;
}

static std::string colorHex(uint32_t c) {
    char buf[8];
    std::snprintf(buf, sizeof buf, "#%06X", c & 0xFFFFFF);
    return buf;
}

static uint32_t parseColor(const std::string& s, uint32_t fallback) {
    if (s.size() == 7 && s[0] == '#') {
        try {
            return uint32_t(std::stoul(s.substr(1), nullptr, 16));
        } catch (...) {
        }
    }
    return fallback;
}

static std::string base64Encode(const std::string& in) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const uint32_t v = uint32_t(uint8_t(in[i])) << 16 | uint32_t(uint8_t(in[i + 1])) << 8 | uint8_t(in[i + 2]);
        out += t[v >> 18];
        out += t[(v >> 12) & 63];
        out += t[(v >> 6) & 63];
        out += t[v & 63];
    }
    if (i < in.size()) {
        uint32_t v = uint32_t(uint8_t(in[i])) << 16;
        if (i + 1 < in.size()) v |= uint32_t(uint8_t(in[i + 1])) << 8;
        out += t[v >> 18];
        out += t[(v >> 12) & 63];
        out += i + 1 < in.size() ? t[(v >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

// Devuelve false si el texto no es base64 valido.
static bool base64Decode(const std::string& in, std::string& out) {
    out.clear();
    uint32_t acc = 0;
    int bits = 0;
    for (char c : in) {
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else if (c == '=') break;
        else return false;
        acc = (acc << 6) | uint32_t(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += char((acc >> bits) & 0xFF);
        }
    }
    return true;
}

static json effectsToJson(const std::vector<Effect>& chain) {
    json arr = json::array();
    for (const Effect& e : chain) {
        const FxInfo& info = fxInfo(e.type);
        json params = json::object();
        for (int i = 0; i < info.numParams; ++i) params[info.params[i].key] = e.params[size_t(i)];
        json je = {{"id", e.id}, {"type", info.key}, {"enabled", e.enabled}, {"params", params}};
        if (e.type == FxType::Plugin)
            je["plugin"] = {{"format", "vst3"},
                            {"path", e.plugin.path},
                            {"uid", e.plugin.uid},
                            {"name", e.plugin.name},
                            {"vendor", e.plugin.vendor},
                            {"state", base64Encode(e.plugin.state)}};
        if (!e.sidechain.empty()) je["sidechain"] = e.sidechain;
        arr.push_back(std::move(je));
    }
    return arr;
}

// Efectos desconocidos (de una version futura) se descartan; parametros ausentes toman su
// valor por defecto y los fuera de rango se limitan.
static std::vector<Effect> effectsFromJson(const json& arr) {
    std::vector<Effect> out;
    if (!arr.is_array()) return out;
    for (const json& je : arr) {
        if (int(out.size()) >= kMaxInserts) break;
        if (!je.is_object()) continue;
        Effect e;
        if (!fxTypeFromKey(je.value("type", ""), e.type)) continue;
        e.id = je.value("id", newId());
        if (e.id.empty()) e.id = newId();
        e.enabled = je.value("enabled", true);
        if (je.contains("sidechain") && je["sidechain"].is_string()) e.sidechain = je["sidechain"].get<std::string>();
        e.params = fxDefaults(e.type);
        const FxInfo& info = fxInfo(e.type);
        if (je.contains("params") && je["params"].is_object())
            for (int i = 0; i < info.numParams; ++i) {
                const json& jp = je["params"];
                auto it = jp.find(info.params[i].key);
                if (it != jp.end() && it->is_number())
                    e.params[size_t(i)] = fxClampParam(e.type, i, it->get<float>());
            }
        // Saturacion de antes de la 1.5 (sin el parametro): sin sobremuestreo, como sonaba.
        if (e.type == FxType::Saturation &&
            !(je.contains("params") && je["params"].is_object() && je["params"].contains("oversample")))
            e.params[size_t(fxp::SatOs)] = 0.0f;
        if (e.type == FxType::Plugin) {
            // Un plugin sin ruta no se puede volver a cargar: se descarta.
            if (!je.contains("plugin") || !je["plugin"].is_object()) continue;
            const json& jp = je["plugin"];
            auto str = [&](const char* k) { return (jp.contains(k) && jp[k].is_string()) ? jp[k].get<std::string>() : std::string(); };
            e.plugin.path = str("path");
            e.plugin.uid = str("uid");
            e.plugin.name = str("name");
            e.plugin.vendor = str("vendor");
            if (e.plugin.path.empty() || !base64Decode(str("state"), e.plugin.state)) continue;
            if (e.plugin.name.empty()) e.plugin.name = "Plugin VST3";
        }
        out.push_back(e);
    }
    return out;
}

std::vector<std::string> mediaInUse(const Project& p) {
    std::vector<std::string> used;
    std::set<std::string> seen;
    auto add = [&](const std::string& id) {
        if (!id.empty() && seen.insert(id).second) used.push_back(id);
    };
    for (auto& t : p.tracks)
        if (t.isInstrument()) add(t.instrument.sampleMediaId);
    for (auto& t : p.tracks)
        for (auto& c : t.clips)
            for (const std::string* id : {&c.mediaId, &c.tune.sourceMediaId, &c.tune.tunedMediaId, &c.restore.sourceMediaId,
                                          &c.restore.restoredMediaId, &c.stretch.sourceMediaId, &c.stretch.stretchedMediaId})
                add(*id);
    for (const SungPolish& x : p.song.polish)   // de la voz cantada y la repasada suena una: la otra tambien se guarda, para poder volver a ella
        if (seen.count(x.from) || seen.count(x.to)) add(x.from), add(x.to);
    return used;
}

std::string serializeProject(const Project& p, const MediaPool& pool, const fs::path& projectDir) {
    json j;
    j["format"] = "surge-project";
    // Un proyecto sin efectos, envios ni buses se guarda en el formato 1: lo abren versiones anteriores.
    bool usesV2 = !p.buses.empty() || !p.masterInserts.empty();
    for (auto& t : p.tracks) usesV2 = usesV2 || !t.inserts.empty() || !t.sends.empty() || !t.outputBus.empty();
    // Igual con el 3: solo si hay pistas de instrumento (las versiones 0.8 y anteriores no las abren).
    bool usesV3 = std::any_of(p.tracks.begin(), p.tracks.end(), [](const Track& t) { return t.isInstrument(); });
    // Los plugins VST3 tambien piden el 3: la 0.8 los descartaria sin avisar al abrir.
    auto hasPlugin = [](const std::vector<Effect>& c) {
        return std::any_of(c.begin(), c.end(), [](const Effect& e) { return e.type == FxType::Plugin; });
    };
    usesV3 = usesV3 || hasPlugin(p.masterInserts);
    for (auto& b : p.buses) usesV3 = usesV3 || hasPlugin(b.inserts);
    for (auto& t : p.tracks) usesV3 = usesV3 || hasPlugin(t.inserts);
    // El 4: mastering o limitador true peak (la 0.9 descartaria el limitador sin avisar).
    auto hasTp = [](const std::vector<Effect>& c) {
        return std::any_of(c.begin(), c.end(), [](const Effect& e) { return e.type == FxType::TpLimiter; });
    };
    bool usesV4 = p.mastering.active || hasTp(p.masterInserts);
    for (auto& b : p.buses) usesV4 = usesV4 || hasTp(b.inserts);
    for (auto& t : p.tracks) usesV4 = usesV4 || hasTp(t.inserts);
    bool usesV5 = false;
    auto hasSc = [](const std::vector<Effect>& c) {
        return std::any_of(c.begin(), c.end(), [](const Effect& e) { return !e.sidechain.empty(); });
    };
    for (auto& b : p.buses) usesV5 = usesV5 || !b.outputBus.empty() || hasSc(b.inserts);
    for (auto& t : p.tracks) usesV5 = usesV5 || hasSc(t.inserts) || !t.paramAuto.empty();
    usesV5 = usesV5 || hasSc(p.masterInserts);
    // El 6: clips estirados (una version anterior los abriria, pero al guardar perderia el estirado), instrumentos nuevos
    // (abriria la pista sin instrumento y perderia sus clips MIDI), la receta de una instrumental a peticion, la cancion
    // con letra y el corte de agudos por debajo de 2 kHz.
    auto hasLowLpf = [](const std::vector<Effect>& c) {
        return std::any_of(c.begin(), c.end(), [](const Effect& e) { return e.type == FxType::Eq && e.params[fxp::EqLpf] < 2000.0f; });
    };
    bool usesV6 = !p.beat.empty() || !p.song.empty() || hasLowLpf(p.masterInserts);
    for (auto& b : p.buses) usesV6 = usesV6 || hasLowLpf(b.inserts);
    for (auto& t : p.tracks) {
        usesV6 = usesV6 || hasLowLpf(t.inserts) || (t.isInstrument() && int(t.instrument.type) > int(InstrumentType::Drums));
        for (auto& c : t.clips) usesV6 = usesV6 || !c.stretch.empty();
    }
    j["version"] = usesV6 ? 6 : (usesV5 ? 5 : (usesV4 ? 4 : (usesV3 ? 3 : (usesV2 ? 2 : 1))));
    j["app"] = std::string("SURGE STUDIO AI ") + SURGE_VERSION_STRING;
    j["id"] = p.id;
    j["name"] = p.name;
    j["createdAt"] = p.createdAt;
    j["savedAt"] = timestampIso();
    j["sampleRate"] = p.sampleRate;
    j["bpm"] = p.bpm;
    j["timeSignature"] = {p.timeSigNum, p.timeSigDen};
    j["key"] = p.key;
    if (!p.heardKey.empty() || p.heardBpm > 0) j["heard"] = {{"key", p.heardKey}, {"bpm", p.heardBpm}};
    j["masterVolumeDb"] = p.masterVolumeDb;
    j["loop"] = {{"enabled", p.loopEnabled}, {"start", p.loopStart}, {"end", p.loopEnd}};
    if (p.punchOut > p.punchIn) j["punch"] = {{"enabled", p.punchEnabled}, {"in", p.punchIn}, {"out", p.punchOut}};
    j["autoCrossfades"] = p.autoCrossfades;

    json media = json::array();
    for (auto& id : mediaInUse(p)) {  // solo se guardan los que usa la cancion
        auto m = pool.get(id);
        if (!m) continue;
        json jm;
        jm["id"] = m->id;
        jm["name"] = m->name;
        // Un audio calculado que aun no esta en disco se guarda sin ruta: al abrir se vuelve a calcular.
        jm["path"] = m->path.empty() ? std::string() : relativeGeneric(pathFromUtf8(m->path), projectDir);
        jm["absolutePath"] = m->path;
        jm["originalSampleRate"] = m->info.sampleRate;
        jm["originalChannels"] = m->info.channels;
        jm["originalFrames"] = m->info.frames;
        media.push_back(jm);
    }
    j["media"] = media;

    json tracks = json::array();
    for (auto& t : p.tracks) {
        json jt;
        jt["id"] = t.id;
        jt["name"] = t.name;
        jt["role"] = trackRoleKey(t.role);
        jt["color"] = colorHex(t.color);
        jt["volumeDb"] = t.volumeDb;
        jt["pan"] = t.pan;
        if (t.inputChannel >= 0) jt["input"] = {{"channel", t.inputChannel}, {"stereo", t.inputStereo}};
        jt["mute"] = t.mute;
        jt["solo"] = t.solo;
        jt["polarityInvert"] = t.polarityInvert;
        jt["height"] = t.height;
        json va = json::array();
        for (const AutoPoint& a : t.volumeAuto) va.push_back(json::array({a.pos, a.db}));
        jt["volumeAutomation"] = va;
        if (!t.paramAuto.empty()) {
            json pa = json::array();
            for (const ParamLane& l : t.paramAuto) {
                if (l.points.empty()) continue;
                json pts = json::array();
                for (const AutoPoint& a : l.points) pts.push_back(json::array({a.pos, a.db}));
                pa.push_back({{"target", l.target}, {"points", pts}});
            }
            jt["paramAutomation"] = pa;
        }
        json clips = json::array();
        for (auto& c : t.clips) {
            clips.push_back({{"id", c.id},
                             {"mediaId", c.mediaId},
                             {"name", c.name},
                             {"start", c.start},
                             {"offset", c.offset},
                             {"length", c.length},
                             {"gainDb", c.gainDb},
                             {"fadeIn", c.fadeIn},
                             {"fadeOut", c.fadeOut},
                             {"muted", c.muted}});
            if (c.midi) {
                clips.back()["midi"] = true;
                json notes = json::array();
                for (const MidiNote& n : c.notes) notes.push_back(json::array({n.start, n.length, n.pitch, n.velocity}));
                clips.back()["notes"] = notes;
                // La letra va aparte: quien no la conozca abre las notas igual.
                if (std::any_of(c.notes.begin(), c.notes.end(), [](const MidiNote& n) { return !n.text.empty(); })) {
                    json texts = json::array();
                    for (const MidiNote& n : c.notes) texts.push_back(n.text);
                    clips.back()["noteTexts"] = texts;
                }
            }
            if (!c.takeGroup.empty()) {
                clips.back()["takeGroup"] = c.takeGroup;
                clips.back()["takeNo"] = c.takeNo;
            }
            if (!c.tune.empty()) {
                const ClipTune& tu = c.tune;
                json notes = json::array();
                for (const TuneNote& n : tu.notes) notes.push_back(json::array({n.first, n.last, n.center, n.target}));
                clips.back()["tune"] = {{"source", tu.sourceMediaId},   {"tuned", tu.tunedMediaId},
                                        {"sourceOffset", tu.sourceOffset}, {"length", tu.length},
                                        {"active", tu.active},          {"pending", tu.pending}, {"key", tu.key},
                                        {"scale", tu.scale},            {"amount", tu.amount},
                                        {"flatten", tu.flatten},        {"transitionMs", tu.transitionMs},
                                        {"notes", notes}};
            }
            if (!c.stretch.empty()) {
                const ClipStretch& st = c.stretch;
                clips.back()["stretch"] = {{"source", st.sourceMediaId}, {"stretched", st.stretchedMediaId},
                                           {"frames", st.sourceFrames},  {"ratio", st.ratio},
                                           {"semitones", st.semitones},  {"mode", st.mode},
                                           {"reverse", st.reverse}};
            }
            if (!c.restore.empty()) {
                const ClipRestore& r = c.restore;
                clips.back()["restore"] = {{"source", r.sourceMediaId},
                                           {"restored", r.restoredMediaId},
                                           {"active", r.active},          {"pending", r.pending},
                                           {"noise", r.noise},
                                           {"noiseDb", r.noiseDb},
                                           {"noiseSensitivity", r.noiseSensitivity},
                                           {"profileStart", r.profileStart},
                                           {"profileLength", r.profileLength},
                                           {"clicks", r.clicks},
                                           {"clickSensitivity", r.clickSensitivity},
                                           {"humHz", r.humHz},
                                           {"humHarmonics", r.humHarmonics},
                                           {"declip", r.declip}};
            }
        }
        jt["clips"] = clips;
        if (!t.inserts.empty()) jt["inserts"] = effectsToJson(t.inserts);
        if (!t.sends.empty()) {
            json sends = json::array();
            for (const Send& sd : t.sends)
                sends.push_back({{"bus", sd.busId}, {"levelDb", sd.levelDb}, {"preFader", sd.preFader}});
            jt["sends"] = sends;
        }
        if (!t.outputBus.empty()) jt["output"] = t.outputBus;
        if (t.isInstrument()) {
            const InstrumentInfo& ii = instrumentInfo(t.instrument.type);
            json params = json::object();
            for (int i = 0; i < ii.numParams; ++i) params[ii.params[i].key] = t.instrument.params[size_t(i)];
            jt["kind"] = "instrument";
            jt["instrument"] = {{"type", ii.key}, {"params", params}, {"sample", t.instrument.sampleMediaId}};
        }
        tracks.push_back(jt);
    }
    j["tracks"] = tracks;
    if (!p.buses.empty()) {
        json buses = json::array();
        for (const Bus& b : p.buses)
            buses.push_back({{"id", b.id},
                             {"name", b.name},
                             {"color", colorHex(b.color)},
                             {"volumeDb", b.volumeDb},
                             {"pan", b.pan},
                             {"mute", b.mute},
                             {"inserts", effectsToJson(b.inserts)}});
        for (size_t bi = 0; bi < p.buses.size(); ++bi)
            if (!p.buses[bi].outputBus.empty()) buses[bi]["output"] = p.buses[bi].outputBus;
        j["buses"] = buses;
    }
    if (!p.masterInserts.empty()) j["masterInserts"] = effectsToJson(p.masterInserts);
    json markers = json::array();
    for (auto& m : p.markers) markers.push_back({{"id", m.id}, {"name", m.name}, {"position", m.position}});
    j["markers"] = markers;
    if (!p.lyrics.empty()) {
        json ly = json::array();
        for (auto& l : p.lyrics) ly.push_back(json::array({l.time, l.text}));
        j["lyrics"] = ly;
    }
    if (p.mastering.active) {
        const MasteringInfo& m = p.mastering;
        j["mastering"] = {{"preset", m.preset},       {"targetLufs", m.targetLufs}, {"ceilingDb", m.ceilingDb},
                          {"tonal", m.tonal},         {"glue", m.glue},             {"fxIds", m.fxIds},
                          {"lufsBefore", m.lufsBefore}, {"lufsAfter", m.lufsAfter}, {"tpBefore", m.tpBefore},
                          {"tpAfter", m.tpAfter},     {"maxGrDb", m.maxGrDb},       {"notes", m.notes}};
    }
    if (!p.beat.empty()) {
        json jt = json::array();
        for (const auto& [part, id] : p.beat.tracks) jt.push_back(json::array({part, id}));
        j["beat"] = {{"recipe", p.beat.recipe}, {"start", p.beat.start}, {"tracks", jt}, {"buses", p.beat.busIds}, {"markers", p.beat.markerIds}};
        if (!p.beat.aiRecipe.empty()) j["beat"]["ai"] = {{"recipe", p.beat.aiRecipe}, {"hushed", p.beat.hushed}};
        if (!p.beat.aiRecipe.empty() && !p.beat.aiKey.empty()) j["beat"]["ai"]["key"] = p.beat.aiKey;
        if (!p.beat.aiRecipe.empty() && p.beat.aiOwn) j["beat"]["ai"]["own"] = true;
    }
    if (!p.song.empty()) {
        json jt = json::array();
        for (const auto& [part, id] : p.song.tracks) jt.push_back(json::array({part, id}));
        j["song"] = {{"recipe", p.song.recipe}, {"start", p.song.start}, {"melody", p.song.melodyId}, {"tracks", jt}, {"buses", p.song.busIds}, {"sung", p.song.media}};
        if (!p.song.choirId.empty()) j["song"]["choir"] = p.song.choirId;
        if (!p.song.asideId.empty()) j["song"]["aside"] = p.song.asideId;
        for (const SungPolish& x : p.song.polish) {
            json spans = json::array();
            for (const PolishSpan& v : x.spans) spans.push_back(json::array({v.from, v.to, v.why}));
            j["song"]["polish"].push_back({{"from", x.from}, {"to", x.to}, {"spans", spans}});
        }
    }
    return j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
}

bool deserializeProject(const std::string& text, const fs::path& projectDir, Project& out,
                        std::vector<MediaRef>& media, std::string& error, bool* damaged) {
    if (damaged) *damaged = true;
    json j;
    try {
        j = json::parse(text);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Proyecto: %s\n", e.what());
        error = "El archivo está dañado o a medias";
        return false;
    }
    try {
        if (j.value("format", "") != "surge-project") {
            error = "No es un proyecto de SURGE STUDIO AI";
            return false;
        }
        int version = j.value("version", 0);
        if (version < 1 || version > Project::kFormatVersion) {
            error = version < 1 ? "El archivo está dañado" : "Está hecho con una versión más nueva de SURGE STUDIO AI: actualiza el programa";
            if (damaged) *damaged = version < 1;
            return false;
        }
        Project p;
        p.id = j.value("id", newId());
        p.name = j.value("name", "Proyecto");
        p.createdAt = j.value("createdAt", "");
        p.sampleRate = j.value("sampleRate", 48000);
        if (p.sampleRate < 8000 || p.sampleRate > 384000) {
            error = "El archivo está dañado";
            return false;
        }
        p.bpm = std::clamp(j.value("bpm", 120.0), 20.0, 999.0);
        if (j.contains("timeSignature") && j["timeSignature"].is_array() && j["timeSignature"].size() == 2) {
            p.timeSigNum = std::clamp(j["timeSignature"][0].get<int>(), 1, 32);
            p.timeSigDen = std::clamp(j["timeSignature"][1].get<int>(), 1, 32);
        }
        p.key = j.value("key", "");
        if (j.contains("heard") && j["heard"].is_object()) p.heardKey = j["heard"].value("key", ""), p.heardBpm = j["heard"].value("bpm", 0.0);
        p.masterVolumeDb = std::clamp(j.value("masterVolumeDb", 0.0f), -120.0f, 12.0f);
        if (j.contains("loop")) {
            p.loopEnabled = j["loop"].value("enabled", false);
            p.loopStart = std::max<int64_t>(0, j["loop"].value("start", int64_t(0)));
            p.loopEnd = std::max<int64_t>(0, j["loop"].value("end", int64_t(0)));
        }
        if (j.contains("punch") && j["punch"].is_object()) {
            p.punchEnabled = j["punch"].value("enabled", false);
            p.punchIn = std::max<int64_t>(0, j["punch"].value("in", int64_t(0)));
            p.punchOut = std::max<int64_t>(0, j["punch"].value("out", int64_t(0)));
            if (p.punchOut <= p.punchIn) p.punchEnabled = false;
        }
        p.autoCrossfades = j.value("autoCrossfades", true);
        media.clear();
        for (auto& jm : j.value("media", json::array())) {
            MediaRef r;
            r.id = jm.value("id", "");
            r.name = jm.value("name", "");
            r.relativePath = jm.value("path", "");
            r.absolutePath = jm.value("absolutePath", "");
            r.frames = jm.value("originalFrames", int64_t(0));
            r.sampleRate = jm.value("originalSampleRate", 0);
            std::error_code ec;
            if (!r.relativePath.empty()) {
                fs::path cand = (projectDir / pathFromUtf8(r.relativePath)).lexically_normal();
                if (fs::exists(cand, ec)) r.resolvedPath = pathToUtf8(cand);
            }
            if (r.resolvedPath.empty() && !r.absolutePath.empty() && fs::exists(pathFromUtf8(r.absolutePath), ec))
                r.resolvedPath = r.absolutePath;
            if (!r.id.empty()) media.push_back(r);
        }
        for (auto& jt : j.value("tracks", json::array())) {
            Track t;
            t.id = jt.value("id", newId());
            t.name = jt.value("name", "Pista");
            t.role = trackRoleFromString(jt.value("role", "other"));
            t.color = parseColor(jt.value("color", ""), trackRoleColor(t.role));
            t.volumeDb = std::clamp(jt.value("volumeDb", 0.0f), -120.0f, 12.0f);
            t.pan = std::clamp(jt.value("pan", 0.0f), -1.0f, 1.0f);
            if (jt.contains("input") && jt["input"].is_object()) {
                t.inputChannel = std::clamp(jt["input"].value("channel", -1), -1, 63);
                t.inputStereo = jt["input"].value("stereo", false);
            }
            t.mute = jt.value("mute", false);
            t.solo = jt.value("solo", false);
            t.polarityInvert = jt.value("polarityInvert", false);
            t.height = std::clamp(jt.value("height", 84.0f), 40.0f, 400.0f);
            for (auto& ja : jt.value("volumeAutomation", json::array())) {
                if (!ja.is_array() || ja.size() != 2 || !ja[0].is_number() || !ja[1].is_number()) continue;
                const float db = ja[1].get<float>();
                if (!std::isfinite(db)) continue;
                edit::setAutoPoint(t, ja[0].get<int64_t>(), db);  // ordena, limita y quita duplicados
            }
            for (auto& jc : jt.value("clips", json::array())) {
                Clip c;
                c.id = jc.value("id", newId());
                c.mediaId = jc.value("mediaId", "");
                c.name = jc.value("name", "");
                c.start = std::max<int64_t>(0, jc.value("start", int64_t(0)));
                c.offset = std::max<int64_t>(0, jc.value("offset", int64_t(0)));
                c.length = std::max<int64_t>(0, jc.value("length", int64_t(0)));
                c.gainDb = std::clamp(jc.value("gainDb", 0.0f), -120.0f, 24.0f);
                c.fadeIn = std::clamp<int64_t>(jc.value("fadeIn", int64_t(0)), 0, c.length);
                c.fadeOut = std::clamp<int64_t>(jc.value("fadeOut", int64_t(0)), 0, c.length);
                c.muted = jc.value("muted", false);
                c.takeGroup = jc.value("takeGroup", "");
                c.takeNo = std::max(0, jc.value("takeNo", 0));
                if (jc.contains("tune") && jc["tune"].is_object()) {
                    const json& ju = jc["tune"];
                    ClipTune tu;
                    tu.sourceMediaId = ju.value("source", "");
                    tu.tunedMediaId = ju.value("tuned", "");
                    tu.sourceOffset = std::max<int64_t>(0, ju.value("sourceOffset", int64_t(0)));
                    tu.length = std::max<int64_t>(0, ju.value("length", int64_t(0)));
                    tu.active = ju.value("active", true);
                    tu.pending = ju.value("pending", false);
                    tu.key = std::clamp(ju.value("key", 9), 0, 11);
                    tu.scale = std::clamp(ju.value("scale", 2), 0, 5);
                    tu.amount = std::clamp(ju.value("amount", 1.0f), 0.0f, 1.0f);
                    tu.flatten = std::clamp(ju.value("flatten", 0.0f), 0.0f, 1.0f);
                    tu.transitionMs = std::clamp(ju.value("transitionMs", 40.0f), 0.0f, 1000.0f);
                    for (auto& jn : ju.value("notes", json::array())) {
                        if (!jn.is_array() || jn.size() != 4) continue;
                        bool ok = true;
                        for (auto& v : jn) ok = ok && v.is_number();
                        if (!ok) continue;
                        TuneNote n{jn[0].get<int>(), jn[1].get<int>(), jn[2].get<float>(), jn[3].get<float>()};
                        if (n.first < 0 || n.last < n.first || !std::isfinite(n.center) || !std::isfinite(n.target))
                            continue;
                        n.target = std::clamp(n.target, 0.0f, 127.0f);
                        tu.notes.push_back(n);
                    }
                    // Coherencia: el clip debe usar el medio que dice (afinado u original).
                    if (!tu.sourceMediaId.empty() && !tu.tunedMediaId.empty() && tu.length > 0 &&
                        c.mediaId == (tu.active ? tu.tunedMediaId : tu.sourceMediaId))
                        c.tune = std::move(tu);
                }
                if (jc.contains("stretch") && jc["stretch"].is_object()) {
                    const json& js = jc["stretch"];
                    ClipStretch st;
                    st.sourceMediaId = js.value("source", "");
                    st.stretchedMediaId = js.value("stretched", "");
                    st.sourceFrames = js.value("frames", int64_t(0));
                    st.ratio = js.value("ratio", 1.0);
                    st.semitones = js.value("semitones", 0.0);
                    st.mode = std::clamp(js.value("mode", 0), 0, 2);
                    st.reverse = js.value("reverse", false);
                    const std::string& used = c.tune.empty() ? c.mediaId : c.tune.sourceMediaId;
                    const bool sane = st.ratio >= edit::kStretchMin && st.ratio <= edit::kStretchMax &&
                                      std::fabs(st.semitones) <= edit::kPitchMax && st.sourceFrames > 0 && !st.neutral();
                    // Con datos danados el clip se queda con el audio que ya tiene.
                    if (sane && !st.sourceMediaId.empty() && used == st.stretchedMediaId) c.stretch = std::move(st);
                }
                if (jc.contains("restore") && jc["restore"].is_object()) {
                    const json& jr = jc["restore"];
                    ClipRestore r;
                    r.sourceMediaId = jr.value("source", "");
                    r.restoredMediaId = jr.value("restored", "");
                    r.active = jr.value("active", true);
                    r.pending = jr.value("pending", false);
                    r.noise = jr.value("noise", false);
                    r.noiseDb = std::clamp(jr.value("noiseDb", 12.0f), 0.0f, 40.0f);
                    r.noiseSensitivity = std::clamp(jr.value("noiseSensitivity", 1.0f), 0.1f, 5.0f);
                    r.profileStart = std::max<int64_t>(0, jr.value("profileStart", int64_t(0)));
                    r.profileLength = std::max<int64_t>(0, jr.value("profileLength", int64_t(0)));
                    r.clicks = jr.value("clicks", false);
                    r.clickSensitivity = std::clamp(jr.value("clickSensitivity", 1.0f), 0.3f, 4.0f);
                    r.humHz = jr.value("humHz", 0);
                    if (r.humHz != 50 && r.humHz != 60) r.humHz = 0;
                    r.humHarmonics = std::clamp(jr.value("humHarmonics", 8), 1, 20);
                    r.declip = jr.value("declip", false);
                    // Coherencia: el medio de partida del clip (o de su afinacion) es el que dice.
                    const std::string& base = edit::stretchSource(c);
                    if (!r.sourceMediaId.empty() && !r.restoredMediaId.empty() &&
                        base == (r.active ? r.restoredMediaId : r.sourceMediaId))
                        c.restore = std::move(r);
                }
                if (jc.value("midi", false)) {
                    c.midi = true;
                    c.mediaId.clear();
                    c.tune = ClipTune{};
                    c.restore = ClipRestore{};
                    c.stretch = ClipStretch{};
                    c.fadeIn = c.fadeOut = 0;
                    const json texts = jc.value("noteTexts", json::array());
                    size_t at = 0;
                    for (auto& jn : jc.value("notes", json::array())) {
                        const size_t index = at++;
                        if (!jn.is_array() || jn.size() != 4) continue;
                        bool ok = true;
                        for (auto& v : jn) ok = ok && v.is_number_integer();
                        if (!ok) continue;
                        MidiNote n;
                        n.start = jn[0].get<int64_t>();
                        n.length = jn[1].get<int64_t>();
                        n.pitch = jn[2].get<int>();
                        n.velocity = jn[3].get<int>();
                        if (n.start < 0 || n.length <= 0 || n.pitch < 0 || n.pitch > 127) continue;
                        n.velocity = std::clamp(n.velocity, 1, 127);
                        if (texts.is_array() && index < texts.size() && texts[index].is_string()) n.text = texts[index].get<std::string>();
                        c.notes.push_back(std::move(n));
                    }
                }
                if (c.length > 0) t.clips.push_back(c);
            }
            t.inserts = effectsFromJson(jt.value("inserts", json::array()));
            // Automatizacion de panorama y efectos (formato 5): se descarta la de objetivos que no existen.
            for (auto& jl : jt.value("paramAutomation", json::array())) {
                if (!jl.is_object() || !jl.contains("target") || !jl["target"].is_string()) continue;
                const std::string target = jl["target"].get<std::string>();
                if (target.empty()) continue;
                for (auto& ja : jl.value("points", json::array())) {
                    if (!ja.is_array() || ja.size() != 2 || !ja[0].is_number() || !ja[1].is_number()) continue;
                    const float v = ja[1].get<float>();
                    if (!std::isfinite(v)) continue;
                    if (edit::setLanePoint(t, target, ja[0].get<int64_t>(), v) < 0) break;
                }
            }
            for (auto& js : jt.value("sends", json::array())) {
                if (!js.is_object() || int(t.sends.size()) >= kMaxSends) continue;
                Send sd;
                sd.busId = js.value("bus", "");
                sd.levelDb = std::clamp(js.value("levelDb", -12.0f), kAutoMinDb, kAutoMaxDb);
                sd.preFader = js.value("preFader", false);
                if (!sd.busId.empty()) t.sends.push_back(sd);
            }
            t.outputBus = jt.value("output", "");
            if (jt.value("kind", "") == "instrument" && jt.contains("instrument") && jt["instrument"].is_object()) {
                const json& ji = jt["instrument"];
                InstrumentType it;
                if (instrumentTypeFromKey(ji.value("type", ""), it)) {
                    t.kind = TrackKind::Instrument;
                    t.instrument.type = it;
                    t.instrument.params = instrumentDefaults(it);
                    const InstrumentInfo& ii = instrumentInfo(it);
                    if (ji.contains("params") && ji["params"].is_object())
                        for (int i = 0; i < ii.numParams; ++i) {
                            auto f = ji["params"].find(ii.params[i].key);
                            if (f != ji["params"].end() && f->is_number())
                                t.instrument.params[size_t(i)] = instrumentClampParam(it, i, f->get<float>());
                        }
                    t.instrument.sampleMediaId = ji.value("sample", "");
                }
            }
            // Un clip que no corresponde al tipo de pista (MIDI en audio o al reves) se descarta.
            t.clips.erase(std::remove_if(t.clips.begin(), t.clips.end(),
                                         [&](const Clip& c) { return !edit::clipFitsTrack(c, t); }),
                          t.clips.end());
            p.tracks.push_back(std::move(t));
        }
        for (auto& jb : j.value("buses", json::array())) {
            if (!jb.is_object() || int(p.buses.size()) >= kMaxBuses) continue;
            Bus b;
            b.id = jb.value("id", newId());
            b.name = jb.value("name", "Bus");
            b.color = parseColor(jb.value("color", ""), 0x3FB8FF);
            b.volumeDb = std::clamp(jb.value("volumeDb", 0.0f), -120.0f, 12.0f);
            b.pan = std::clamp(jb.value("pan", 0.0f), -1.0f, 1.0f);
            b.mute = jb.value("mute", false);
            b.inserts = effectsFromJson(jb.value("inserts", json::array()));
            if (jb.contains("output") && jb["output"].is_string()) b.outputBus = jb["output"].get<std::string>();
            p.buses.push_back(std::move(b));
        }
        // Salidas de bus: a un bus que exista y sin ciclos (si no, al master).
        for (auto& b : p.buses) {
            const std::string want = b.outputBus;
            b.outputBus.clear();
            if (!want.empty()) edit::setBusOutput(p, b.id, want);
        }
        p.masterInserts = effectsFromJson(j.value("masterInserts", json::array()));
        // Envios y salidas a buses que no existen: se quitan.
        for (auto& t : p.tracks) {
            t.sends.erase(std::remove_if(t.sends.begin(), t.sends.end(),
                                         [&](const Send& sd) { return !p.findBus(sd.busId); }),
                          t.sends.end());
            if (!t.outputBus.empty() && !p.findBus(t.outputBus)) t.outputBus.clear();
        }
        // Sidechains a pistas que no existen o que harian un ciclo: se quitan.
        {
            std::vector<std::pair<std::string, std::string>> sc;
            auto collect = [&](std::vector<Effect>& chain) {
                for (auto& e : chain)
                    if (!e.sidechain.empty()) {
                        sc.push_back({e.id, e.sidechain});
                        e.sidechain.clear();
                    }
            };
            for (auto& t : p.tracks) collect(t.inserts);
            for (auto& b : p.buses) collect(b.inserts);
            collect(p.masterInserts);
            for (auto& [eid, src] : sc) edit::setSidechain(p, eid, src);
        }
        for (auto& jm : j.value("markers", json::array()))
            p.markers.push_back({jm.value("id", newId()), jm.value("name", ""), jm.value("position", int64_t(0))});
        for (auto& jl : j.value("lyrics", json::array())) {
            if (!jl.is_array() || jl.size() != 2 || !jl[0].is_number_integer() || !jl[1].is_string()) continue;
            LyricLine l;
            l.time = std::max<int64_t>(-1, jl[0].get<int64_t>());
            l.text = jl[1].get<std::string>();
            p.lyrics.push_back(std::move(l));
        }
        if (j.contains("mastering") && j["mastering"].is_object()) {
            const json& jm = j["mastering"];
            MasteringInfo m;
            m.active = true;
            m.preset = jm.value("preset", "");
            m.targetLufs = jm.value("targetLufs", -14.0);
            m.ceilingDb = jm.value("ceilingDb", -1.0);
            m.tonal = jm.value("tonal", true);
            m.glue = jm.value("glue", true);
            m.lufsBefore = jm.value("lufsBefore", -200.0);
            m.lufsAfter = jm.value("lufsAfter", -200.0);
            m.tpBefore = jm.value("tpBefore", -200.0);
            m.tpAfter = jm.value("tpAfter", -200.0);
            m.maxGrDb = jm.value("maxGrDb", 0.0);
            for (auto& x : jm.value("fxIds", json::array()))
                if (x.is_string()) m.fxIds.push_back(x.get<std::string>());
            for (auto& x : jm.value("notes", json::array()))
                if (x.is_string()) m.notes.push_back(x.get<std::string>());
            // Solo los efectos que siguen en el master.
            std::erase_if(m.fxIds, [&](const std::string& id) {
                return std::none_of(p.masterInserts.begin(), p.masterInserts.end(),
                                    [&](const Effect& e) { return e.id == id; });
            });
            if (!m.fxIds.empty()) p.mastering = std::move(m);
        }
        if (j.contains("beat") && j["beat"].is_object()) {
            const json& jb = j["beat"];
            BeatInfo b;
            b.recipe = jb.value("recipe", "");
            b.start = std::max<int64_t>(0, jb.value("start", int64_t(0)));
            for (auto& x : jb.value("tracks", json::array()))
                if (x.is_array() && x.size() == 2 && x[0].is_string() && x[1].is_string()) b.tracks.emplace_back(x[0].get<std::string>(), x[1].get<std::string>());
            for (auto& x : jb.value("buses", json::array()))
                if (x.is_string()) b.busIds.push_back(x.get<std::string>());
            for (auto& x : jb.value("markers", json::array()))
                if (x.is_string()) b.markerIds.push_back(x.get<std::string>());
            if (jb.contains("ai") && jb["ai"].is_object()) {
                b.aiRecipe = jb["ai"].value("recipe", "");
                b.aiKey = jb["ai"].value("key", "");
                b.aiOwn = jb["ai"].value("own", false);
                for (auto& x : jb["ai"].value("hushed", json::array()))
                    if (x.is_string()) b.hushed.push_back(x.get<std::string>());
            }
            if (!b.recipe.empty()) p.beat = std::move(b);
        }
        if (j.contains("song") && j["song"].is_object()) {
            const json& js = j["song"];
            SongInfo s;
            s.recipe = js.value("recipe", "");
            s.start = js.value("start", int64_t(0));   // negativo si se le quitó la intro
            s.melodyId = js.value("melody", "");
            s.choirId = js.value("choir", "");
            s.asideId = js.value("aside", "");
            for (auto& x : js.value("tracks", json::array()))
                if (x.is_array() && x.size() == 2 && x[0].is_string() && x[1].is_string()) s.tracks.emplace_back(x[0].get<std::string>(), x[1].get<std::string>());
            for (auto& x : js.value("buses", json::array()))
                if (x.is_string()) s.busIds.push_back(x.get<std::string>());
            for (auto& x : js.value("sung", json::array()))
                if (x.is_string()) s.media.push_back(x.get<std::string>());
            for (auto& x : js.value("polish", json::array())) {
                if (!x.is_object()) continue;
                SungPolish q{x.value("from", ""), x.value("to", ""), {}};
                for (auto& v : x.value("spans", json::array()))
                    if (v.is_array() && v.size() == 3 && v[0].is_number_integer() && v[1].is_number_integer() && v[2].is_number_integer() && v[1] > v[0]) q.spans.push_back({v[0].get<int64_t>(), v[1].get<int64_t>(), v[2].get<int>()});
                if (!q.from.empty() && !q.to.empty() && q.from != q.to) s.polish.push_back(std::move(q));
            }
            if (!s.recipe.empty()) p.song = std::move(s);
        }
        out = std::move(p);
        return true;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Proyecto: %s\n", e.what());
        error = "El archivo está dañado";
        return false;
    }
}

fs::path createProjectFolder(const fs::path& parentDir, const std::string& name, std::string& error) {
    std::string safe = sanitizeFileName(name);
    fs::path dir = uniquePath(parentDir / pathFromUtf8(safe));
    std::error_code ec;
    for (const char* sub : kSubfolders) {
        fs::create_directories(dir / pathFromUtf8(sub), ec);
        if (ec) {
            error = "No se pudo crear la carpeta del proyecto: " + ec.message();
            return {};
        }
    }
    return dir / pathFromUtf8(pathToUtf8(dir.filename()) + ".surge");
}

int consolidateMedia(MediaPool& pool, const fs::path& projectDir, std::string& error) {
    int copied = 0;
    const fs::path dest = projectDir / "Audio" / "Originals";
    std::error_code ec;
    fs::create_directories(dest, ec);
    const fs::path canonDir = fs::weakly_canonical(projectDir, ec);
    for (auto& [id, m] : pool.items()) {
        if (m->missing || m->pendingWrite || m->path.empty()) continue;
        fs::path src = pathFromUtf8(m->path);
        fs::path canonSrc = fs::weakly_canonical(src, ec);
        std::string rel = relativeGeneric(canonSrc, canonDir);
        if (!rel.empty() && rel.rfind("..", 0) != 0) continue;  // ya esta dentro del proyecto
        fs::path target = uniquePath(dest / src.filename());
        fs::copy_file(src, target, fs::copy_options::none, ec);
        if (ec) {
            error = "No se pudo copiar " + m->name + ": " + ec.message();
            continue;
        }
        m->path = pathToUtf8(target);
        ++copied;
    }
    return copied;
}

bool saveProjectFile(const fs::path& file, const Project& p, const MediaPool& pool, std::string& error,
                     int keepBackups) {
    const fs::path dir = file.parent_path();
    std::error_code ec;
    if (fs::exists(file, ec)) {
        fs::path backups = dir / "Backups";
        fs::create_directories(backups, ec);
        fs::path b = uniquePath(backups / pathFromUtf8(pathToUtf8(file.stem()) + "_" + timestampForFilename() + ".surge"));
        fs::copy_file(file, b, fs::copy_options::none, ec);
        // Rotacion: conservar solo las 'keepBackups' mas recientes.
        std::vector<fs::directory_entry> list;
        for (auto& e : fs::directory_iterator(backups, ec))
            if (e.path().extension() == ".surge") list.push_back(e);
        std::sort(list.begin(), list.end(), [](auto& a, auto& b) {
            std::error_code e1;
            return a.last_write_time(e1) < b.last_write_time(e1);
        });
        while (int(list.size()) > keepBackups) {
            fs::remove(list.front().path(), ec);
            list.erase(list.begin());
        }
    }
    std::string text = serializeProject(p, pool, dir);
    return writeFileAtomic(file, text, error);
}

bool loadProjectFile(const fs::path& file, Project& out, std::vector<MediaRef>& media, std::string& error, bool* damaged) {
    if (damaged) *damaged = false;  // si no se deja leer ahora, no se sabe
    std::string text;
    if (!readFileToString(file, text, error)) return false;
    return deserializeProject(text, file.parent_path(), out, media, error, damaged);
}

fs::path lastGoodBackup(const fs::path& file) {
    std::error_code ec;
    const std::string mine = pathToUtf8(file.stem()) + "_";
    std::vector<std::pair<fs::file_time_type, fs::path>> all;
    for (const auto& e : fs::directory_iterator(file.parent_path() / "Backups", ec))
        if (e.path().extension() == ".surge" && pathToUtf8(e.path().filename()).rfind(mine, 0) == 0) all.emplace_back(e.last_write_time(ec), e.path());
    std::sort(all.rbegin(), all.rend());
    for (const auto& [when, path] : all) {
        Project p;
        std::vector<MediaRef> media;
        std::string text, error;
        if (readFileToString(path, text, error) && deserializeProject(text, file.parent_path(), p, media, error)) return path;
    }
    return {};
}

}  // namespace surge

// ---------------------------------------------------------------------------
// Preajustes del usuario
// ---------------------------------------------------------------------------

namespace surge {

fs::path presetsDirectory() { return configDirectory() / "Preajustes"; }

static std::string presetFileStem(const std::string& name, bool chain, const std::string& typeKey) {
    std::string s;
    for (unsigned char c : name) {
        if (std::isalnum(c) || c == ' ' || c == '-' || c == '_' || c >= 0x80) s += char(c);
        else s += '_';
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '.')) s.pop_back();
    if (s.size() > 80) s.resize(80);
    return (chain ? std::string("cadena - ") : typeKey + " - ") + s;
}

static bool writePreset(const fs::path& dir, const std::string& name, bool chain, const std::vector<Effect>& fx,
                        std::string& error) {
    std::string n = name;
    while (!n.empty() && n.front() == ' ') n.erase(n.begin());
    while (!n.empty() && n.back() == ' ') n.pop_back();
    if (n.empty()) {
        error = "Escribe un nombre para el preajuste";
        return false;
    }
    if (fx.empty()) {
        error = "No hay ningún efecto que guardar";
        return false;
    }
    std::vector<Effect> clean = fx;
    for (Effect& e : clean) e.sidechain.clear();  // el sidechain apunta a una pista de este proyecto
    json j = {{"format", "surge-preset"}, {"version", 1}, {"name", n}, {"kind", chain ? "chain" : "effect"},
              {"effects", effectsToJson(clean)}};
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path file = dir / pathFromUtf8(presetFileStem(n, chain, fxInfo(fx[0].type).key) + ".surgepreset");
    return writeFileAtomic(file, j.dump(2, ' ', false, nlohmann::json::error_handler_t::replace), error);
}

bool saveEffectPreset(const fs::path& dir, const std::string& name, const Effect& e, std::string& error) {
    return writePreset(dir, name, false, {e}, error);
}

bool saveChainPreset(const fs::path& dir, const std::string& name, const std::vector<Effect>& chain, std::string& error) {
    return writePreset(dir, name, true, chain, error);
}

bool loadPreset(const fs::path& file, PresetEntry& info, std::vector<Effect>& effects, std::string& error) {
    std::string text;
    if (!readFileToString(file, text, error)) return false;
    json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object() || j.value("format", "") != "surge-preset") {
        error = "No es un preajuste de SURGE STUDIO AI";
        return false;
    }
    effects = effectsFromJson(j.value("effects", json::array()));
    if (effects.empty()) {
        error = "El preajuste no tiene efectos que esta versión conozca";
        return false;
    }
    for (Effect& e : effects) {
        e.id = newId();
        e.sidechain.clear();
    }
    info.name = j.value("name", pathToUtf8(file.stem()));
    info.path = file;
    info.chain = j.value("kind", "") == "chain";
    info.type = effects[0].type;
    info.pluginUid = effects[0].type == FxType::Plugin ? effects[0].plugin.uid : std::string();
    return true;
}

std::vector<PresetEntry> listPresets(const fs::path& dir) {
    std::vector<PresetEntry> out;
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return out;
    for (const auto& de : fs::directory_iterator(dir, ec)) {
        if (!de.is_regular_file(ec) || de.path().extension() != ".surgepreset") continue;
        PresetEntry e;
        std::vector<Effect> fx;
        std::string err;
        if (loadPreset(de.path(), e, fx, err)) out.push_back(std::move(e));
    }
    std::sort(out.begin(), out.end(), [](const PresetEntry& a, const PresetEntry& b) {
        return a.chain != b.chain ? !a.chain : a.name < b.name;
    });
    return out;
}

bool deletePreset(const fs::path& file, std::string& error) {
    std::error_code ec;
    if (file.extension() != ".surgepreset" || !fs::remove(file, ec)) {
        error = "No se pudo borrar el preajuste";
        return false;
    }
    return true;
}

bool applyEffectPreset(Effect& target, const Effect& preset) {
    if (target.type != preset.type) return false;
    if (target.type == FxType::Plugin) {
        if (target.plugin.uid != preset.plugin.uid) return false;
        target.plugin.state = preset.plugin.state;
    }
    target.params = preset.params;
    target.enabled = preset.enabled;
    return true;
}

}  // namespace surge
