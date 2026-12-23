// La mezcla con palabras: volumen (órdenes, deseos y quejas), panorama, silencio, efectos y color del sonido.
#include <algorithm>
#include <cmath>
#include <set>

#include "services/producer/language_internal.h"
#include "services/producer/mix_moves.h"

namespace surge::lang {

namespace {

using Set = std::set<std::string>;
using moves::fxName;
constexpr double kSendDb = -14, kSendStep = 4;

}  // namespace

std::string panText(double v) { return std::fabs(v) < 0.5 ? " al centro" : " a la " + std::string(v < 0 ? "izquierda" : "derecha") + " (" + number(std::fabs(v)) + ")"; }

// --------------------------------------------------------------------------------------------------------------- Volumen

void Reader::volume(const Strs& ids, double v, bool absolute) {
    if (ids.size() > 4 && !absolute && std::fabs(v) < 40) {   // la música en diez pistas: un solo paso
        std::string all;
        for (const std::string& id : ids) {
            all += (all.empty() ? "" : "|") + id;
            if (ProducerTrack* t = track(id)) t->volumeDb = std::clamp(t->volumeDb + float(v), -60.f, 6.f);
        }
        const bool band = std::none_of(ids.begin(), ids.end(), [&](const std::string& id) { return vocal(id); });
        step("track.nudge_volume", number(v) + " " + all, (v >= 0 ? "Subir " : "Bajar ") + std::string(band ? "la música " : "") + spoken(std::fabs(v)) + " dB (" + std::to_string(ids.size()) + " pistas)");
        act(Act::Kind::Volume, ids, v);
        return;
    }
    for (const std::string& id : ids) {
        const bool master = id == "@master";
        ProducerTrack* t = track(id);
        if (!master && !t) continue;
        const double was = master ? double(ctx_.masterVolumeDb) : double(t->volumeDb);
        double now = absolute ? v : was + v;
        if (now > 6) now = 6, note((master ? "La mezcla" : name(id)) + " se queda en +6 dB, que es lo máximo del volumen.");
        now = std::max(now, -60.0);
        if (!master) select(id);
        const double by = now - was;
        const std::string who = master ? "toda la mezcla" : name(id);
        step(master ? "mixer.master_volume" : "track.set_volume", number(now),
             absolute ? who + " a " + decibels(now) + " (estaba en " + decibels(was) + ")" : (by >= 0 ? "Subir " : "Bajar ") + who + " " + decibels(std::fabs(by)).substr(std::fabs(by) > 0.05) + " (queda en " + decibels(now) + ")");
        if (t) t->volumeDb = float(now);
    }
    act(Act::Kind::Volume, ids, v);
    acts_.back().absolute = absolute;
}

// Lo que un trozo dice del volumen: +1 lo quiere más alto, -1 más bajo. 'complaint': no lo pide, se queja ("no se oye").
int Reader::level(const Clause& c, bool* complaint) const {
    const auto w = [&](size_t i) { return i < c.size() ? c.t[i].w : std::string(); };
    static const Set grades = {"muy", "demasiado", "demasiada", "tan", "super", "bastante", "medio", "bien", "re"};
    if (complaint) *complaint = false;
    const auto blame = [&](int way) {
        if (complaint) *complaint = true;
        return way;
    };
    const bool wish = c.verb({Do::Want, Do::Add, Do::Make, Do::Leave}) || c.any({"deberia", "deberian", "tiene que", "tienen que", "que suene", "que suenen", "que quede", "que queden", "que este", "que esten", "que vaya", "que vayan", "que sea", "que sean"});
    const bool volume = c.has("volumen") || c.has("ganancia") || c.has("nivel");
    // Cuenta cómo está ("suena", "se oye", "está"), no cómo lo quiere ("que suene").
    const bool told = !c.verb({Do::Want}) && (std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return ((x.verb == Do::Sound || x.verb == Do::Hear) && !x.wish && !x.infinitive) || x.w == "esta" || x.w == "estan" || x.w == "queda" || x.w == "quedan" || x.w == "quedo" || x.w == "sigue"; }) || c.any({"se va", "se me va", "se queda", "se me queda"}));
    if (c.verb({Do::Take}) && c.has("mas") && !c.first(Kind::Format)) return 1;   // "saca más la voz"
    if (c.any({"sin tanto", "sin tanta", "sin tantos", "sin tantas"}) && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun(); })) return -1;   // "sin tanto platillo"
    if (c.any({"no quiero tanto", "no quiero tanta", "no quiero tantos", "no quiero tantas"})) return -1;
    if (c.has("hay") && c.any({"mucho", "mucha", "muchos", "muchas", "demasiado", "demasiada", "demasiados", "demasiadas"}) && !c.first(Kind::Fx) && !c.first(Kind::Tone) && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun(); })) return blame(-1);   // "hay mucho piano"
    if (c.verb({Do::Up})) return c.any({"no se oye", "no se escucha", "no se nota", "no se entiende", "no me escucho", "no me oigo", "no sobresale", "no resalta", "no destaca"}), 1;   // "súbele a la voz, que no se oye"
    if (c.verb({Do::Down})) return c.verb({Do::Saturate, Do::Annoy}), c.any({"no deja oir nada", "no me deja oir nada", "no se oye nada"}), -1;   // "bájale a todo, que está tronando"
    if (c.any({"casi no se oiga", "casi no se oigan", "casi ni se oiga", "casi ni se oigan", "casi no se escuche", "casi no se escuchen", "casi ni se note", "casi ni se noten"})) return -1;

    // "los dobles se oyen más que yo": sobra el primero. "La voz se oye menos que el beat": le falta.
    if (told && !c.any({"que bien", "que nunca"}) && c.any({"mas que", "menos que"})) return c.has("menos que") ? blame(1) : blame(-1);
    if (c.any({"muy abajo", "demasiado abajo", "tan abajo", "muy al fondo", "muy por debajo"})) return blame(1);
    if (c.any({"muy arriba", "demasiado arriba", "tan arriba", "muy por encima", "muy al frente"})) return blame(-1);
    // "alta", "bajita", "lejos", "perdida": con lo que llevan delante.
    for (size_t i = 0; i < c.size(); ++i) {
        const bool loud = c.t[i].kind == Kind::Loud, quiet = c.t[i].kind == Kind::Quiet;
        if (!loud && !quiet) continue;
        const int sign = loud ? 1 : -1;
        c.see(i, i + 1);
        bool more = false, fewer = false, grade = false;
        for (size_t k = i; k-- > 0 && k + 4 > i;) {
            more = more || w(k) == "mas", fewer = fewer || w(k) == "menos", grade = grade || grades.count(w(k));
            if (more || fewer || grade) c.see(k, k + 1);
        }
        const bool against = w(i + 1) == "que" && i + 2 < c.size(), moves = c.any({"va", "van"});   // "suena más baja que el beat" se queja; "la voz más baja que el beat" lo pide
        if (more) return told && (against || !moves) && !c.has("que suene") ? blame(-sign) : sign;
        if (fewer) return told && against ? blame(sign) : -sign;
        if (wish && !c.has("no") && !c.any({"esta", "estan"})) return sign;
        const bool state = c.any({"esta", "estan", "queda", "quedan", "va", "van", "sigue"}) || c.verb({Do::Sound, Do::Hear});
        if (!state && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun() || x.kind == Kind::All; })) return sign;   // "la guitarra..., muy bajita"
        if ((c.t[i].w == "adelante" || c.t[i].w == "atras") && !told && !grade) return sign;
        return blame(-sign);   // "está muy alta", "suena flojo", "la voz tapada"
    }
    // Oír, notar, entender.
    const bool hear = c.verb({Do::Hear}), clear = c.verb({Do::Clear});
    if (hear || clear || c.verb({Do::Sound})) {
        const bool no = c.any({"no", "ni", "apenas", "casi"}), much = c.any({"mucho", "tanto", "tanta", "tantos", "demasiado"}), less = c.has("menos");
        if (wish && no && much) return -1;                                                          // "no quiero que se oiga tanto"
        if (no && much && c.t[0].w == "que") return -1;                                             // "que no se oiga tanto"
        if (hear && c.has("nada") && no) return blame(1);
        if ((hear || clear) && no) return c.any({"letra", "la letra", "lo que digo", "lo que dice", "lo que canto", "palabras", "las palabras", "nada"}), blame(1);
        if (hear && c.any({"poco", "poquito", "mal", "fatal"})) return blame(1);
        if (less) return told ? blame(1) : -1;
        if (told && hear && c.has("mas")) return blame(-1);   // "se oye más la guitarra"
        if (told && c.has("mejor")) return 0;                  // "la voz se oye mejor": es un elogio
        if ((hear || clear) && c.any({"mas", "mejor"})) return c.any({"letra", "la letra", "lo que digo", "lo que dice", "palabras", "las palabras"}), 1;
        if (hear && much) return wish ? 1 : blame(-1);
        if (hear && c.any({"se oiga", "se oigan", "se escuche", "se escuchen", "se note", "se noten"})) return 1;   // "que se oiga la voz"
    }
    if (const size_t m = c.find("mas"); !told && m < c.size() && c.verb({Do::Sound}) && (m + 1 == c.size() || c.t[m + 1].noun() || (m + 2 < c.size() && c.t[m + 2].noun() && (w(m + 1) == "el" || w(m + 1) == "la" || w(m + 1) == "los" || w(m + 1) == "las")))) return c.see(m, m + 1), 1;   // "que la guitarra suene más"
    if (c.any({"se pierde", "se pierden", "se queda corta", "se queda corto", "se quedan cortos", "se quedan cortas"})) return blame(1);
    // "ponla por delante" lo pide; "queda por debajo del beat" se queja.
    const bool stays = !wish && (c.any({"esta", "estan", "queda", "quedan", "va", "van"}) || c.verb({Do::Sound, Do::Hear}));
    if (c.any({"al frente", "por delante", "por encima", "primer plano", "mas arriba"})) return stays && !c.has("mas arriba") ? blame(-1) : 1;
    if (c.any({"mas abajo", "al fondo", "de fondo", "para atras", "segundo plano", "por detras", "por debajo"})) return stays && !c.has("mas abajo") ? blame(1) : -1;
    if (c.any({"a tope", "a todo volumen"}) && !wish) return blame(-1);
    if (c.any({"en la mezcla", "en la pista", "en el beat", "en la base"}) && c.has("mas") && c.verb({Do::Add})) return -1;   // "métela más en la pista"
    if (volume && c.verb({Do::Double})) return 1;   // "dobla el volumen"
    if (volume) {
        if (c.verb({Do::Lack})) return blame(1);
        if (c.verb({Do::Remove, Do::Cut}) || c.has("menos")) return -1;
        if (c.has("mas") || c.verb({Do::Add})) return 1;
    }
    // "más voz", "menos piano", "falta bajo", "recórtale 2 dB"
    for (size_t i = 0; i + 1 < c.size(); ++i)
        if ((w(i) == "mas" || w(i) == "menos") && (c.t[i + 1].noun() || (w(i + 1) == "de" && i + 2 < c.size() && c.t[i + 2].noun()) || (w(i + 1) == "la" && i + 2 < c.size() && c.t[i + 2].noun() && i == 0)))
            return c.see(i, i + 1), c.any({"falta", "hace falta"}), w(i) == "mas" ? 1 : -1;
    const Amount a = amount(c);
    if (a.has && !a.word && !a.absolute) {
        if (c.verb({Do::Remove, Do::Cut})) return -1;
        if (c.has("menos")) return -1;
        if (c.has("mas") || c.verb({Do::Add})) return 1;
    }
    if (c.has("mitad") || c.has("casi nada")) return -1;
    if (c.any({"al doble", "el doble"}) && !c.first(Kind::Compose)) return 1;
    if (c.verb({Do::Add}) && !c.first(Kind::Fx) && !c.first(Kind::Tone) && !c.first(Kind::Compose)) {   // "dale un puntito más a los coros"
        if (c.has("mas")) return 1;
        if (c.has("menos")) return -1;
    }
    if (c.verb({Do::Annoy})) return c.has("no"), blame(-1);
    if (c.verb({Do::Lack}) && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun(); })) return blame(1);
    return 0;
}

