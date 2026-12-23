// De las medidas a lo que se le dice a la persona: qué pasa, por qué importa y con qué se arregla. Los umbrales se eligieron con canciones sanas y con
// las mismas canciones estropeadas a propósito (tests/unit/test_producer_ear.cpp): que se encuentre cada fallo y que en una sana no se invente ninguno.
#include <algorithm>
#include <cmath>

#include "dsp/effects/fx_params.h"
#include "dsp/pitch/pitch.h"
#include "services/producer/ear.h"
#include "services/producer/mix_moves.h"
#include "services/producer/language_internal.h"
#include "services/song/song.h"

namespace surge::ear {
namespace {

using lang::decibels;
using lang::inQuotes;
using lang::number;
using lang::spoken;

std::string joined(const std::vector<std::string>& v) {
    std::string s;
    for (size_t i = 0; i < v.size(); ++i) s += (i == 0 ? "" : i + 1 == v.size() ? " y " : ", ") + v[i];
    return s;
}
std::string positive(double db) { return spoken(std::fabs(db)) + " dB"; }
double half(double v) { return std::round(v * 2) / 2; }
// Lo que se anula al juntar los dos lados. Algo puesto a un lado, o muy abierto, se queda en la mitad (3 dB), y eso es normal: cuenta
// lo que pasa de ahí, rato a rato. En la suma de toda la canción, un beat que se anula entero bajo una voz se queda en esos mismos 3 dB.
struct Cancel {
    double much = 0, db = 0, often = 0;   // de toda la energía, la que se anula; lo que baja en esos ratos; y qué parte de la canción son
};
Cancel cancelled(const Heard& h) {
    double all = 0, gone = 0, both = 0, one = 0;
    int on = 0, bad = 0;
    for (size_t i = 0; i < std::min(h.power.size(), h.mono.size()); ++i) {
        const double p = double(h.power[i]), m = double(h.mono[i]);
        all += p, on += p > 1e-7;
        if (m > 0.4 * p) continue;
        gone += p / 2 - m, both += p, one += m, bad += p > 1e-7;
    }
    if (gone <= 0) return {};
    return {gone / all, 10 * std::log10(both / std::max(one, both * 1e-3)), double(bad) / std::max(1, on)};
}
int percent(double v) { return int(std::lround(v * 100)); }
constexpr double kBassOnPhone = -24;   // por debajo, el bajo no se nota: un 808 limpio se queda en -38 dB y uno saturado, en -19

// Los efectos por los que pasa una pista: los suyos y los del bus por el que sale.
std::vector<const Effect*> chainOf(const Project& p, const Track& t) {
    std::vector<const Effect*> v;
    for (const Effect& e : t.inserts) v.push_back(&e);
    for (const Bus* b = p.findBus(t.outputBus); b && v.size() < 64; b = p.findBus(b->outputBus))
        for (const Effect& e : b->inserts) v.push_back(&e);
    return v;
}
bool has(const Project& p, const Track& t, FxType type) {
    const auto v = chainOf(p, t);
    return std::any_of(v.begin(), v.end(), [&](const Effect* e) { return e->type == type && e->enabled; });
}
bool named(const std::string& part, std::initializer_list<const char*> names) {
    const std::string n = producerNormalize(part);
    return std::any_of(names.begin(), names.end(), [&](const char* x) { return n.rfind(x, 0) == 0; });
}

// Dónde empieza y acaba lo que suena, y los ratos en silencio de en medio.
struct Edges {
    double first = 0, last = 0;
    std::vector<Moment> gaps;
};
Edges edges(const std::vector<float>& power) {
    Edges e;
    if (power.empty()) return e;
    const float floor = std::max(*std::max_element(power.begin(), power.end()) * 1e-5f, 1e-9f);
    const auto on = [&](size_t i) { return power[i] >= floor; };
    size_t a = 0, z = power.size();
    while (a < z && !on(a)) ++a;
    while (z > a && !on(z - 1)) --z;
    e.first = double(a) / 10, e.last = double(z) / 10;
    for (size_t i = a, from = a; i < z; ++i) {
        if (on(i)) from = i + 1;
        else if (i + 1 == z || on(i + 1)) {
            if (i + 1 - from >= 25) e.gaps.push_back({double(from) / 10, double(i + 1) / 10});
        }
    }
    return e;
}

}  // namespace

Opinion judge(const Project& p, const Song& s, const std::map<std::string, vocal::Report>& takes, const std::vector<Part>& parts) {
    Opinion o;
    const auto add = [&](Level level, double weight, const std::string& code, std::string title, std::string why, std::vector<ProducerStep> steps = {}, std::vector<Moment> where = {},
                         const std::string& track = {}) {
        if (where.size() > 6) where.resize(6);
        std::string fix;
        for (const ProducerStep& x : steps)
            if (fix.empty()) fix = x.text;
        o.findings.push_back({code, level, std::move(title), std::move(why), std::move(where), std::move(steps), std::move(fix), weight, track});
    };
    const auto on = [](const std::string& track, ProducerStep step) { return std::vector<ProducerStep>{{"track.select", track, ""}, std::move(step)}; };

    // ---- Lo que no deja oír la canción ----
    std::vector<std::string> solos;
    std::vector<ProducerStep> unsolo, unmute;
    for (const Track& t : p.tracks) {
        if (t.solo && !t.clips.empty()) solos.push_back(inQuotes(t.name)), unsolo.insert(unsolo.end(), {{"track.select", t.id, ""}, {"track.solo", "off", "Quitar el solo de " + inQuotes(t.name)}});
        if (t.mute && !t.clips.empty()) unmute.insert(unmute.end(), {{"track.select", t.id, ""}, {"track.mute", "off", "Que suene " + inQuotes(t.name)}});
    }
    if (s.level.silent) {
        o.verdict = "No se oye nada.";
        add(Level::Bad, 100, "silent", "No suena nada", unmute.empty() ? "Las pistas están vacías o con el volumen a cero." : "Las pistas están calladas.", unmute);
        if (unmute.size() > 2) o.findings.back().fix = "Que suenen todas";
        return o;
    }
    o.lufs = s.level.integratedLufs;
    o.peakDb = s.level.samplePeakDb;
    if (!solos.empty()) {
        add(Level::Warn, 97, "solo", "Solo se oye " + joined(solos), "Está en solo: si la exportas así, sale sin lo demás. Yo la he escuchado entera.", unsolo);
        o.findings.back().fix = "Quitar el solo";
    }
    if (o.peakDb > 0.0)
        add(Level::Bad, 95, "over", "Se pasa del tope", "Llega a " + decibels(o.peakDb) + ": al exportarla sonaría rota.",
            {{"mixer.master_volume", number(double(p.masterVolumeDb) - o.peakDb - 1), "Bajar el volumen general " + positive(o.peakDb + 1)}});
    else if (std::none_of(takes.begin(), takes.end(), [](const auto& t) { return t.second.ok && t.second.clipEvents > 2; })) o.good.push_back("no se rompe");

    // ---- La voz ----
    // En una canción desde la letra, un sinte toca la melodía para seguirla al grabar. Con la voz puesta sobra, y tapa justo lo que se canta.
    std::vector<Moment> guide;
    if (s.sung)
        for (const auto& [from, to] : song::guideOver(p))
            if (lufs(s.voice.power, from, to) > -60) guide.push_back({from, to});
    if (!guide.empty())
        add(Level::Warn, 93, "guide", "La melodía de guía suena encima de tu voz", "Es el sinte que toca tus mismas notas para que las sigas. Con tu voz puesta sobra, y la tapa.",
            on(p.song.melodyId, {"track.mute", "on", "Callar la melodía de guía"}), guide, p.song.melodyId);
    if (s.sung) {
        const Clarity c = clarity(s.voice, s.rest);
        const std::vector<std::string> sing = voices(p);
        std::string voiceIds, restIds;
        double room = 60;
        for (const Track& t : p.tracks) {
            const bool vocal = std::find(sing.begin(), sing.end(), t.id) != sing.end();
            if (t.clips.empty()) continue;
            std::string& ids = vocal ? voiceIds : restIds;
            ids += (ids.empty() ? "" : "|") + t.id;
            if (vocal) room = std::min(room, 6.0 - double(t.volumeDb));
        }
        const auto move = [&](double by) {   // la voz sube si cabe; si no, baja lo demás
            if (by <= room || restIds.empty()) return ProducerStep{"track.nudge_volume", number(by) + " " + voiceIds, (by > 0 ? "Subir la voz " : "Bajar la voz ") + positive(by)};
            return ProducerStep{"track.nudge_volume", number(-by) + " " + restIds, "Bajar la música " + positive(by)};
        };
        const auto needed = [&](double index, double from, double to) {   // cuánto hay que moverla para que se entienda así
            for (int i = 0; i < 10; ++i) (clarity(s.voice, s.rest, (from + to) / 2).index < index ? from : to) = (from + to) / 2;
            return half(to);
        };
        static const char* const kZone[kOctaves] = {"", "", "el cuerpo", "el cuerpo", "los medios", "la presencia", "las consonantes", "el aire", ""};
        if (c.ok) {
            o.clarity = c.index;
            const double music = lufs(s.rest.power), sung = lufs(s.voice.power);
            if (c.index < 0.45 && !guide.empty())
                o.findings.back().why += " Cállala y vuelve a escucharla: puede que así ya se te entienda.";   // sin ella, la música puede estar bien
            else if (c.index < 0.45)
                add(c.index < 0.35 ? Level::Bad : Level::Warn, 90, "masked", c.index < 0.35 ? "La voz casi no se entiende" : "Cuesta entender la voz",
                    "La música la tapa, sobre todo en " + std::string(kZone[c.worst]) + ": " + std::to_string(percent(c.index)) + " sobre 100, y se sigue bien desde 50.",
                    {move(std::clamp(needed(0.54, 0, 14), 1.0, 12.0))}, c.lost);
            else if (c.index > 0.86 && music > sung - 18)
                add(Level::Note, 30, "voiceover", "La voz va muy por delante", "Suena separada de la música, como puesta encima.", {move(-std::clamp(-needed(0.80, -8, 0), 1.0, 4.0))});
            else o.good.push_back("la voz se entiende");
        }
    }
    int key = 0;
    pitch::Scale scale = pitch::Scale::Minor;
    const bool keyed = pitch::parseKey(p.key, key, scale);
    for (const auto& [id, r] : takes) {
        const Track* const t = p.findTrack(id);
        if (!t || !r.ok) continue;
        const std::string name = inQuotes(t->name);
        const bool lead = roleOf(*t) == TrackRole::LeadVocal, bare = chainOf(p, *t).empty() && t->sends.empty();
        // Lo que ya se le ha limpiado no se ofrece otra vez: más no da.
        const auto cleaned = [&, t = t](bool ClipRestore::*what) {
            return std::all_of(t->clips.begin(), t->clips.end(), [&](const Clip& c) { return c.muted || (!c.restore.empty() && c.restore.active && c.restore.*what); });
        };
        if (lead && bare)
            add(Level::Warn, 60, "dry", name + " está sin tratar", "Suena como salió del micrófono: sin compresor, sin brillo y sin reverb.", on(id, {"vocal.chain", "urbano", "Ponerle a " + name + " efectos a su medida"}), {}, id);
        for (const vocal::Issue& i : r.issues) {
            std::vector<Moment> where;
            for (const vocal::TimeRange& w : i.where) where.push_back({w.start, w.end});
            const auto say = [&](Level level, double weight, std::string title, std::string why, ProducerStep fix) { add(level, weight, i.code, std::move(title), std::move(why), on(id, std::move(fix)), where, id); };
            if (i.code == "clip" && r.clipEvents > 2 && cleaned(&ClipRestore::declip)) {
                add(Level::Note, 20, i.code, name + " se grabó demasiado fuerte", "Ya está reparado lo que se puede. Si aún molesta, solo queda grabarla otra vez, más bajo.", {}, where, id);
            } else if (i.code == "clip" && r.clipEvents > 2) {
                say(r.clipEvents > 20 ? Level::Bad : Level::Warn, 80, name + " se grabó demasiado fuerte", "Se rompe en " + std::to_string(r.clipEvents) + " sitios.", {"track.repair", "picos", "Reparar los golpes rotos de " + name});
            } else if (i.code == "noise" && r.snrDb < 25 && !cleaned(&ClipRestore::noise)) {
                where.clear();
                say(r.snrDb < 18 ? Level::Warn : Level::Note, 55, "Hay ruido de fondo en " + name, "En los huecos se oye un soplido, solo " + positive(r.snrDb) + " por debajo de la voz.", {"track.repair", "ruido", "Quitarle el ruido a " + name});
            } else if (bare && lead) {
                continue;   // lo demás ya lo arreglan sus efectos
            } else if (i.code == "sibilance" && !has(p, *t, FxType::DeEsser)) {
                say(i.severity == vocal::Severity::Problem ? Level::Warn : Level::Note, 45, "Las eses de " + name + " pinchan", "Molestan sobre todo con auriculares.", {"fx.add", "deesser", "Suavizar las eses de " + name});
            } else if (i.code == "mud" && lead && !has(p, *t, FxType::Eq)) {
                say(Level::Note, 35, name + " suena a caja", "Tiene mucho cuerpo y poca claridad.", {"tone.shape", "caja -3", "Aclarar " + name});
            } else if (i.code == "pitch" && lead && r.sungRatio >= 0.45 && !has(p, *t, FxType::Tune)) {   // hablando o rapeando no hay notas que afinar
                const bool heard = !keyed && r.keyOk;   // la canción no tiene la tonalidad puesta: la de lo que canta
                say(Level::Note, 40, name + " no va del todo afinada", "Las notas se apartan " + spoken(r.meanDetuneCents) + " centésimas de media. Si es tu manera de cantar, déjalo así.",
                    {"fx.add", heard ? "tune key=" + std::to_string(r.key) + " scale=" + std::to_string(r.scale) : "tune", "Ponerle autotune a " + name + (heard ? ", en " + r.keyText : std::string())});
                o.findings.back().taste = true;
            }
        }
    }
    if (keyed)
        for (const Track& t : p.tracks) {   // un autotune en otro tono lleva la voz a notas que no son
            const auto e = std::find_if(t.inserts.begin(), t.inserts.end(), [](const Effect& x) { return x.type == FxType::Tune && x.enabled; });
            if (e == t.inserts.end() || t.mute || t.clips.empty()) continue;
            const int k = int(std::lround(e->params[fxp::TuneKey]));
            const auto its = pitch::Scale(int(std::lround(e->params[fxp::TuneScale])));
            const unsigned song = pitch::scaleMask(scale, key), voice = pitch::scaleMask(its, k);
            if (its == pitch::Scale::Chromatic || __builtin_popcount(voice & ~song) <= 1) continue;   // el relativo o una nota de diferencia suenan bien
            add(Level::Warn, 85, "tune", "El autotune de " + inQuotes(t.name) + " va en otro tono", "Está en " + pitch::keyName(k, its) + " y la canción va en " + pitch::keyName(key, scale) + ": lleva la voz a notas que no son.",
                on(t.id, {"track.tune_key", "", "Poner su autotune en " + pitch::keyName(key, scale)}), {}, t.id);
        }

    // ---- Las partes: el estribillo tiene que levantar ----
    std::vector<Moment> hooks;
    std::vector<std::string> hookNames;
    double loud[2] = {}, time[2] = {};
    for (const Part& x : parts) {
        const bool up = named(x.name, {"estribillo", "coro", "hook", "gancho"}), verse = named(x.name, {"verso", "estrofa"});
        const double l = up || verse ? lufs(s.mix.power, x.from, x.to) : -200, len = x.to - x.from;
        if (l < -60 || len < 4) continue;
        loud[up] += l * len, time[up] += len;
        if (up) hooks.push_back({x.from, x.to});
        if (up && std::find(hookNames.begin(), hookNames.end(), x.name) == hookNames.end()) hookNames.push_back(x.name);
    }
    if (time[0] >= 8 && time[1] >= 8) {
        o.parted = true;
        o.lift = loud[1] / time[1] - loud[0] / time[0];
        std::string hook;   // «Estribillo 1|Estribillo 2»: todos
        for (const std::string& x : hookNames) hook += (hook.empty() ? "" : "|") + x;
        const double by = std::clamp(half(1.5 - o.lift), 1.0, 6.0);   // la curva de volumen no pasa de +6
        if (o.lift < 0.2) add(o.lift < -1 ? Level::Warn : Level::Note, 48, "lift", "El estribillo no levanta", o.lift < -0.2 ? "Suena " + positive(o.lift) + " más flojo que la estrofa." : "Suena igual de fuerte que la estrofa.", {{"section.gain_all", number(by) + " " + hook, (hookNames.size() > 1 ? "Subir los estribillos " : "Subir el estribillo ") + positive(by)}}, hooks);
        else o.good.push_back("el estribillo levanta");
    }

    // ---- Cómo empieza, cómo acaba y los huecos ----
    const Edges e = edges(s.mix.power);
    const double end = double(p.contentEnd()) / p.sampleRate;
    if (e.first > 1.0 && moves::headRoom(p, int64_t((e.first + 0.1) * p.sampleRate)) > 0) add(Level::Warn, 42, "head", "Tarda " + spoken(e.first) + " segundos en empezar", "Antes de la primera nota no suena nada.", {{"song.trim_start", "", "Quitar el silencio del principio"}}, {{0, e.first}});
    if (end - e.last > 4) add(Level::Note, 25, "tail", "Sobran " + spoken(std::round(end - e.last)) + " segundos al final", "Ya no suena nada, y la exportación saldría más larga.", {{"song.trim_end", "", "Quitar el silencio del final"}}, {{e.last, end}});
    if (!e.gaps.empty()) {
        double longest = 0;
        for (const Moment& g : e.gaps) longest = std::max(longest, g.to - g.from);
        add(Level::Warn, 50, "gap", e.gaps.size() == 1 ? "Hay un hueco vacío" : "Hay " + std::to_string(e.gaps.size()) + " huecos vacíos", (e.gaps.size() == 1 ? "Durante " : "Durante hasta ") + spoken(longest) + " segundos no suena nada. Escúchalo por si falta algo.", {}, e.gaps);
    }
    if (const size_t z = size_t(std::lround(e.last * 10)); z > 30 && end - e.last < 1) {
        double mean = 0;
        for (const float x : s.mix.power) mean += double(x);
        mean /= double(s.mix.power.size());
        if (double(std::max(s.mix.power[z - 1], s.mix.power[z - 2])) > mean * 0.25)
            add(Level::Note, 38, "abrupt", "Se corta de golpe", "El último sonido no llega a apagarse.", {{"song.fade_out", "4", "Que se apague poco a poco al final"}}, {{std::max(0.0, e.last - 4), e.last}});
    }

    // ---- El color y el móvil ----
    const Colour c = colour(s.mix);
    if (c.low > 7) add(Level::Warn, 46, "boomy", "Tiene demasiados graves", "En el coche o con altavoces grandes retumbaría.", {{"tone.master", "graves " + number(-std::clamp(half((c.low - 3) / 2), 1.5, 4.0)), "Bajar un poco los graves"}});
    else if (c.low < -17) add(Level::Note, 33, "thin", "Le faltan graves", "Suena delgada al lado de otras canciones.", {{"tone.master", "graves 3", "Darle graves"}});
    if (c.high < -12) add(Level::Note, 34, "dark", "Suena apagada", "Le faltan agudos, como si estuviera detrás de una puerta.", {{"tone.master", "brillo 3", "Darle brillo"}});
    else if (c.high > 8) add(Level::Note, 36, "harsh", "Tiene los agudos muy marcados", "Cansa el oído si se escucha alta.", {{"tone.master", "agudos -3", "Suavizar los agudos"}});
    o.bassOnPhone = s.bassOnPhone;
    if (s.bassOnPhone > -150 && s.bassOnPhone < kBassOnPhone) {
        Finding f{"phone", Level::Warn, "El bajo no se oye en un móvil", "Todo lo que tiene son graves, y un altavoz pequeño no los da. Con un poco de saturación le salen armónicos que sí, sin que suba.", {}, {}, "Que el bajo se oiga en un móvil", 57, {}};
        for (const std::string& id : basses(p)) {
            const Track& t = *p.findTrack(id);
            const auto dirty = std::find_if(t.inserts.begin(), t.inserts.end(), [](const Effect& e) { return e.type == FxType::Saturation && e.enabled && e.params[fxp::SatDrive] >= 20; });
            if (dirty != t.inserts.end()) {   // armónicos ya tiene: es que va bajo
                f.why = "Ya lleva saturación, pero va bajo y lo demás lo tapa.";
                f.steps.push_back({"track.nudge_volume", "2 " + id, "Subir " + inQuotes(t.name) + " 2 dB"});
                continue;
            }
            const Grit g = grit(s.bassDb - double(t.volumeDb), s.bassHz, kBassOnPhone + 12 - s.bassOnPhone);   // lo que decae pierde armónicos: de más
            f.steps.insert(f.steps.end(), {{"track.select", id, ""}, {"fx.add", "saturation drive=" + number(double(g.drive)) + " mix=" + number(double(kGritMix)) + " output=" + number(half(double(g.output))),
                                                                       "Darle armónicos a " + inQuotes(t.name) + ", sin que suba"}});
        }
        o.phone.push_back(std::move(f));
    }
    if (const Cancel c = cancelled(s.mix); c.much > 0.08) add(Level::Warn, 58, "mono", "En un móvil se pierde parte de la música", "Al sonar por un solo altavoz " + std::string(c.often > 0.9 ? "" : "hay ratos en que ") + "desaparecen " + positive(c.db) + ": alguna pista tiene los dos lados en contra.");
    else if (o.phone.empty()) o.good.push_back("en un móvil no se pierde nada");

    // ---- El volumen para publicarla ----
    if (p.mastering.active) {
        // Una mezcla muy floja no llega ni con el máster: se compara con lo que quedó, no con lo que se pidió.
        const double target = double(p.mastering.targetLufs), left = p.mastering.lufsAfter > -100 ? p.mastering.lufsAfter : target;
        const bool off = !p.mastering.fxIds.empty() && std::none_of(p.masterInserts.begin(), p.masterInserts.end(), [&](const Effect& e) { return e.enabled && std::find(p.mastering.fxIds.begin(), p.mastering.fxIds.end(), e.id) != p.mastering.fxIds.end(); });
        if (off) add(Level::Note, 44, "stale", "El máster está apagado", "Suena a " + spoken(o.lufs) + " LUFS, sin él. Si la exportas así, sale sin masterizar: enciéndelo en Mastering.");
        else if (std::fabs(o.lufs - left) <= 1.5 && left < target - 1.5) add(Level::Note, 44, "stale", "Ni con el máster llega al volumen de las demás", "Se queda en " + spoken(o.lufs) + " LUFS y tenía que llegar a " + spoken(target) + ": está grabada muy floja. Sube las pistas y masterízala otra vez.");
        else if (std::fabs(o.lufs - left) > 1.5) add(Level::Warn, 44, "stale", "El máster se ha quedado viejo", "Has cambiado la mezcla después: suena a " + spoken(o.lufs) + " LUFS y tenía que quedar en " + spoken(target) + ".", {{"master.auto", p.mastering.preset.empty() ? "streaming" : p.mastering.preset, "Volver a masterizarla"}});
        else o.good.push_back("el volumen es el que toca");
    } else if (o.lufs < -15.5 || o.lufs > -12.5 || s.level.truePeakDb > -0.5) {
        add(Level::Note, 44, "loud", "Falta masterizarla", o.lufs < -15.5 ? "Suena a " + spoken(o.lufs) + " LUFS y las de Spotify van a -14: al lado de otra se oiría floja." : "Así, Spotify le cambiaría el volumen a su manera.", {{"master.auto", "streaming", "Masterizarla para Spotify"}});
    } else {
        o.good.push_back("el volumen es el de Spotify");
    }

    std::stable_sort(o.findings.begin(), o.findings.end(), [](const Finding& a, const Finding& b) { return a.level != b.level ? a.level > b.level : a.weight > b.weight; });
    const size_t serious = size_t(std::count_if(o.findings.begin(), o.findings.end(), [](const Finding& f) { return f.level != Level::Note; }));
    if (o.findings.empty()) o.verdict = "Suena bien. No tocaría nada.";
    else if (!serious) o.verdict = o.findings.size() == 1 ? "Suena bien. Solo un detalle:" : "Suena bien. Unos detalles, si quieres:";
    else o.verdict = o.findings.size() == 1 ? "Hay una cosa que arreglar:" : "Esto es lo que arreglaría, de más a menos importante:";
    return o;
}

std::vector<ProducerStep> everything(const Project& p, const Opinion& o) {
    std::vector<ProducerStep> out, last;
    bool mix = false;
    for (const Finding& f : o.findings)
        for (const ProducerStep& x : f.taste ? std::vector<ProducerStep>() : f.steps) {
            if (x.command == "master.auto") {
                last = {x};
            } else {
                out.push_back(x);
                mix = true;
            }
        }
    if (last.empty() && mix && p.mastering.active) last = {{"master.auto", p.mastering.preset.empty() ? "streaming" : p.mastering.preset, "Volver a masterizarla"}};
    if (!last.empty()) std::erase_if(out, [](const ProducerStep& x) { return x.command == "mixer.master_volume"; });   // el mastering ya pone el tope
    out.insert(out.end(), last.begin(), last.end());
    return out;
}

Opinion about(Opinion o, const std::string& topic) {
    if (topic == "todo" || (!o.findings.empty() && o.findings[0].code == "silent")) return o;
    const auto keep = [&](std::initializer_list<const char*> codes, bool voice = false) {
        std::erase_if(o.findings, [&](const Finding& f) { return !(voice && !f.track.empty()) && std::none_of(codes.begin(), codes.end(), [&](const char* c) { return f.code == c; }); });
        o.good.clear();
        return o.findings.empty();
    };
    if (topic == "voz") {
        const std::string clear = std::to_string(percent(o.clarity)) + " sobre 100";
        const bool fine = keep({"masked", "voiceover", "solo"}, true);
        if (o.clarity < 0) o.verdict = fine ? "No oigo ninguna voz en la canción." : "Esto es lo que le pasa a la voz:";
        else if (fine) o.verdict = "La voz se entiende bien (" + clear + ") y está limpia.";
        else o.verdict = o.clarity < 0.45 ? "Esto es lo que le pasa a la voz:" : "La voz se entiende (" + clear + "), pero se puede mejorar:";
    } else if (topic == "volumen") {
        keep({"loud", "stale", "over"});
        o.verdict = "Suena a " + spoken(o.lufs) + " LUFS: " + (o.lufs > -12.5 ? "muy fuerte. Spotify la bajaría a -14." : o.lufs >= -15.5 ? "como piden Spotify y YouTube." : "floja. Las de Spotify van a -14.");
    } else if (topic == "recortes") {
        o.verdict = keep({"over", "clip"}) ? "No se rompe nada: lo más alto llega a " + decibels(o.peakDb) + "." : "Sí, esto se rompe:";
    } else if (topic == "movil") {
        o.findings.insert(o.findings.end(), o.phone.begin(), o.phone.end());
        if (!keep({"mono", "thin", "phone"})) o.verdict = "En un móvil no sonaría igual:";
        else o.verdict = std::string("En un móvil se oye todo") + (o.bassOnPhone > -150 ? ", también el bajo" : "") + ": al sonar por un solo altavoz no se pierde nada.";
    }
    return o;
}

std::string change(const Opinion& a, const Opinion& b) {
    std::vector<std::string> v;
    if (a.clarity >= 0 && b.clarity - a.clarity > 0.03) v.push_back("la voz se entiende mejor (de " + std::to_string(percent(a.clarity)) + " a " + std::to_string(percent(b.clarity)) + " sobre 100)");
    if (a.peakDb > 0 && b.peakDb <= 0) v.push_back("ya no se pasa del tope");
    if (a.parted && b.parted && b.lift - a.lift > 0.5) v.push_back(b.lift > 0.2 ? "el estribillo levanta " + positive(b.lift) : b.lift > -0.2 ? "el estribillo ya suena como la estrofa" : "el estribillo ya no suena tan flojo");
    if (a.bassOnPhone > -150 && a.bassOnPhone < kBassOnPhone && b.bassOnPhone >= kBassOnPhone) v.push_back("el bajo ya se oye en un móvil");
    const auto published = [](double l) { return l >= -15.5 && l <= -12.5; };
    if (published(b.lufs) && !published(a.lufs)) v.push_back("queda al volumen de Spotify (" + spoken(b.lufs) + " LUFS)");
    else if (std::fabs(b.lufs - a.lufs) > 1) v.push_back(std::string("suena más ") + (b.lufs > a.lufs ? "fuerte" : "floja") + " (de " + spoken(a.lufs) + " a " + spoken(b.lufs) + " LUFS)");
    if (!v.empty()) return "La he vuelto a escuchar: " + joined(v) + ".";
    const auto still = [&](const Finding& f) { return std::any_of(b.findings.begin(), b.findings.end(), [&](const Finding& g) { return g.code == f.code && g.track == f.track; }); };
    const size_t left = size_t(std::count_if(a.findings.begin(), a.findings.end(), still));
    return left == 0 ? "La he vuelto a escuchar y ya está arreglado." : left < a.findings.size() ? "La he vuelto a escuchar: una parte ya está arreglada." : "La he vuelto a escuchar y sigue igual.";
}

}  // namespace surge::ear
