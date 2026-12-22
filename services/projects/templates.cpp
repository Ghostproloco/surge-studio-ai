#include "services/projects/templates.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#include "dsp/effects/fx_params.h"

namespace surge::templates {

namespace {

const Info kInfo[] = {
    {"voz", "Voz sobre un beat",
     "Beat, voz principal, dobles y adlibs con su cadena vocal, y buses de reverb y delay con envios"},
    {"beat", "Beat desde cero", "SURGE Drums, bajo, acordes y melodia (instrumentos SURGE) y un bus de reverb"},
    {"stems", "Mezclar stems", "Voz, bateria, bajo y otros; la musica sale por un bus y la voz tiene reverb"},
    {"podcast", "Podcast o locucion", "Dos voces con cadena vocal y una pista de musica de fondo baja"},
};

std::string fold(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == 0xC3 && i + 1 < s.size()) {  // vocales con tilde y enye en UTF-8
            unsigned char d = static_cast<unsigned char>(s[++i]);
            const char* from = "\xA1\xA9\xAD\xB3\xBA\x81\x89\x8D\x93\x9A\xB1\x91\xBC\x9C";
            const char* to = "aeiouaeiounnuu";
            const char* f = std::strchr(from, char(d));
            o += f ? to[f - from] : '?';
            continue;
        }
        o += char(std::tolower(c));
    }
    return o;
}

Track& vocal(Project& p, const char* name, TrackRole role, float volDb, float pan) {
    Track& t = edit::addTrack(p, name, role);
    edit::addVocalChain(t.inserts);
    t.volumeDb = volDb;
    t.pan = pan;
    return t;
}

std::string fxBus(Project& p, const char* name, FxType type, uint32_t color) {
    std::string id = edit::addBus(p, name);
    Bus* b = p.findBus(id);
    if (!b) return {};
    edit::addEffect(b->inserts, type);
    if (type == FxType::Reverb) b->inserts.back().params[fxp::RevMix] = 100;
    if (type == FxType::Delay) b->inserts.back().params[fxp::DlyMix] = 100;
    b->color = color;
    return id;
}

}  // namespace

Info info(Kind k) {
    const int i = std::clamp(int(k), 0, int(Kind::Count) - 1);
    return kInfo[i];
}

bool fromKey(const std::string& key, Kind& out) {
    const std::string f = fold(key);
    for (int i = 0; i < int(Kind::Count); ++i)
        if (f == kInfo[i].key || f == fold(kInfo[i].name)) {
            out = Kind(i);
            return true;
        }
    return false;
}

std::string apply(Project& p, Kind k) {
    std::string select;
    switch (k) {
        case Kind::VocalOverBeat: {
            Track& beat = edit::addTrack(p, "Beat", TrackRole::Instrumental);
            beat.volumeDb = -3.0f;
            const std::string voz = vocal(p, "Voz", TrackRole::LeadVocal, 0.0f, 0.0f).id;
            const std::string dob = vocal(p, "Dobles", TrackRole::Doubles, -6.0f, 0.0f).id;
            const std::string adl = vocal(p, "Adlibs", TrackRole::Adlibs, -8.0f, 0.25f).id;
            const std::string rev = fxBus(p, "Reverb voz", FxType::Reverb, 0x2EC4B6);
            const std::string dly = fxBus(p, "Delay voz", FxType::Delay, 0xF28C38);
            edit::setSend(p, voz, rev, -16.0f, false);
            edit::setSend(p, voz, dly, -20.0f, false);
            edit::setSend(p, dob, rev, -14.0f, false);
            edit::setSend(p, adl, rev, -12.0f, false);
            edit::setSend(p, adl, dly, -14.0f, false);
            select = voz;
            break;
        }
        case Kind::BeatFromScratch: {
            const std::string drums = edit::addInstrumentTrack(p, "Bateria", InstrumentType::Drums).id;
            // Mismos nombres, sonidos y colores que las partes de Composicion, que las reutiliza.
            Track& bass = edit::addInstrumentTrack(p, "Bajo", InstrumentType::Synth);
            bass.role = TrackRole::Bass;
            bass.color = 0x60A5FA;
            bass.instrument.params = synthPreset("bass");
            const std::string bassId = bass.id;
            const std::string keys = edit::addInstrumentTrack(p, "Acordes", InstrumentType::Synth).id;
            const std::string lead = edit::addInstrumentTrack(p, "Melodia", InstrumentType::Synth).id;
            if (Track* t = p.findTrack(keys)) {
                t->volumeDb = -6.0f;
                t->instrument.params = synthPreset("pad");
            }
            if (Track* t = p.findTrack(lead)) {
                t->volumeDb = -4.0f;
                t->color = 0xC084FC;
                t->instrument.params = synthPreset("lead");
            }
            const std::string rev = fxBus(p, "Reverb", FxType::Reverb, 0x2EC4B6);
            edit::setSend(p, keys, rev, -14.0f, false);
            edit::setSend(p, lead, rev, -12.0f, false);
            (void)bassId;
            select = drums;
            break;
        }
        case Kind::StemsMix: {
            const std::string voz = vocal(p, "Voz", TrackRole::LeadVocal, 0.0f, 0.0f).id;
            const std::string dr = edit::addTrack(p, "Bateria", TrackRole::Drums).id;
            const std::string ba = edit::addTrack(p, "Bajo", TrackRole::Bass).id;
            const std::string ot = edit::addTrack(p, "Otros", TrackRole::Instrumental).id;
            const std::string mus = edit::addBus(p, "Musica");
            for (const std::string& id : {dr, ba, ot}) edit::setTrackOutput(p, id, mus);
            const std::string rev = fxBus(p, "Reverb voz", FxType::Reverb, 0x2EC4B6);
            edit::setSend(p, voz, rev, -16.0f, false);
            select = voz;
            break;
        }
        case Kind::Podcast: {
            select = vocal(p, "Voz 1", TrackRole::LeadVocal, 0.0f, 0.0f).id;
            vocal(p, "Voz 2", TrackRole::SecondVocal, 0.0f, 0.0f);
            edit::addTrack(p, "Musica de fondo", TrackRole::Instrumental).volumeDb = -18.0f;
            break;
        }
        case Kind::Count: break;
    }
    return select;
}

std::string relativeAge(int64_t s) {
    if (s < 60) return "hace un momento";
    if (s < 3600) return "hace " + std::to_string(s / 60) + " min";
    if (s < 86400) return "hace " + std::to_string(s / 3600) + " h";
    const int64_t d = s / 86400;
    if (d < 2) return "ayer";
    if (d < 14) return "hace " + std::to_string(d) + " dias";
    if (d < 60) return "hace " + std::to_string(d / 7) + " semanas";
    if (d < 365) return "hace " + std::to_string(d / 30) + " meses";
    return "hace mas de un ano";
}

}  // namespace surge::templates