bool Reader::levels(Clause& c) {
    if (!ctx_.beat.empty() && std::min({c.find("mas flow"), c.find("mas sabor"), c.find("mas sazon"), c.find("mas chispa")}) < c.size() && mood(c)) return true;   // "dale más flow al beat": no es volumen
    // "el beat se come la voz": baja el que tapa. "La voz la tapa el beat" y "que el beat no la tape", también.
    const size_t lets = std::min({c.find("no me deja"), c.find("no deja"), c.find("no me dejan"), c.find("no dejan")});   // "no me deja oír la voz"
    if (const bool covers = lets < c.size() && c.verb({Do::Hear, Do::Clear, Do::Leave}); covers || c.verb({Do::Mask})) {
        if (!needProject()) return true;
        c.any({"no", "me", "nada"});
        size_t v = covers ? lets : 0;
        while (!covers && v < c.size() && c.t[v].verb != Do::Mask) ++v;
        if (covers && lets == 0 && !acts_.empty() && acts_.back().kind == Act::Kind::Volume) return hits(c), true;   // "el beat está muy alto y no me deja oír la voz": ya baja
        Strs before, after, blame;
        for (const Hit& h : hits(c)) {
            if (h.missing()) return missing(c, h.noun);
            (h.from < v ? before : after).insert((h.from < v ? before : after).end(), h.ids.begin(), h.ids.end());
        }
        c.verb({Do::Down});   // "bájale a la pista, que me tapa la voz"
        const bool turned = v > 0 && !before.empty() && !after.empty() && (c.t[v - 1].w == "la" || c.t[v - 1].w == "lo");
        blame = turned ? after : before;
        if (blame.empty() && !before.empty()) blame = before;
        if (blame.empty() && before.empty() && after.empty() && about_.empty()) return false;   // "me he comido una palabra"
        if (blame.empty()) blame = group("beat");
        if (blame.empty()) return ask("¿Qué pista la tapa?", which(c, {})), true;
        const Strs topic = about_;
        // "sube la voz y que el beat no la tape": con lo primero ya está.
        if (acts_.empty() || acts_.back().kind != Act::Kind::Volume || acts_.back().ids != blame) volume(blame, -2, false);
        if (!topic.empty()) about_ = topic;
        return true;
    }
    // "la guitarra al mismo nivel que el piano": se mide, y se pone igual de fuerte.
    if (const size_t as = std::min({c.find("mismo nivel que"), c.find("mismo volumen que"), c.find("igual de fuerte que"), c.find("igual de alto que"), c.find("igual de alta que"), c.find("tan alto como"), c.find("tan alta como"), c.find("tan fuerte como"), c.find("misma altura que"), c.find("mismo volumen de"), c.find("igual que el volumen de")}); as < c.size()) {
        std::string who, ref;
        for (size_t i = 0; i < c.size(); ++i)
            if (c.t[i].noun())
                if (const Strs g = c.t[i].kind == Kind::Name ? Strs{c.t[i].val} : group(c.t[i].val); !g.empty()) (i < as ? who : ref) = g[0];
        if (!who.empty() && !ref.empty()) {
            c.done();
            step("producer.level", "=" + ref + "|" + who, "Medir y poner " + name(who) + " igual de fuerte que " + name(ref));
            act(Act::Kind::Other, {who});
            return true;
        }
    }
    bool complaint = false;
    const int way = level(c, &complaint);
    Amount a = amount(c);
    if (c.any({"al maximo", "a tope", "todo lo que de", "al tope"}) && way > 0 && !complaint) a.has = a.absolute = true, a.word = false, a.v = 6;
    if (c.any({"al minimo"}) && way < 0) a.has = a.absolute = true, a.word = false, a.v = -40;
    const bool to = a.has && a.absolute && !a.word;
    if (to && std::fabs(a.v) > 60) return false;   // "el beat está a 90": eso no son decibelios
    if (!way && !to) return false;
    if (c.first(Kind::Platform, "loud") && hits(c).empty() && c.any({"al carro", "al coche", "al auto"})) return false;   // "sube al coche"
    if (to && !way && hits(c).empty() && !c.any({"volumen", "nivel", "fader", "db", "dbs"}) && about_.empty()) return false;
    if (!needProject()) return true;
    if (complaint && way > 0 && !lead().empty() && c.any({"no me oigo con", "no me escucho con", "no me oigo por", "no me escucho por", "no se me oye con", "no se me escucha con"})) {   // "no me oigo con el beat": la que falta es la voz
        c.done();
        volume({lead()}, 2, false);
        return complained_ = true;
    }
    const bool about = !hits(c).empty();
    Strs ids;
    if (!targets(c, ids, !about && (complaint || c.verb({Do::Clear}) || c.has("me") || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Add && x.clitic == "me"; })) ? Aim::Voice : Aim::Any)) return true;
    if (to) return volume(ids, a.v, true), true;
    double v = a.has ? a.v : 2;
    if (a.word && complaint && a.v > 2 && a.v < 6) v = 2;   // "se oye mucho": la queja no dice cuánto
    if (c.any({"casi no", "casi ni"}) && (complaint || way > 0) && v >= 6) v = 2;   // "súbela, que casi no se oye": eso no dice cuánto
    // "se oye poco, súbela 3": es la misma orden, dicha mejor.
    if (complained_ && !acts_.empty() && acts_.back().kind == Act::Kind::Volume && acts_.back().ids == ids && (acts_.back().value > 0) == (way > 0)) {
        complained_ = false;
        if (!a.has) return true;
        const Act last = acts_.back();
        acts_.pop_back();
        r_.plan.steps.resize(last.from);
        closed_ = last.from;
        sel_.clear();
        for (const std::string& id : ids)
            if (ProducerTrack* t = track(id)) t->volumeDb -= float(last.value);
    }
    volume(ids, way * std::min(v, 24.0), false);
    complained_ = complaint;
    return true;
}

