// La canción en texto, para guardarla en el proyecto: tal cual está, no solo la petición, porque puede llevar notas
// cambiadas a mano y líneas ya cantadas.
#include <algorithm>
#include <cmath>
#include <map>

#include "services/song/song_internal.h"

namespace surge::song {

namespace {

using nlohmann::json;
constexpr int kVersion = 1;

json syllablesOut(const std::vector<Syllable>& v) {
    json out = json::array();
    for (const Syllable& s : v) {
        std::string phones;
        for (const std::string& p : s.phones) phones += (phones.empty() ? "" : " ") + p;
        const int flags = (s.stress ? 1 : 0) | (s.joined ? 2 : 0) | (s.wordEnd ? 4 : 0) | (s.pause ? 8 : 0) | (s.stretch ? 16 : 0);
        out.push_back(json::array({s.text, phones, s.word, flags, int(std::lround(s.weight * 1000.0f)), s.core}));
    }
    return out;
}
std::vector<Syllable> syllablesIn(const json& j) {
    std::vector<Syllable> out;
    for (const json& x : j) {
        Syllable s;
        s.text = x.at(0).get<std::string>();
        const std::string phones = x.at(1).get<std::string>();
        for (size_t i = 0; i < phones.size();) {
            const size_t e = std::min(phones.find(' ', i), phones.size());
            if (e > i) s.phones.push_back(phones.substr(i, e - i));
            i = e + 1;
        }
        s.word = x.at(2).get<int>();
        const int f = x.at(3).get<int>();
        s.stress = f & 1, s.joined = f & 2, s.wordEnd = f & 4, s.pause = f & 8, s.stretch = f & 16;
        s.weight = float(x.at(4).get<int>()) / 1000.0f;
        s.core = std::clamp(x.at(5).get<int>(), 0, std::max(0, int(s.phones.size()) - 1));
        out.push_back(std::move(s));
    }
    return out;
}

json lineOut(const Line& l) {
    json j = {{"t", l.text}, {"w", l.words}, {"s", syllablesOut(l.syllables)}, {"m", l.metric}, {"e", l.ending}, {"r", l.rhyme}, {"a", l.assonance}, {"c", std::string(1, l.scheme)}, {"n", l.source}};
    const int flags = (l.question ? 1 : 0) | (l.background ? 2 : 0) | (l.stanzaEnd ? 4 : 0);
    if (flags) j["f"] = flags;
    if (!l.asides.empty()) {
        json as = json::array();
        for (const Aside& a : l.asides) as.push_back({{"after", a.after}, {"t", a.text}, {"s", syllablesOut(a.syllables)}});
        j["asides"] = as;
    }
    return j;
}
Line lineIn(const json& j) {
    Line l;
    l.text = j.value("t", "");
    l.words = j.value("w", std::vector<std::string>());
    l.syllables = syllablesIn(j.value("s", json::array()));
    l.metric = j.value("m", 0);
    l.ending = std::clamp(j.value("e", 1), 0, 2);
    l.rhyme = j.value("r", "");
    l.assonance = j.value("a", "");
    const std::string c = j.value("c", "-");
    l.scheme = c.empty() ? '-' : c[0];
    l.source = j.value("n", 0);
    const int f = j.value("f", 0);
    l.question = f & 1, l.background = f & 2, l.stanzaEnd = f & 4;
    for (const json& x : j.value("asides", json::array())) l.asides.push_back({x.value("after", -1), x.value("t", ""), syllablesIn(x.value("s", json::array()))});
    return l;
}

json requestOut(const SongRequest& r) {
    json j = {{"lyrics", r.lyrics}, {"beat", beat::requestToText(r.beat)}, {"accent", accentKey(r.accent)}, {"verse", deliveryKey(r.verse)}, {"chorus", deliveryKey(r.chorus)},
            {"voice", json::array({r.voice.low, r.voice.mid, r.voice.high})}, {"seeds", json::array({r.seeds.rhythm, r.seeds.melody, r.seeds.parts})}, {"transpose", r.transpose},
            {"pace", r.pace}, {"doubles", r.doubles}, {"harmonies", r.harmonies}, {"adlibs", r.adlibs}, {"tune", r.tune}, {"repeat", r.repeatChorus}};
    if (r.singer.known() || r.singer.flow.known()) j["singer"] = voice::habitsToJson(r.singer);
    if (!r.ownWay) j["own_way"] = false;
    if (!r.ownFlow) j["own_flow"] = false;
    if (r.heldVerse != Delivery::Auto) j["held_verse"] = deliveryKey(r.heldVerse);
    if (r.heldChorus != Delivery::Auto) j["held_chorus"] = deliveryKey(r.heldChorus);
    return j;
}
bool requestIn(const json& j, SongRequest& r) {
    r.lyrics = j.value("lyrics", "");
    if (!beat::requestFromText(j.value("beat", ""), r.beat)) return false;
    r.accent = j.value("accent", "") == accentKey(Accent::Spain) ? Accent::Spain : Accent::Latin;
    deliveryFromKey(j.value("verse", ""), r.verse);
    deliveryFromKey(j.value("chorus", ""), r.chorus);
    const json v = j.value("voice", json::array()), s = j.value("seeds", json::array());
    if (v.size() == 3) r.voice.low = v[0].get<double>(), r.voice.mid = v[1].get<double>(), r.voice.high = v[2].get<double>();
    if (s.size() == 3) r.seeds = {s[0].get<uint32_t>(), s[1].get<uint32_t>(), s[2].get<uint32_t>()};
    r.transpose = std::clamp(j.value("transpose", 0), -SongRequest::kMaxTranspose, SongRequest::kMaxTranspose);
    r.pace = std::clamp(j.value("pace", 0), -1, 1);
    const auto level = [&](const char* k) { return std::clamp(j.value(k, -1), -1, 2); };
    r.doubles = level("doubles"), r.harmonies = level("harmonies"), r.adlibs = level("adlibs");
    r.tune = std::clamp(j.value("tune", -1.0f), -1.0f, 1.0f);
    r.repeatChorus = std::clamp(j.value("repeat", -1), -1, 1);
    r.singer = voice::habitsFrom(j.value("singer", json()));
    r.ownWay = j.value("own_way", true);
    r.ownFlow = j.value("own_flow", true);
    deliveryFromKey(j.value("held_verse", ""), r.heldVerse);
    deliveryFromKey(j.value("held_chorus", ""), r.heldChorus);
    return true;
}

// Una línea cantada, sin su letra.
json sungOut(const SungLine& l) {
    json notes = json::array();
    for (const auto& syl : l.notes) {
        json v = json::array();
        for (const SungNote& n : syl)
            for (int x : {n.start, n.length, n.pitch, n.velocity}) v.push_back(x);
        notes.push_back(std::move(v));
    }
    json x = {{"id", l.id}, {"in", l.section}, {"at", json::array({l.from, l.to})}, {"notes", std::move(notes)}, {"how", deliveryKey(l.delivery)}, {"tune", l.tune}};
    if (l.seed) x["seed"] = l.seed;
    if (l.take) x["take"] = l.take;
    if (l.triplet) x["triplet"] = true;
    if (l.edited) x["edited"] = true;
    if (!l.sung.empty()) x["sung"] = l.sung;
    return x;
}
// 'least': desde qué pulso. En una estrofa suelta, la primera sílaba puede ir por delante de su principio.
void notesIn(const json& y, SungLine& l, int least = 0) {
    for (const json& v : y.at("notes")) {
        std::vector<SungNote>& syl = l.notes.emplace_back();
        for (size_t i = 0; i + 3 < v.size(); i += 4)
            syl.push_back({std::max(least, v[i].get<int>()), std::max(1, v[i + 1].get<int>()), std::clamp(v[i + 2].get<int>(), 0, 127), std::clamp(v[i + 3].get<int>(), 1, 127)});
    }
}
SungLine sungIn(const json& y) {
    SungLine l;
    l.id = y.at("id").get<std::string>();
    l.section = y.at("in").get<int>();
    l.from = y.at("at").at(0).get<int>();
    l.to = y.at("at").at(1).get<int>();
    deliveryFromKey(y.value("how", ""), l.delivery);
    l.tune = y.value("tune", -1);
    l.seed = y.value("seed", 0u);
    l.take = std::max(0, y.value("take", 0));
    l.triplet = y.value("triplet", false);
    l.edited = y.value("edited", false);
    l.sung = y.value("sung", "");
    return l;
}
json chordsOut(const std::vector<Chord>& v, const std::vector<int>& ticks) {
    json out = json::array();
    for (size_t i = 0; i < v.size(); ++i) out.push_back(json::array({v[i].root, int(v[i].quality), v[i].bass, ticks[i]}));
    return out;
}
void chordsIn(const json& j, std::vector<Chord>& v, std::vector<int>& ticks) {
    for (const json& c : j) {
        v.push_back({((c.at(0).get<int>() % 12) + 12) % 12, compose::Quality(std::clamp(c.at(1).get<int>(), 0, int(compose::Quality::Count) - 1)), std::clamp(c.at(2).get<int>(), -1, 11)});
        ticks.push_back(std::max(1, c.at(3).get<int>()));
    }
}
pitch::Scale scaleIn(const json& j) { return pitch::Scale(std::clamp(j.value("scale", 0), 0, int(pitch::Scale::Count) - 1)); }

// Lo que se ha quitado de la canción y dónde está guardado.
json goneOut(const std::vector<GoneVerse>& v) {
    json out = json::array();
    for (const GoneVerse& g : v) {
        json lines = json::array();
        for (const SungLine& l : g.lines) lines.push_back(sungOut(l)), lines.back()["line"] = lineOut(l.line);
        out.push_back({{"kind", int(g.kind)}, {"bars", g.bars}, {"key", g.key}, {"scale", int(g.scale)}, {"chords", chordsOut(g.chords, g.chordTicks)}, {"lines", std::move(lines)}});
    }
    return out;
}
void goneIn(const json& j, std::vector<GoneVerse>& v) {
    for (const json& x : j) {
        GoneVerse g;
        g.kind = SectionKind(std::clamp(x.value("kind", 0), 0, int(SectionKind::Count) - 1));
        g.bars = std::clamp(x.value("bars", 8), 1, 256);
        g.key = ((x.value("key", 0) % 12) + 12) % 12;
        g.scale = scaleIn(x);
        chordsIn(x.at("chords"), g.chords, g.chordTicks);
        for (const json& y : x.at("lines")) {
            SungLine l = sungIn(y);
            l.line = lineIn(y.at("line"));
            notesIn(y, l, INT32_MIN);
            if (!l.notes.empty() && l.notes.size() == l.line.syllables.size()) g.lines.push_back(std::move(l));
        }
        if (!g.lines.empty() && !g.chords.empty()) v.push_back(std::move(g));
    }
}
json keptOut(const std::vector<KeptVoice>& v) {
    json out = json::array();
    for (const KeptVoice& k : v) {
        json x = {{"part", k.part}, {"track", k.track}, {"media", k.media}, {"of", json::array({k.from, k.to})}};
        if (k.words.empty()) x["at"] = k.at;
        else x["words"] = k.words, x["tune"] = k.tune;
        out.push_back(std::move(x));
    }
    return out;
}

}  // namespace

std::string songToText(const Song& s) {
    json j = {{"v", kVersion}, {"request", requestOut(s.request)}, {"beat", beat::requestToText(s.beat)}, {"title", s.title}, {"bpm", s.bpm}, {"meter", json::array({s.num, s.den})},
              {"key", s.key}, {"scale", int(s.scale)}, {"range", json::array({s.low, s.high})}, {"sungBy", s.sungBy},
              {"style", json::array({s.style.glide, s.style.vibrato, s.style.tune, s.style.energy, s.style.breath, s.style.loose})}};
    json sections = json::array(), parts = json::array(), notices = json::array();
    for (const SongSection& x : s.sections) sections.push_back(json::array({int(x.kind), x.name, x.firstBar, x.bars, x.lyric}));
    std::map<std::string, const SungLine*> lead;   // los coros dicen lo mismo: no se repite su texto
    for (const VoicePart& p : s.parts) {
        json lines = json::array();
        for (const SungLine& l : p.lines) {
            json x = sungOut(l);
            const auto it = lead.find(l.id);
            Line bare = it != lead.end() ? it->second->line : Line{};
            bare.asides.clear();
            if (it == lead.end() || !(bare == l.line)) x["line"] = lineOut(l.line);
            lines.push_back(std::move(x));
            if (p.role == VoiceRole::Lead) lead.emplace(l.id, &l);
        }
        parts.push_back({{"id", p.id}, {"name", p.name}, {"role", int(p.role)}, {"mix", json::array({p.volumeDb, p.pan})}, {"lines", std::move(lines)}});
        if (!p.mix.empty()) parts.back()["placed"] = p.mix;
    }
    for (const Notice& n : s.notices) notices.push_back(json::array({int(n.kind), n.source, n.text, n.word, n.fix}));
    j["chords"] = chordsOut(s.chords, s.chordTicks), j["sections"] = std::move(sections), j["parts"] = std::move(parts), j["notices"] = std::move(notices);
    if (!s.sungOwn.empty()) j["sungOwn"] = s.sungOwn;
    if (!s.gone.empty()) j["gone"] = goneOut(s.gone);
    if (!s.kept.empty()) j["kept"] = keptOut(s.kept);
    for (const VoiceCut& c : s.cuts) j["cuts"].push_back(json::array({c.media, c.at, c.to}));
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

bool songFromText(const std::string& text, Song& out) {
    try {
        const json j = json::parse(text);
        if (!j.is_object() || j.value("v", 0) < 1 || j.value("v", 0) > kVersion) return false;
        Song s;
        if (!requestIn(j.at("request"), s.request) || !beat::requestFromText(j.value("beat", ""), s.beat)) return false;
        s.title = j.value("title", "");
        s.bpm = j.at("bpm").get<double>();
        s.num = j.at("meter").at(0).get<int>();
        s.den = j.at("meter").at(1).get<int>();
        if (!(s.bpm >= 20 && s.bpm <= 999) || s.num < 1 || s.num > 16 || (s.den != 2 && s.den != 4 && s.den != 8)) return false;
        s.key = ((j.value("key", 0) % 12) + 12) % 12;
        s.scale = scaleIn(j);
        s.low = std::clamp(j.at("range").at(0).get<int>(), 0, 127);
        s.high = std::clamp(j.at("range").at(1).get<int>(), 0, 127);
        s.sungBy = j.value("sungBy", "");
        if (j.contains("sungOwn") && j["sungOwn"].is_array())
            for (const json& x : j["sungOwn"])
                if (x.is_string() && s.sungOwn.size() < 64) s.sungOwn.insert(x.get<std::string>().substr(0, 16));
        const json& st = j.at("style");
        float* to[] = {&s.style.glide, &s.style.vibrato, &s.style.tune, &s.style.energy, &s.style.breath, &s.style.loose};
        for (size_t i = 0; i < 6; ++i) *to[i] = std::clamp(st.at(i).get<float>(), 0.0f, 1.0f);
        chordsIn(j.at("chords"), s.chords, s.chordTicks);
        if (s.chords.empty()) return false;
        for (const json& x : j.at("sections"))
            s.sections.push_back({SectionKind(std::clamp(x.at(0).get<int>(), 0, int(SectionKind::Count) - 1)), x.at(1).get<std::string>(), std::max(0, x.at(2).get<int>()), std::clamp(x.at(3).get<int>(), 1, 256), x.at(4).get<int>()});
        std::map<std::string, Line> lead;
        for (const json& x : j.at("parts")) {
            VoicePart p;
            p.id = x.at("id").get<std::string>();
            p.name = x.value("name", "");
            p.role = VoiceRole(std::clamp(x.value("role", 0), 0, int(VoiceRole::Count) - 1));
            p.volumeDb = x.at("mix").at(0).get<float>();
            p.pan = std::clamp(x.at("mix").at(1).get<float>(), -1.0f, 1.0f);
            p.mix = x.value("placed", "");
            for (const json& y : x.at("lines")) {
                SungLine l = sungIn(y);
                if (l.section < 0 || size_t(l.section) >= s.sections.size()) return false;
                if (y.contains("line")) l.line = lineIn(y.at("line"));
                else if (const auto it = lead.find(l.id); it != lead.end()) l.line = it->second;
                else return false;
                notesIn(y, l);
                if (!l.notes.empty() && l.notes.size() != l.line.syllables.size()) return false;
                if (p.role == VoiceRole::Lead) {
                    Line bare = l.line;
                    bare.asides.clear();
                    lead.emplace(l.id, std::move(bare));
                }
                p.lines.push_back(std::move(l));
            }
            s.parts.push_back(std::move(p));
        }
        if (s.parts.empty() || s.sections.empty()) return false;
        for (const json& n : j.value("notices", json::array()))
            s.notices.push_back({NoticeKind(std::clamp(n.at(0).get<int>(), 0, int(NoticeKind::Accents))), n.at(1).get<int>(), n.at(2).get<std::string>(), n.at(3).get<std::string>(), n.at(4).get<std::string>()});
        goneIn(j.value("gone", json::array()), s.gone);
        for (const json& x : j.value("kept", json::array()))
            s.kept.push_back({x.value("words", ""), x.value("part", ""), x.value("track", ""), x.value("media", ""), x.at("of").at(0).get<int64_t>(), x.at("of").at(1).get<int64_t>(), x.value("at", 0), x.value("tune", std::vector<int>())});
        for (const json& x : j.value("cuts", json::array())) s.cuts.push_back({x.at(0).get<std::string>(), x.at(1).get<int64_t>(), x.at(2).get<int64_t>()});
        s.ok = true;
        out = std::move(s);
        return true;
    } catch (const std::exception&) {
        return false;   // de otra versión o dañado: el proyecto se abre igual, solo se pierde poder cambiar la canción
    }
}

}  // namespace surge::song