// "iguala las voces", "equilibra la batería": medir y ajustar, sin tocar nada más.
bool Reader::balance(Clause& c) {
    if (c.any({"nivel que", "volumen que", "fuerte que", "alto que", "alta que"})) return false;   // eso lo hace levels()
    if (!c.verb({Do::Level}) && !c.any({"al mismo volumen", "al mismo nivel", "igual de fuertes", "igual de altas", "igual de altos"})) return false;
    c.any({"volumen", "nivel", "niveles"});
    if (!acts_.empty() && acts_.back().kind == Act::Kind::Volume && hits(c).empty() && c.size() <= 9) return c.done(), true;   // "la voz muy abajo y la guitarra muy arriba, nivela eso": ya está
    if (!needProject()) return true;
    Strs ids;
    if (!targets(c, ids, Aim::Any, false)) return true;
    if (ids.size() == 1 && ids[0] != "@master" && !hits(c).empty()) return addFx(ids, "compressor"), note("El compresor iguala lo que suena fuerte y lo que suena flojo dentro de " + name(ids[0]) + "."), true;
    if (ids.size() < 2) return ask("Para igualar hacen falta al menos dos pistas. ¿Cuáles?", {{"Todas las voces", "iguala todas las voces"}, {"Todas las pistas", "iguala todas las pistas"}}), true;
    std::string list, arg;
    for (const std::string& id : ids) list += (list.empty() ? "" : ", ") + name(id), arg += (arg.empty() ? "" : "|") + id;
    step("producer.level", arg, "Medir y poner al mismo volumen " + list);
    act(Act::Kind::Other, ids);
    return true;
}

// ------------------------------------------------------------------------------------------------------ Panorama y silencio

bool Reader::pan(Clause& c) {
    const bool left = c.any({"izquierda", "izquierdo"}), right = c.any({"derecha", "derecho"}), centre = c.any({"al centro", "en el centro", "centro", "al medio", "en medio"}) || c.verb({Do::Center});
    const bool wide = c.any({"a los lados", "a los costados", "a ambos lados", "a cada lado", "a izquierda y derecha", "izquierda y derecha", "en estereo", "alrededor", "envolvente", "mas ancho", "mas ancha", "mas anchos", "mas anchas", "mas abierto", "mas abiertos"}) || (c.verb({Do::Widen}) && !left && !right) || (c.verb({Do::Open}) && !left && !right && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun(); }));
    const bool swap = !left && !right && !centre && c.any({"otro lado", "lado contrario", "lado opuesto"});
    if (swap && !acts_.empty() && acts_.back().kind == Act::Kind::Pan) {   // "la guitarra a la izquierda y el piano al otro lado"
        const double v = -acts_.back().value;
        Strs ids;
        if (!targets(c, ids, Aim::Any, false)) return true;
        for (const std::string& id : ids) select(id), step("track.set_pan", number(v), name(id) + panText(v));
        return act(Act::Kind::Pan, ids, v), true;
    }
    if (!left && !right && !centre && !wide) return false;
    c.verb({Do::Split, Do::Move, Do::Open, Do::Share, Do::Go});
    if (!needProject()) return true;
    Strs ids;
    if (!targets(c, ids, Aim::Any, false)) return true;
    if (wide || (left && right)) {   // varias pistas se reparten; una voz sola, con dos dobles
        if (ids.size() > 1) {
            for (size_t i = 0; i < ids.size(); ++i) {
                const double v = (i % 2 ? 1 : -1) * (45 - 10 * double(i / 2 % 3));
                select(ids[i]);
                step("track.set_pan", number(v), name(ids[i]) + panText(v));
            }
            act(Act::Kind::Other, ids);
        } else if (vocal(ids[0]) && track(ids[0])->role != TrackRole::Doubles) {
            select(ids[0]);
            step("vocal.parts", "dobles", "Hacer dos dobles de " + name(ids[0]) + ", uno a cada lado");
            act(Act::Kind::Other, ids);
        } else {
            const std::string n = track(ids[0])->name;
            ask("Una pista sola no se puede abrir a los dos lados. ¿Cómo lo hago?", {{"Con reverb", "ponle reverb a " + n}, {"A la izquierda", "pon " + n + " a la izquierda"}, {"A la derecha", "pon " + n + " a la derecha"}});
        }
        return true;
    }
    const Amount a = amount(c);
    const double much = a.has && !a.word ? std::min(100.0, std::fabs(a.v)) : a.word && a.v <= 1 ? 20 : a.word && a.v >= 4 ? 80 : c.any({"del todo", "a tope", "completamente"}) ? 100 : 35;
    const double v = centre ? 0 : left ? -much : much;
    for (const std::string& id : ids) select(id), step("track.set_pan", number(v), name(id) + panText(v));
    act(Act::Kind::Pan, ids, v);
    return true;
}

bool Reader::muteSolo(Clause& c) {
    const std::vector<Hit> found = hits(c);
    const bool noun = std::any_of(found.begin(), found.end(), [](const Hit& h) { return !h.all; });
    const bool off = c.verb({Do::Remove, Do::Off}), dry = (c.any({"sin voz", "sin la voz", "sin voces", "sin las voces", "sin mi voz"}) && c.verb({Do::Hear, Do::Play, Do::Leave, Do::Add, Do::Want, Do::Sound})) ||   // "quiero oír el beat sin la voz"
                                                                (c.verb({Do::Remove, Do::Take, Do::Make, Do::Want}) && (c.has("karaoke") || c.any({"la voz a la cancion", "la voz de la cancion", "la voz al tema", "la voz del tema", "las voces a la cancion"})));
    const bool does = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Up || x.verb == Do::Down || x.verb == Do::Soften || x.verb == Do::Move || x.verb == Do::Tune || x.verb == Do::Compress || x.verb == Do::Record; });   // "nomás bájale a la guitarra"
    const bool out = c.has("fuera") && !c.any({"como si fuera", "fuera de"});   // "los dobles fuera"
    const bool solo = c.any({"en solo", "el solo", "los solos"}) || (noun && !does && c.any({"solo", "sola", "solas", "solos", "solamente"}) && (c.verb({Do::Leave, Do::Hear, Do::Want, Do::Add, Do::Play}) || c.t[0].w == "solo" || c.t[0].w == "solamente" || c.size() <= 3));
    const bool back = (c.verb({Do::Back}) && (noun || c.any({"a poner", "a activar", "a encender", "a meter", "a sonar"}))) || c.verb({Do::On}) || (off && c.any({"mute", "muteado", "silencio"}));
    const bool mute = !back && (c.verb({Do::Mute}) || c.any({"en silencio", "muteado"}) || (c.verb({Do::Off}) && noun) || (c.verb({Do::Extra}) && noun && !c.first(Kind::Tone)) || (out && noun && !does) || (c.verb({Do::Remove, Do::Take}) && !c.first(Kind::Format) && noun && c.size() <= 6 && !amount(c).has && !c.any({"pista", "pistas", "ruido", "todo", "volumen", "nivel", "mas"})));
    if (!solo && !back && !mute && !dry) return false;
    if (!needProject()) return true;
    Strs ids;
    if ((dry || (solo && !off && c.any({"la musica", "la instrumental"}))) && !group("voces").empty()) {   // "deja solo la música": callan las voces, y nada más
        for (const std::string& id : group("voces"))
            if (!track(id)->mute) select(id), step("track.mute", "on", "Silenciar " + name(id)), track(id)->mute = true, ids.push_back(id);
        if (ids.empty()) note("Las voces ya están en silencio.");
        act(Act::Kind::Mute, group("voces"), 0, "on");
        return true;
    }
    if (off && c.any({"los solos", "el solo"}) && !noun) {
        for (const ProducerTrack& t : tracks_)
            if (t.solo) select(t.id), step("track.solo", "off", "Quitar el solo de " + name(t.id)), ids.push_back(t.id);
        c.any({"todos"});
        if (ids.empty()) return note("No hay ninguna pista en solo."), true;
        act(Act::Kind::Other, ids);
        return true;
    }
    if (solo) {
        if (!targets(c, ids, Aim::Any, false)) return true;
        for (const std::string& id : ids) {
            ProducerTrack* t = track(id);
            if (t->solo == !off) {
                note(name(id) + (off ? " no está en solo." : " ya está en solo."));
                continue;
            }
            select(id);
            step("track.solo", off ? "off" : "on", (off ? "Quitar el solo de " : "Que suene solo ") + name(id));
            t->solo = !off;
        }
        act(Act::Kind::Other, ids);
        return true;
    }
    if (back && (!noun || c.has("pistas"))) {   // "vuelve a activar todo"
        if (found.empty() && !c.any({"mute", "todo", "todas", "todos"})) return false;
        for (const ProducerTrack& t : tracks_)
            if (t.mute) ids.push_back(t.id);
        if (ids.empty()) return note("No hay ninguna pista silenciada."), true;
    } else if (!targets(c, ids, Aim::Any, false)) {
        return true;
    }
    c.any({"otra vez", "de nuevo", "otra", "no me gusta", "no me gustan", "no me convence", "no me convencen"});   // "los dobles fuera, no me gustan"
    Strs did;
    for (const std::string& id : ids) {
        ProducerTrack* t = track(id);
        if (t->mute == mute) {
            note(name(id) + (mute ? " ya está en silencio." : " ya suena."));
            continue;
        }
        select(id);
        step("track.mute", mute ? "on" : "off", (mute ? "Silenciar " : "Volver a oír ") + name(id));
        t->mute = mute;
        did.push_back(id);
    }
    act(Act::Kind::Mute, did.empty() ? ids : did, 0, mute ? "on" : "off");
    return true;
}

// --------------------------------------------------------------------------------------------------------------- Efectos

void Reader::send(const Strs& ids, double db, bool less) {
    db = std::clamp(db, -40.0, 0.0);
    for (const std::string& id : ids) {
        std::optional<float>& was = track(id)->reverbDb;
        select(id);
        step("track.send_reverb", number(db), (!was ? (less ? "Menos reverb en " : "Reverb en ") : db > double(*was) ? "Más reverb en " : "Menos reverb en ") + name(id));
        was = float(db);
    }
    act(Act::Kind::Send, ids, db, "reverb");
}
void Reader::addFx(const Strs& ids, const std::string& fx, double much) {
    static const std::map<std::string, const char*> text = {{"deesser", "Suavizar las eses de "}, {"tune", "Afinar sola "}, {"gate", "Quitar el ruido entre frases de "}, {"compressor", "Compresor en "}, {"eq", "Ecualizador en "}, {"delay", "Eco en "}, {"saturation", "Saturación en "}, {"limiter", "Limitador en "}, {"reverb", "Reverb en "}};
    for (const std::string& id : ids) {
        const ProducerTrack* t = track(id);
        if (t && t->fx && std::find(t->fx->begin(), t->fx->end(), fx) != t->fx->end()) {
            note(name(id) + " ya tiene " + fxName(fx) + ": le pongo más.");
            moreFx({id}, fx, 1);
            continue;
        }
        select(id);
        std::string how = text.count(fx) ? text.at(fx) : fx + " en ";
        if (much != 0 && how.ends_with(" en ")) how = (much < 0 ? "Un poco de " : "Bastante ") + fxName(fx) + " en ";
        step("fx.add", fx + (much ? " " + number(much) : std::string()), how + name(id));
    }
    act(Act::Kind::Fx, ids, 0, fx);
}
void Reader::tuneTo(const Strs& ids, const std::string& how) {
    Strs without = ids;
    std::erase_if(without, [&](const std::string& id) { const ProducerTrack* t = track(id); return t && t->fx && !lacksFx(id, "tune"); });
    if (!without.empty()) addFx(without, "tune");
    else act(Act::Kind::Fx, ids, 0, "tune");
    for (const std::string& id : ids) select(id), step("fx.set", how == "soft" ? "tune speed 60" : "tune speed 0", "Que en " + name(id) + (how == "soft" ? " no se note" : " se note mucho"));
    acts_.back().ids = about_ = ids, acts_.back().how = how;
    closed_ = r_.plan.steps.size();
}
void Reader::moreFx(const Strs& ids, const std::string& fx, double steps) {
    for (const std::string& id : ids) {
        if (lacksFx(id, fx)) {
            if (steps < 0) note(name(id) + " no tiene " + fxName(fx) + ".");
            else addFx({id}, fx);
            continue;
        }
        select(id);
        step("fx.nudge", fx + " " + number(steps), (steps < 0 ? "Menos " : "Más ") + fxName(fx) + " en " + name(id));
    }
    act(Act::Kind::Fx, ids, steps, fx);
}
bool Reader::lacksFx(const std::string& id, const std::string& fx) const {
    const ProducerTrack* t = track(id);
    if (!t || !t->fx) return false;
    return fx == "todos" ? t->fx->empty() : std::find(t->fx->begin(), t->fx->end(), fx) == t->fx->end();
}
void Reader::dropFx(const Strs& ids, const std::string& fx) {
    Strs did;
    for (const std::string& id : ids) {
        if (lacksFx(id, fx)) {
            note(name(id) + (fx == "todos" ? " no tiene ningún efecto." : " no tiene " + fxName(fx) + "."));
            continue;
        }
        select(id);
        step("fx.remove", fx, "Quitar " + std::string(fx == "todos" ? "todos los efectos" : fx == "reverb" ? "la reverb" : "el " + fxName(fx)) + " de " + name(id));
        if (fx == "reverb" || fx == "todos") track(id)->reverbDb.reset();
        did.push_back(id);
    }
    act(Act::Kind::NoFx, did.empty() ? ids : did, 0, fx);
}

void Reader::bypass(const Strs& ids, const Strs& fx, bool off) {
    for (const std::string& f : fx)
        for (const std::string& id : ids) select(id), step("fx.bypass", f + (off ? " on" : " off"), (off ? "Apagar " : "Encender ") + std::string(f == "todos" ? "los efectos" : "el " + fxName(f)) + " de " + name(id));
    act(Act::Kind::Other, ids);
}

// "el bombo y el bajo se pisan", "que el 808 se aparte con el bombo", "déjale sitio a la voz", "que el beat baje cuando canto"
bool Reader::clash(Clause& c) {
    if (const size_t when = std::min({c.find("cuando"), c.find("mientras"), c.find("cada vez que")}); when > 0 && when < c.size() && c.verb({Do::Down}) && !lead().empty()) {
        Strs who;
        std::string source;
        for (const Hit& h : hits(c)) {
            if (h.missing()) return missing(c, h.noun);
            if (h.from > when && !h.all) source = h.ids[0];
            else if (!h.all) who = h.ids;
        }
        if (source.empty() && std::any_of(c.t.begin() + long(when), c.t.end(), [](const Token& x) { return x.verb == Do::Sing || x.w == "hablo" || x.w == "habla"; })) source = lead();
        std::erase(who, source);
        if (!who.empty() && !source.empty()) {
            c.see(0, c.size());
            select(who[0]);
            std::string all;
            for (const std::string& id : who) all += (all.empty() ? "" : "|") + id;
            step("track.sidechain", source + (who.size() > 1 ? " " + all : ""), "Que " + (who.size() > 1 ? "la música" : name(who[0])) + " baje un poco cuando suena " + name(source));
            act(Act::Kind::Other, who);
            return true;
        }
    }
    // "que el beat entre cuando empiezo a cantar": callado en la intro, hasta que entra la voz
    if (const size_t when = std::min(c.find("cuando"), c.find("con la voz")); when > 0 && when < c.size() && c.any({"entre", "entren", "empiece", "empiecen", "arranque", "salga"}) && !ctx_.sections.empty() && std::any_of(c.t.begin() + long(when), c.t.end(), [](const Token& x) { return x.verb == Do::Sing || x.verb == Do::Begin || x.val == "voz"; })) {
        Strs who;
        for (const Hit& h : hits(c)) {
            if (h.missing()) return missing(c, h.noun);
            if (h.from < when && !h.all && !vocal(h.ids[0])) who.insert(who.end(), h.ids.begin(), h.ids.end());
        }
        const std::string first = ctx_.sections.front().name;
        if (!who.empty()) {
            c.done();
            if (producerNormalize(first).rfind("intro", 0) != 0) return ask("¿Dónde entra la voz? Pon el cursor ahí y márcalo: así sé hasta dónde callar " + name(who[0]) + ".", {{"Aquí empieza la estrofa", "marca aquí Verso"}, {"Hasta el final de " + first, "calla " + track(who[0])->name + " en " + first}}), true;
            return sectionGain(first, who, -60), note("Doy por hecho que la voz entra donde acaba " + inQuotes(first) + "."), true;
        }
    }
    const bool room = c.any({"sitio", "hueco", "espacio"}) && c.verb({Do::Leave, Do::Make, Do::Add}), away = c.any({"se aparte", "se aparten", "aparte", "aparta", "sidechain"}), fight = c.verb({Do::Clash}) || c.any({"se pisan", "se chocan"});
    if (!room && !away && !fight) return false;
    if (fight && !c.any({"se pisan", "se chocan", "se pelean", "se peleen", "se pisen"})) {   // "los coros pisan a la voz": baja quien pisa
        const size_t v = size_t(std::find_if(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Clash; }) - c.t.begin());
        Strs who;
        bool onto = false;
        for (const Hit& h : hits(c)) {
            if (h.missing() || h.all) continue;
            if (h.from < v) who = h.ids;
            else if (h.from > 0 && (c.t[h.from - 1].w == "la" || c.t[h.from - 1].w == "al" || c.t[h.from - 1].w == "los" || c.t[h.from - 1].w == "las" || c.t[h.from - 1].w == "mi")) onto = true;
        }
        if (!who.empty() && onto && !(c.t[v - 1].w == "se")) return c.done(), volume(who, -2, false), complained_ = true;
    }
    c.has("no");   // "que no se peleen"
    if (!needProject()) return true;
    std::string kick, low, voice, other;
    Strs all;
    for (const Hit& h : hits(c)) {
        if (h.missing()) return missing(c, h.noun);
        if (h.all || (h.noun == "beat" && h.ids.size() > 1)) continue;   // la música en varias pistas: se busca abajo cuáles estorban
        const std::string& id = h.ids[0];
        const ProducerTrack* t = track(id);
        const std::string n = producerNormalize(t->name);
        all.push_back(id);
        if (h.noun == "bombo" || n.rfind("bombo", 0) == 0 || n.rfind("kick", 0) == 0) kick = id;
        else if (isVocalRole(t->role)) voice = id;
        else if (t->role == TrackRole::Bass || h.noun == "bajo") low = id;
        else other = id;
    }
    const std::string follower = !low.empty() ? low : other;
    if (!kick.empty() && !follower.empty()) {
        select(follower);
        step("track.sidechain", kick, name(follower) + " baja un momento con cada golpe de " + name(kick));
        act(Act::Kind::Other, {follower});
        return true;
    }
    if (voice.empty() && room) voice = lead();
    Strs busy = !other.empty() ? Strs{other} : !low.empty() ? Strs{low} : backing();
    if (busy.empty())   // sin un archivo con la música: los instrumentos que suenan donde la voz
        for (const ProducerTrack& t : tracks_)
            if (!isVocalRole(t.role) && t.role != TrackRole::Drums && t.role != TrackRole::Bass && t.role != TrackRole::Ambience) busy.push_back(t.id);
    if (!voice.empty() && !busy.empty()) {
        for (const std::string& id : busy) select(id), step("tone.shape", "presencia -3", "Dejar sitio a " + name(voice) + " en " + name(id) + " (-3 dB donde está la voz)");
        act(Act::Kind::Tone, busy, -3, "presencia");
        return true;
    }
    if (fight && all.size() == 2 && all[0] != all[1]) {   // "la guitarra y el piano chocan"
        const std::string a = track(all[0])->name, b = track(all[1])->name;
        c.done();
        return ask("¿Cómo los separo?", {{"Uno a cada lado", "pon " + a + " y " + b + " a los lados"}, {"Que mande " + inQuotes(a), "baja la presencia de " + b + " 3 dB"}, {"Que mande " + inQuotes(b), "baja la presencia de " + a + " 3 dB"}}), true;
    }
    ask("¿Qué pista se aparta, y con cuál?", !kick.empty() ? which(c, {}) : std::vector<Option>());
    return true;
}

bool Reader::effects(Clause& c) {
    if (c.any({"sin que distorsione", "sin que sature", "sin que se rompa"}) || (c.has("la puerta") && c.verb({Do::Open, Do::Close}))) return false;
    if (c.verb({Do::Remove}) && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.w == "pusiste" || x.w == "puesto" || x.w == "metiste" || x.w == "metido" || x.w == "hiciste" || x.w == "echaste"; }) && c.any({"todo", "todo lo", "lo que"})) {   // "quítale todo lo que le pusiste a la voz"
        Strs ids;
        for (const Hit& h : hits(c))
            if (!h.all && !h.missing()) ids.insert(ids.end(), h.ids.begin(), h.ids.end());
        if (!ids.empty()) return c.done(), dropFx(ids, "todos"), true;
    }
    if (c.first(Kind::AnyFx) && (c.verb({Do::Duplicate}) || c.any({"mismos", "iguales", "igual que"}))) {   // "copia los efectos de la voz a los coros"
        if (!needProject()) return true;
        Strs named;
        for (const Hit& h : hits(c)) {
            if (h.missing()) return missing(c, h.noun);
            if (!h.all) named.insert(named.end(), h.ids.begin(), h.ids.end());
        }
        const std::string from = named.size() > 1 ? named[0] : !about_.empty() ? about_[0] : lead();
        if (named.size() > 1) named.erase(named.begin());
        std::erase(named, from);
        if (named.empty() || from.empty()) return ask("¿A qué pista copio los efectos?", which(c, {})), true;
        for (const std::string& id : named) select(id), step("fx.copy", from, "Poner en " + name(id) + " los efectos de " + name(from));
        act(Act::Kind::Other, named);
        return true;
    }
    // Se quejan de las eses, o "comprime la voz": el efecto va dicho de otra forma.
    Strs fx;
    const auto add = [&](const char* k) {
        if (std::find(fx.begin(), fx.end(), k) == fx.end()) fx.push_back(k);
    };
    for (size_t i = 0; i < c.size(); ++i)
        if (c.t[i].kind == Kind::Fx) add(c.t[i].val.c_str()), c.see(i, i + 1);
    const bool broken = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Saturate && !x.order && !x.infinitive; });   // "está saturada"
    const bool named = !fx.empty();
    const bool crackles = !c.verb({Do::Add}) && ((broken && c.verb({Do::Saturate})) || c.any({"saturando", "distorsiona", "distorsionando", "satura mucho", "se satura", "clipea", "clipeando", "suena rota", "suena roto", "petardea"}));
    if (crackles && !named && c.verb({Do::Down})) return false;   // "bájale a todo, que está tronando": ya dice qué hacer
    if (crackles && !named) {   // suena roto: demasiado nivel
        Strs ids;
        if (!needProject() || !targets(c, ids)) return true;
        if (hits(c).empty() && about_.empty()) ids = {"@master"};
        return volume(ids, -3, false), true;
    }
    if (c.any({"muy comprimido", "muy comprimida", "demasiado comprimido", "demasiado comprimida", "muy apretado", "muy apretada", "tan comprimido", "tan comprimida"})) {   // sobra compresor: quitarle, y no ponerle otro
        Strs who;
        for (const Hit& h : hits(c))
            if (!h.all && !h.missing()) who = h.ids;
        return who.empty() ? false : (moreFx(who, "compressor", -1), true);
    }
    if (c.verb({Do::Compress})) add("compressor");
    if (c.verb({Do::Equalize})) add("eq");
    if (c.verb({Do::Saturate})) add("saturation");
    const bool every = c.first(Kind::AnyFx) != nullptr, sibilant = c.any({"eses", "sibilancias", "sibilancia", "las s", "la s"});
    const Token* place = c.first(Kind::Place);
    const Token* wet = c.first(Kind::Tone, "seca") ? c.first(Kind::Tone, "seca") : c.first(Kind::Tone, "mojada");
    if (sibilant) add("deesser");
    if (fx.empty() && !every && !(place && c.any({"en un", "en una", "como en", "de una", "de un"})) && !wet) return false;
    if (!needProject()) return true;
    const Aim aim = c.any({"frase", "frases", "palabras"}) || sibilant || place || wet || (named && fx[0] == "tune") ? Aim::Voice : Aim::Any;
    Strs ids;

    // Solo en unas palabras no se puede: se dice, y se ofrece lo mismo en toda la pista.
    if (named && !c.verb({Do::Remove, Do::Off}) && (c.any({"ultima palabra", "ultimas palabras", "unas palabras", "algunas palabras", "una palabra", "ultima frase", "ultima silaba", "final de cada frase", "finales de frase"}) || (c.has("solo") && c.any({"palabra", "palabras", "frase", "frases"})))) {
        if (!targets(c, ids, Aim::Voice, false)) return true;
        c.done();
        const std::string n = track(ids[0])->name, what = fxName(fx[0]);
        return ask("El efecto va en la pista entera: solo en unas palabras, todavía no.", {{"Un poco de " + what + " en toda " + inQuotes(n), "ponle un poco de " + what + " a " + n}}), true;
    }
    if (fx.empty() && !every) {   // "como en una iglesia", "la voz está muy seca", "la quiero más seca"
        if (!targets(c, ids, aim, false)) return true;
        const bool told = c.any({"esta", "estan", "queda", "quedo", "suena", "suenan", "se oye", "muy", "demasiado", "tan"});
        const bool wish = c.any({"mas"}) || c.verb({Do::Want, Do::Add, Do::Make, Do::Leave}) || !told, dry = wet && wet->val == "seca";
        if (dry && c.any({"sin nada", "a pelo", "del todo", "sin nada de nada", "totalmente"})) return dropFx(ids, "reverb"), dropFx(ids, "delay"), true;   // "la voz sequita, sin nada"
        const bool less = dry == wish;
        if (!place)
            for (const std::string& id : Strs(ids)) {   // desde lo que lleva ahora. "La voz seca", y no lleva reverb: ponérsela sería lo contrario
                const ProducerTrack* const t = track(id);
                if (t->reverbDb) send({id}, double(*t->reverbDb) + (less ? -2 : 1) * kSendStep);
                else if (less && lacksFx(id, "reverb")) note(name(id) + " ya está seca: no lleva reverb.");
                else if (t->fx && !lacksFx(id, "reverb")) moreFx({id}, "reverb", less ? -2 : 1);
                else continue;
                std::erase(ids, id);
            }
        if (ids.empty()) return true;
        if (place) send(ids, c.any({"grande", "enorme"}) || place->val == "grande" ? -9 : -17);
        else send(ids, less ? -20 : kSendDb, less);
        return true;
    }
    const bool without = c.has("sin"), fewer = c.has("menos") || c.any({"demasiado", "demasiada", "demasiados", "demasiadas", "tanto", "tanta", "tantos"}) || c.verb({Do::Down, Do::Soften, Do::Extra, Do::Annoy}) || (c.any({"mucho", "mucha", "muy"}) && !ownVerb(c) && !c.verb({Do::Want}) && c.t[0].w != "con");
    const bool more = c.has("mas") || c.verb({Do::Up}), on = c.verb({Do::On}), off = c.verb({Do::Off, Do::Mute});
    const Clause* prev = i_ > 0 ? &cl_[i_ - 1] : nullptr;   // "quítale el eco | y la reverb a la voz"
    const bool goesOn = prev && !ownVerb(c) && (c.join == "y" || c.join == ",") && !more && !fewer;
    const bool drop = c.verb({Do::Remove, Do::Take, Do::Clean}) || without || (goesOn && prev->verb({Do::Remove, Do::Take}));

    // La pista puede venir en la orden de después: "ponle compresor | y luego reverb a la voz".
    const bool own = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun() || x.kind == Kind::All; });
    if (!own && acts_.empty())
        for (int k = 1; ids.empty() && next(k) && !ownVerb(*next(k)) && next(k)->first(Kind::Fx); ++k)
            for (const Hit& h : hits(*next(k)))
                if (!h.all && !h.missing()) ids = h.ids;
    const Amount part = amount(c);
    const bool told = fewer && !ownVerb(c);   // "se oye con mucho eco": es la voz, aunque esté elegida otra pista
    if (ids.empty() && !targets(c, ids, own ? aim : drop || every || on || off || told || (fewer && c.verb({Do::Down})) ? Aim::Voice : aim, true)) return true;

    const bool master = ids.size() == 1 && ids[0] == "@master";
    if (master && named && fx[0] == "limiter" && !drop) {
        step("fx.master_limiter", "", "Limitador en toda la mezcla");
        act(Act::Kind::Other, ids);
        return true;
    }
    if (master) return ask("¿En qué pista? En la mezcla entera es mejor el mastering.", {{"En la voz", (drop ? "quita " : "ponle ") + fxName(fx.empty() ? "todos" : fx[0]) + " a la voz"}, {"Masterizar", "masteriza la canción"}}), true;
    if (off || (on && !drop) || (without && c.verb({Do::Hear}))) return bypass(ids, every || fx.empty() ? Strs{"todos"} : fx, !on), true;   // apagar o encender, sin quitar
    if (every && fx.empty()) {
        if (drop) return dropFx(ids, "todos"), true;
        return false;   // "ponle efectos a la voz": una cadena, no uno suelto
    }
    Amount a = amount(c);
    if (c.any({"que no se note", "que apenas se note", "que casi no se note", "que se note poco"}) && fx[0] != "tune") a.has = a.word = true, a.v = 1;
    const bool plainer = named && fx[0] == "tune" && c.has("mas") && c.any({"natural", "suave", "suavecito", "disimulado", "discreto", "sutil", "humano", "humana"});   // "el autotune más natural": menos
    if (plainer) return moreFx(ids, "tune", -1), true;
    const bool hides = (c.has("no") && c.any({"que se note", "que se noten", "que se oiga", "que se escuche"})) || c.any({"no se note", "apenas se note", "casi no se note", "se note poco", "no se nota", "apenas se nota"}) || (c.has("no") && c.first(Kind::Tone, "robot"));
    const bool strong = !hides && (c.first(Kind::Loud) || c.any({"a tope", "marcado", "que se note", "que se nota", "a saco", "a lo bestia", "agresivo", "descarado", "exagerado", "tpain"}) || (fx[0] == "tune" && c.any({"duro", "robot", "se nota mucho", "se note mucho", "mucho autotune", "a muerte"})));   // "autotune bien fuerte"
    const double much = a.word ? (a.v <= 1 ? 0.5 : a.v >= 3 ? 2 : 1) : strong ? 2 : 1;
    c.any({"mas largo", "mas larga", "largo", "larga", "al tempo", "tempo"}), c.verb({Do::Fix, Do::Lack});
    if (drop || fewer) c.any({"lejos", "lejano", "lejana", "al fondo"});   // "quítale tanto eco, que suena lejos"
    if (named && fx[0] == "tune") c.any({"duro", "suave", "suavecito", "suavecita", "natural", "naturalito", "despacito", "leve", "levecito"});
    if (sibilant) c.any({"oidos", "los oidos", "me duelen", "duelen"}), c.verb({Do::Harsh, Do::Annoy, Do::Extra, Do::Fix, Do::Soften, Do::Down, Do::Remove});
    if (std::string k; named && fx[0] == "tune" && key(c, k) && k != ctx_.key) step("project.set_key", k, "Tonalidad: " + keyText(k));
    for (const std::string& f : fx) {
        if (f == "deesser" && sibilant) {
            addFx(ids, f);
        } else if (drop && !(part.word && part.v <= 1)) {   // "quítale un poco de reverb": solo un poco
            dropFx(ids, f);
        } else if (f == "reverb") {
            const double plain = place ? (place->val == "grande" || c.any({"grande", "enorme"}) ? -9 : -17) : kSendDb;   // "reverb como si fuera una catedral"
            for (const std::string& id : ids) {
                const std::optional<float> now = track(id)->reverbDb;
                const bool less = fewer || drop, relative = (less || more) && !(a.has && !a.word);
                if (relative && !now && track(id)->fx && !lacksFx(id, f)) {   // la lleva puesta en la pista, no por un envío
                    moreFx({id}, f, less ? -much : much);
                } else if (less && lacksFx(id, f)) {
                    note(name(id) + " no tiene reverb.");
                } else {
                    const double base = now ? double(*now) : kSendDb;
                    send({id}, a.has && !a.word ? -std::fabs(a.v) : less ? base - kSendStep * much : more ? base + kSendStep * much : a.word ? (a.v <= 1 ? -18 : -9) : c.any({"a tope", "bien de"}) ? -9 : plain);
                }
                if (acts_.size() > 1 && ids.size() > 1 && id != ids[0]) {   // un solo acto para todas
                    const size_t from = acts_[acts_.size() - 2].from;
                    acts_.erase(acts_.end() - 2);
                    acts_.back().from = from;
                    acts_.back().ids = ids;
                }
            }
            about_ = ids;
        } else if (fewer || drop || (more && !c.verb({Do::Add}))) {
            moreFx(ids, f, fewer || drop ? -much : much);
        } else {
            const bool soft = hides || c.any({"suave", "suavecito", "suavecita", "natural", "naturalito", "leve", "sutil", "disimulado", "discreto"}) || (a.word && a.v <= 1);
            if (f == "tune" && (strong || soft)) tuneTo(ids, soft ? "soft" : "strong");
            else addFx(ids, f, f == "tune" || !a.word ? 0 : a.v <= 1 ? -1 : a.v >= 3 ? 2 : 0);
        }
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------- Color

void Reader::shape(const Strs& ids, const std::string& quality, double db) {
    db = std::clamp(db, -9.0, 9.0);
    const bool special = quality == "telefono" || quality == "agua";
    for (const std::string& id : ids) {
        if (id != "@master") select(id);
        const std::string where = id == "@master" ? "toda la mezcla" : name(id);
        const std::string text = quality == "telefono" ? "Que " + where + " suene como por teléfono" : quality == "agua" ? "Que " + where + " suene como debajo del agua" : (db > 0 ? "Más " : "Menos ") + moves::qualityName(quality) + " en " + where;
        step(id == "@master" ? "tone.master" : "tone.shape", quality + (special ? "" : " " + number(db)), text);
    }
    act(Act::Kind::Tone, ids, db, quality);
}

// "más brillo", "suena apagada", "le sobran graves", "que pegue más el bombo". Lo que se dice como queja se arregla al revés.
bool Reader::tone(Clause& c) {
    struct Want {
        std::string quality;
        int way;
    };
    std::vector<Want> wants;
    if (c.verb({Do::Record, Do::Export, Do::Save}) || c.any({"clip", "audio", "archivo"}) || (c.any({"estoy", "la vida"}) && hits(c).empty())) return false;   // "graba en el disco duro", "pega el clip", "estoy aburrido"
    if (c.any({"no llego a", "no alcanzo", "no llego", "no me salen los"})) return false;   // "no llego a los agudos" va del tono de la canción, no del color
    const size_t covers = size_t(std::find_if(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Mask; }) - c.t.begin());   // "los graves se comen todo": sobran
    const bool ordered = c.verb({Do::Want, Do::Add, Do::Make, Do::Leave, Do::Up, Do::Convert}) || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Sound && x.wish; }) || c.any({"que suene", "que suenen", "que este", "que sea", "que quede", "ponla", "ponlo"});
    const bool less = c.verb({Do::Remove, Do::Down, Do::Soften, Do::Cut, Do::Extra, Do::Annoy, Do::Clean, Do::Take}) || c.any({"menos", "sin"});
    const bool excess = c.any({"demasiado", "demasiada", "demasiados", "demasiadas", "tanto", "tantos", "tan"}) || (c.any({"mucho", "mucha", "muchos", "muchas", "muy"}) && !ordered);
    const bool negated = c.has("no") && !c.verb({Do::Want}), stays = c.any({"esta", "estan", "queda", "quedan"}) || c.verb({Do::Sound});
    // "más suave", para lo que no es la voz, es más bajo.
    if (c.any({"suave", "suaves", "suavecito", "suavecita"}) && !c.verb({Do::Soften}) && !hits(c).empty())
        if (const Hit h = hits(c)[0]; !h.all && !h.missing() && !vocal(h.ids[0])) return volume(h.ids, c.has("menos") ? 2 : -2, false), true;
    for (size_t i = 0; i < c.size(); ++i) {
        const Token& x = c.t[i];
        if (x.kind != Kind::Tone || x.val == "seca" || x.val == "mojada") continue;
        c.see(i, i + 1);
        const size_t cut = x.val.find_first_of("+-=");
        const std::string q = x.val.substr(0, cut), mark = cut == std::string::npos ? "" : x.val.substr(cut);
        if (mark.empty()) {   // teléfono, robot, agua
            c.first(Kind::AnyFx);
            if (x.w == "radio" && !c.any({"efecto", "antigua", "antiguo", "vieja", "viejo", "como una radio"}) && !c.verb({Do::Add})) return false;
            const bool without = less || negated || c.any({"tan", "demasiado"}) || (c.verb({Do::Sound}) && !ordered);   // "que no suene tan robótica", "suena a robot"
            if (without) {
                Strs ids;
                if (!needProject() || !targets(c, ids, Aim::Voice, false)) return true;
                if (q == "ardilla" || q == "demonio") return shape(ids, "cuerpo", q == "ardilla" ? 2 : -2), true;
                for (const std::string& id : ids) {
                    select(id);
                    if (q == "robot") step("fx.nudge", "tune -1", "Menos autotune en " + name(id) + ", para que suene natural");
                    else step("tone.shape", "normal", "Que " + name(id) + " vuelva a sonar normal");
                }
                q == "robot" ? act(Act::Kind::Fx, ids, -1, "tune") : act(Act::Kind::Other, ids);   // y luego «menos» sigue siendo de lo mismo
                return true;
            }
            wants.push_back({q, 1});
            continue;
        }
        const auto drum = [&] {
            const std::vector<Hit> f = hits(c);
            return !f.empty() && (f[0].noun == "bombo" || f[0].noun == "caja" || f[0].noun == "bateria" || f[0].noun == "bajo");
        };
        if (q == "dureza" && (c.verb({Do::Hit, Do::Boom}) || (c.has("mas") && !stays && drum()))) {   // "que el 808 pegue duro", "dale más duro al bombo": con fuerza
            wants.push_back({"pegada", less || negated ? -1 : 1});
            continue;
        }
        const bool noun = mark[0] == '=', defect = mark.back() == '!', eats = covers < c.size() && i < covers;
        const int sign = mark[0] == '-' ? -1 : 1;
        int way;
        if (covers < c.size() && i > covers) return false;   // "el bajo se come los medios": eso es del bajo
        if (eats) c.verb({Do::Mask}), c.first(Kind::All), c.any({"todo", "la mezcla"});
        if (const auto same = std::find_if(wants.begin(), wants.end(), [&](const Want& w) { return w.quality == q; }); same != wants.end()) {   // "dale vida, que está como muerta": es lo mismo. Lo que se pide manda sobre cómo está
            if (!defect && (c.has("mas") || ordered)) same->way = less ? -sign : sign;
            continue;
        }
        if (noun) way = defect ? -1 : less || excess || eats ? -1 : 1;
        else if (less) way = -sign;                               // "menos chillona", "quítale lo metálico"
        else if (defect) way = (ordered || (c.has("mas") && !stays)) && !c.has("no") ? sign : -sign;   // "la voz más oscura" lo pide; "suena oscura" se queja
        else if (excess && !ordered) way = -sign;                 // "está muy brillante"
        else if (c.has("mas") || ordered || negated || c.verb({Do::Lack})) way = sign;
        else return false;                                        // "la voz suena clara": es un elogio
        wants.push_back({q, way});
    }
    if (wants.empty()) {
        const bool asked = ordered || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Boom && x.wish; });   // "que retumbe" lo pide; "retumba" se queja
        if (foreign(c) && !c.any({"los oidos", "el oido", "mis oidos"})) return false;   // "me duele la cabeza"
        if (c.verb({Do::Boom, Do::Hit}) && c.any({"los oidos", "el oido", "mis oidos", "los timpanos"})) wants.push_back({"dureza", -1});   // "la caja me revienta los oídos"
        else if (c.verb({Do::Boom})) wants.push_back({"graves", asked && !c.has("no") ? 1 : -1});
        else if (c.verb({Do::Harsh, Do::Soften})) wants.push_back({"dureza", c.has("no") ? 1 : -1});
        else if (c.verb({Do::Shine})) wants.push_back({"brillo", less ? -1 : 1});
        else if (c.verb({Do::Hit})) wants.push_back({"pegada", less ? -1 : 1});
        else return false;
    }
    if (!needProject()) return true;
    if (const bool low = c.any({"mas grave", "muy aguda", "muy agudo", "demasiado aguda"}), high = c.any({"mas aguda", "mas agudo", "muy grave", "demasiado grave"}); (low || high) && !hits(c).empty() && !hits(c)[0].missing() && !hits(c)[0].all) {
        const std::string n = track(hits(c)[0].ids[0])->name;
        c.done();
        if (low) return ask("¿Con más graves, o que suene más abajo de tono?", {{"Más graves", "sube los graves de " + n}, {"Un tono más abajo", "baja " + n + " un tono"}}), true;
        return ask("¿Con menos graves, o que suene más arriba de tono?", {{"Menos graves", "baja los graves de " + n}, {"Un tono más arriba", "sube " + n + " un tono"}}), true;
    }
    c.any({"no sobresale", "oidos", "los oidos", "fino", "sonido", "chico", "nada", "lleno", "llena", "rapeo", "rapido", "tapada", "tapado"}), c.verb({Do::Lack, Do::Clear, Do::Sing}), c.first(Kind::Platform);
    Strs ids;
    const bool low = std::any_of(wants.begin(), wants.end(), [](const Want& w) { return w.quality == "pegada" || w.quality == "graves"; });   // sin decir de quién, no es de la voz
    if ((c.has("hay") || (low && about_.empty())) && hits(c).empty()) ids = {"@master"};
    else if (!targets(c, ids, Aim::Voice)) return true;
    const Amount a = amount(c);
    // "me quedó finita, engórdala": ya está
    if (i_ > 0 && !acts_.empty() && acts_.back().kind == Act::Kind::Tone && acts_.back().ids == ids && wants.size() == 1 && acts_.back().what == wants[0].quality && (acts_.back().value > 0) == (wants[0].way > 0) && hits(c).empty()) return true;
    for (const Want& w : wants) {
        std::string q = w.quality;
        const bool drums = std::all_of(ids.begin(), ids.end(), [&](const std::string& id) { const ProducerTrack* t = track(id); return t && (t->role == TrackRole::Drums || t->role == TrackRole::Bass || t->role == TrackRole::Instrumental); });
        if (q == "vida") q = drums ? "pegada" : "brillo";
        if (q == "pegada" && !drums && ids[0] != "@master") return volume(ids, w.way * 2, false), true;   // la fuerza de una voz es su volumen
        if (q == "ardilla" || q == "demonio") {
            ids = onlyVoices(ids);
            for (const std::string& id : ids) {
                select(id);
                step("track.select_clips", "", "Elegir sus clips");
                step("clip.pitch", q == "ardilla" ? "7" : "-6", std::string(q == "ardilla" ? "Subir " : "Bajar ") + name(id) + (q == "ardilla" ? " 7 semitonos, voz de ardilla" : " 6 semitonos, voz de monstruo"));
            }
            act(Act::Kind::Other, ids);
            continue;
        }
        if (q == "robot") {
            tuneTo(ids, "strong");
            continue;
        }
        const double base = q == "graves" && c.verb({Do::Boom}) ? 3 : 2;
        shape(ids, q, w.way * std::clamp(a.has ? (a.word ? std::max(1.0, a.v) : a.v) : base, 0.5, 9.0));
    }
    return true;
}

}  // namespace surge::lang
