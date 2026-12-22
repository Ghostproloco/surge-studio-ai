// La voz grabada, con palabras: limpiarla, cuadrarla, afinarla, doblarla y ponerle su cadena; y las voces entrenadas.
#include <algorithm>
#include <set>

#include "services/beat/beat.h"
#include "services/producer/language_internal.h"
#include "services/vocal/vocal_analysis.h"

namespace surge::lang {

namespace {

// El estilo de la cadena: el que se nombra, el de la instrumental que hay o uno que va con todo.
std::string styleFor(const std::string& words, const ProducerContext& ctx) {
    vocal::Style s = vocal::Style::Pop;
    beat::BeatRequest b;
    if (!vocal::styleFromText(words, s) && !ctx.beat.empty() && beat::requestFromText(ctx.beat, b)) vocal::styleFromText(beat::genreKey(b.genre), s);
    return vocal::styleKey(s);
}
std::string styleName(const std::string& key) {
    vocal::Style s = vocal::Style::Pop;
    vocal::styleFromText(key, s);
    return vocal::styleName(s);
}

}  // namespace

Strs Reader::onlyVoices(Strs ids) const {
    std::erase_if(ids, [&](const std::string& id) { return !vocal(id); });
    if (ids.empty() && !lead().empty()) ids = {lead()};
    return ids;
}

bool Reader::voice(Clause& c) { return noise(c) || align(c) || parts(c) || chain(c); }

// Respiraciones, silencios, golpes de aire y ruido.
bool Reader::noise(Clause& c) {
    const std::vector<Hit> found = hits(c);
    const bool drop = c.verb({Do::Remove, Do::Clean, Do::Take, Do::Cut, Do::Shorten}) || (i_ > 0 && !ownVerb(c) && !c.join.empty() && cl_[i_ - 1].verb({Do::Remove, Do::Clean, Do::Take}));
    Strs ids;
    if (c.any({"respiraciones", "respiracion", "respiro", "respiros"}) || c.verb({Do::Breathe})) {
        if (!needProject() || !targets(c, ids, Aim::Voice, false)) return true;
        ids = onlyVoices(ids);
        const Amount a = amount(c);
        const double db = a.has && !a.word ? a.v : 10;
        c.any({"saliva"}), c.verb({Do::Down, Do::Soften});
        for (const std::string& id : ids) select(id), step("edit.breaths", drop && !(a.has && !a.word) ? "quitar" : number(-db), drop && !(a.has && !a.word) ? "Quitar las respiraciones de " + name(id) : "Bajar las respiraciones de " + name(id));
        act(Act::Kind::Other, ids);
        return true;
    }
    const bool edge = c.any({"principio", "final", "inicio", "comienzo"});
    const bool gaps = c.any({"silencios", "huecos", "trozos vacios", "partes vacias", "vacios", "entre frases", "entre frase y frase"}) || c.has("silencio");
    if (gaps && drop && !edge && !c.first(Kind::Section)) {
        if (!needProject() || !targets(c, ids, Aim::Voice, false)) return true;
        if (c.has("silencio") && std::all_of(ids.begin(), ids.end(), [&](const std::string& id) { return track(id)->mute; })) return false;   // "quita el silencio de los adlibs": que suenen
        for (const std::string& id : ids) select(id), step("edit.strip_silence", "", "Quitar los silencios de " + name(id));
        act(Act::Kind::Other, ids);
        return true;
    }
    if (c.first(Kind::Fx, "tune") && c.any({"en el tono", "en la tonalidad", "en tono", "al tono", "en su tono", "tono de la cancion", "tonalidad de la cancion", "en otro tono"}) && !c.verb({Do::Remove})) {
        if (!needProject() || !targets(c, ids, Aim::Voice, false)) return true;
        c.done();
        for (const std::string& id : ids = onlyVoices(ids)) select(id), step("track.tune_key", "", "Poner el autotune de " + name(id) + " en el tono de la canción");
        act(Act::Kind::Other, ids);
        return true;
    }
    if (c.any({"las p", "las b", "plosivas", "golpes de aire", "la p", "la b"})) {
        if (!needProject() || !targets(c, ids, Aim::Voice, false)) return true;
        c.done();
        for (const std::string& id : ids = onlyVoices(ids)) select(id), step("tone.shape", "graves -4", "Quitar golpes de aire (p, b) a " + name(id));
        act(Act::Kind::Tone, ids, -4, "graves");
        return true;
    }
    if (c.verb({Do::Clean}) && found.empty() && c.any({"audio", "audios", "grabacion", "toma", "sonido", "grabaciones"})) return needProject() && (step("view.restore", "", "Abrir «Restaurar audio» con el clip elegido"), act(Act::Kind::Other), true), true;
    const bool leak = c.any({"ventilador", "aire acondicionado", "calle", "coches", "perro", "perros", "nevera", "ordenador", "pitido", "pitidos"}), dirt = c.any({"ruido", "ruidos", "zumbido", "hum", "hiss", "siseo", "estatica", "interferencia", "interferencias", "clics", "clic", "click", "chasquidos", "chasquido", "crujido", "crujidos"});
    if ((dirt && !c.any({"metronomo"})) || (leak && (drop || c.verb({Do::Hear}) || c.any({"de fondo", "hay"})))) {
        if (!needProject()) return true;
        c.any({"grabacion", "la grabacion", "de fondo", "mucho", "mucha", "algo de", "algun", "de boca", "boca", "cada rato", "todo el rato"});
        if (c.first(Kind::Fx, "gate")) return false;
        if (!found.empty() || !lead().empty())
            if (!targets(c, ids, Aim::Voice, false)) return true;
        // Un ruido que no para, y los clics, se quitan sin más; un perro o un pitido hay que mirarlos.
        const char* const what = c.any({"clics", "clic", "click", "chasquidos", "chasquido", "crujido", "crujidos"}) ? "clics" : c.any({"zumbido", "hum", "de boca", "boca"}) ? nullptr : dirt || c.any({"ventilador", "aire acondicionado", "nevera", "ordenador"}) ? "ruido" : nullptr;
        if (what && !(ids = onlyVoices(ids)).empty()) {
            for (const std::string& id : ids) select(id), step("track.repair", what, std::string("Quitar ") + (*what == 'c' ? "los clics" : "el ruido de fondo") + " de " + name(id));
            act(Act::Kind::Other, ids);
            return true;
        }
        for (const std::string& id : ids) select(id);
        if (!ids.empty()) step("track.select_clips", "", "Elegir sus clips");
        step("view.restore", "", "Abrir «Restaurar audio» para limpiar " + (ids.empty() ? std::string("el ruido") : name(ids[0])));
        act(Act::Kind::Other, ids);
        return true;
    }
    return false;
}

// "los coros van tarde", "cuadra los dobles con la voz"
bool Reader::align(Clause& c) {
    const bool late = c.any({"descuadrado", "descuadrada", "descuadrados", "descuadradas", "desfasado", "desfasada", "desfasados", "destiempo", "a destiempo", "atrasado", "atrasada", "atrasados", "adelantado", "adelantada", "adelantados", "van tarde", "va tarde", "entra tarde", "entran tarde", "fuera de tiempo", "desacompasado"}) ||
                      (c.has("no") && (c.any({"a tiempo", "cuadran", "cuadra", "encajan", "encaja"})));
    if (!late && !c.verb({Do::Align})) return false;
    if (c.any({"tempo", "bpm", "compas", "volumen", "nivel"}) || c.has("clip")) return false;
    if (!needProject()) return true;
    if (late && next() && next()->verb({Do::Align})) {   // "...van tarde, cuádralos"
        for (const Hit& h : hits(c))
            if (!h.all && !h.missing()) about_ = h.ids;
        return true;
    }
    Strs what;
    std::string guide;
    size_t with = std::min(c.find("con"), c.find("a la"));
    for (const Hit& h : hits(c)) {
        if (h.missing()) return missing(c, h.noun);
        if (h.all) continue;
        if (h.from > with) guide = h.ids[0];
        else what.insert(what.end(), h.ids.begin(), h.ids.end());
    }
    if (what.empty() && guide != "" && with == c.size()) std::swap(what.emplace_back(), guide);
    if (what.empty()) what = about_;
    const bool lone = late && guide.empty() && what.size() == 1 && what[0] == lead();   // "la voz va adelantada": con la música
    if (const bool behind = c.any({"tarde", "atrasado", "atrasada", "atrasados"}), ahead = c.any({"adelantado", "adelantada", "adelantados"}); lone && behind != ahead) {
        select(what[0]);
        step("track.select_clips", "", "Elegir sus clips");
        step("clip.move", behind ? "-30 ms" : "30 ms", std::string(behind ? "Adelantar " : "Retrasar ") + name(what[0]) + " 30 ms");
        act(Act::Kind::Other, what);
        return true;
    }
    if (guide.empty()) guide = lead();
    if (what.empty() || (what.size() == 1 && what[0] == guide)) what = byRole({TrackRole::Doubles, TrackRole::Harmonies, TrackRole::Adlibs});
    std::erase(what, guide);
    if (what.empty() || guide.empty()) return ask("¿Qué pista cuadro, y con cuál?", which(c, {})), true;
    if (!vocal(guide) || lone) {   // cuadrar compara dos voces que dicen lo mismo: con un beat no sirve
        const std::string n = track(lone ? lead() : what[0])->name;
        c.done();
        return ask("¿Qué le pasa a " + inQuotes(n) + "?", {{"Entra tarde", "adelanta " + n + " 30 ms"}, {"Entra pronto", "retrasa " + n + " 30 ms"}, {"Va a otro tempo", "ajusta " + n + " al tempo"}}), true;
    }
    for (const std::string& id : what) select(id), step("edit.align", track(guide)->name, "Cuadrar " + name(id) + " con " + name(guide));
    act(Act::Kind::Other, what);
    return true;
}

// Dobles, coros y otras voces sacadas de la que hay.
bool Reader::parts(Clause& c) {
    const bool makes = c.verb({Do::Make, Do::Add, Do::Want, Do::Take, Do::Double}), other = c.verb({Do::Up, Do::Down, Do::Mute, Do::Remove, Do::Off, Do::Move, Do::Center, Do::Widen, Do::Sing, Do::Hear, Do::Sound}) || c.first(Kind::Fx) || c.first(Kind::Chain) || c.first(Kind::Loud) || c.first(Kind::Quiet) || c.any({"pista", "pistas"});
    const bool dbl = c.verb({Do::Double}) || c.first(Kind::Track, "dobles") != nullptr, third = c.any({"tercera", "terceras"}), fifth = c.has("quinta"), octave = c.has("octava");
    const bool choir = c.first(Kind::Track, "coros") != nullptr, low = c.any({"grave", "abajo", "debajo", "por debajo", "mas grave"});
    const bool another = c.any({"otra voz", "una voz mas", "una voz"}) && (low || octave);
    if (!another && c.any({"mas", "menos"})) return false;   // "más coros": eso es volumen
    const bool heardTwice = dbl && c.any({"voz doble", "voz doblada", "voces dobles"});   // "quiero que se oiga mi voz doble"
    if ((other && !heardTwice) || !(dbl || third || fifth || octave || choir || another)) return false;
    if (!makes && !third && !fifth && !octave && c.t[0].val != "coros") return false;
    const bool harmony = c.any({"armonia", "armonias"});
    if (choir && !harmony && c.verb({Do::Add}) && !c.any({"unos", "de fondo", "coros de fondo", "con mi voz", "a la voz", "a mi voz", "una", "un", "me"}) && c.t[0].clitic.empty()) return false;   // "pon los coros a la derecha"
    if (!needProject()) return true;
    // "dobles" y "coros" son aquí lo que se crea; la voz de la que salen, otra.
    Strs ids;
    for (const Hit& h : hits(c))
        if (!h.all && h.noun != "coros" && h.noun != "dobles" && !h.missing() && vocal(h.ids[0])) ids.insert(ids.end(), h.ids.begin(), h.ids.end());
    const std::string onto = c.any({"al", "a los", "en los", "en el", "a las"}) ? "coros" : "";   // "ponle dobles al coro"
    if (ids.empty() && dbl && !onto.empty() && choir)
        for (const std::string& id : group("coros")) ids.push_back(id);
    if (ids.empty() && !about_.empty() && vocal(about_[0])) ids = about_;
    if (ids.empty() && !lead().empty()) ids = {lead()};
    if (ids.empty()) return ask("No hay ninguna voz de la que sacarlas. Graba o importa una primero.", {{"Crear una pista de voz", "crea una pista de voz"}, {"Importar audio", "importa un audio"}}), true;
    Strs list;
    std::string text;
    const auto add = [&](const char* key, const char* what) { list.push_back(key), text += (text.empty() ? "" : " y ") + std::string(what); };
    if (dbl) add("dobles", "dos dobles, uno a cada lado");
    if (fifth) add("quinta", "una voz a la quinta");
    if (third) {
        if (c.has("terceras")) add("terceras", "dos voces, a la tercera de arriba y a la de abajo");
        else if (low) add("tercera-abajo", "una voz a la tercera de abajo");
        else add("tercera", "una voz a la tercera de arriba");
    }
    if (octave || (another && !third && !fifth)) add("octava-abajo", "una voz una octava más abajo");
    c.any({"encima", "por encima", "arriba"});
    if (list.empty()) {
        if (c.any({"coros", "armonias"}) && !harmony) add("terceras", "coros: una voz por encima y otra por debajo");
        else if (low) add("tercera-abajo", "una segunda voz por debajo");
        else add("tercera", "una segunda voz por encima");
    }
    std::string arg;
    for (const std::string& x : list) arg += (arg.empty() ? "" : " ") + x;
    for (const std::string& id : ids) select(id), step("vocal.parts", arg, "Crear " + text + ", a partir de " + name(id));
    act(Act::Kind::Other, ids);
    return true;
}

// Afinar, la cadena de voz, "arregla la voz", "que suene como la de un rapero".
bool Reader::chain(Clause& c) {
    const std::vector<Hit> found = hits(c);
    bool sings = false, plays = false;
    for (const Hit& h : found) {
        if (h.missing() && !c.first(Kind::Chain)) return false;
        for (const std::string& id : h.ids) (vocal(id) ? sings : plays) = true;
    }
    const bool tune = c.verb({Do::Tune, Do::Detune}) || c.any({"gallos", "gallo", "notas falsas", "nota falsa", "desafinado", "desafinada", "afinacion", "autotune"}) || (c.verb({Do::Sing}) && c.any({"fatal", "mal"}));
    const std::string words = producerNormalize(said(c, 0, c.size()));
    Strs ids;
    if (c.first(Kind::Chain) || c.has("procesa la voz") || (c.verb({Do::Fix}) && c.t[0].w.rfind("proces", 0) == 0 && sings)) {
        if (plays && !sings) return false;
        if (!needProject() || !targets(c, ids, Aim::Voice, false)) return true;
        ids = onlyVoices(ids);
        vocal::Style s;
        const bool styled = vocal::styleFromText(words, s) || !ctx_.beat.empty();
        c.first(Kind::Style), c.first(Kind::Platform), c.any({"estilo", "voz", "de voz", "la misma", "que"});
        const std::string how = styled || tune ? styleFor(words, ctx_) + (tune ? " afinar" : "") : "";
        for (const std::string& id : ids) {
            select(id);
            if (how.empty()) step("fx.vocal_chain", "", "Cadena de voz en " + name(id) + ": graves, eses, compresor y brillo");
            else step("vocal.chain", how, "Escuchar " + name(id) + " y ponerle una cadena a su medida (" + styleName(how) + (tune ? ", con autotune)" : ")"));
        }
        act(Act::Kind::Chain, ids, 0, how.empty() ? "fx.vocal_chain" : "vocal.chain", how);
        return true;
    }
    if (tune && !c.first(Kind::Fx) && !c.any({"tono", "tonalidad"})) {
        if (c.verb({Do::Sing}) && next() && next()->verb({Do::Tune})) return true;   // "canto fatal, afíname"
        if (!needProject()) return true;
        c.verb({Do::Fix});
        if (c.any({"nota a nota", "a mano", "manual"})) {
            if (!targets(c, ids, Aim::Voice, false)) return true;
            select(ids[0]);
            step("track.select_clips", "", "Elegir sus clips");
            step("view.tune", "", "Abrir SURGE TUNE para afinarla nota a nota");
            act(Act::Kind::Other, ids);
            return true;
        }
        if (!targets(c, ids, Aim::Voice, false)) return true;
        addFx(ids, "tune");
        if (c.any({"suave", "natural", "poco", "un poco", "ligeramente"})) step("fx.set", "tune speed 60", "Afinar suave, para que no se note"), closed_ = r_.plan.steps.size();
        return true;
    }
    if (!sings || plays || c.first(Kind::Fx) || (c.first(Kind::AnyFx) && (c.any({"mismos", "iguales", "igual que"}) || c.verb({Do::Duplicate}))) || c.verb({Do::Up, Do::Down}) || c.first(Kind::Section)) return false;
    const bool check = c.verb({Do::Check}) || c.has("que le pasa"), fix = c.verb({Do::Fix, Do::Clean}), bad = c.any({"suena fatal", "suena mal", "suena rara", "suena raro", "suena fea", "suena horrible", "suena de pena", "suena regular"});
    c.first(Kind::AnyFx);
    const bool pro = c.any({"pro", "profesional", "de estudio", "como la de", "como el de", "cantante", "artista", "artistas", "rapero", "estrella", "famoso", "famosa", "famosos", "mas limpia", "mas limpio", "bien limpia", "muy limpia"}) || (c.first(Kind::AnyFx) && !c.verb({Do::Remove, Do::Off, Do::On, Do::Mute}));
    const bool styled = c.first(Kind::Style) && c.verb({Do::Fix, Do::Mix, Do::Add, Do::Make});
    if (check && !fix) {
        c.any({"mal", "algo", "pasa"}), c.verb({Do::Share});
        if (!needProject() || !targets(c, ids, Aim::Voice, false)) return true;
        for (const std::string& id : ids) select(id), step("vocal.analyze", "", "Escuchar " + name(id) + " y decirte cómo está: nivel, ruido, eses y tono");
        act(Act::Kind::Other, ids);
        return true;
    }
    if (!(fix || bad || pro || styled) || (c.first(Kind::Tone) && !fix)) return false;
    if (bad && next() && !next()->t[0].clitic.empty() && next()->verb({Do::Fix, Do::Clean})) next()->done();
    if (!needProject() || !targets(c, ids, Aim::Voice, false)) return true;
    c.any({"voz", "limpia", "suene", "que suene", "que", "la calidad", "calidad", "audio", "sonido", "grabacion"});
    const std::string how = styleFor(words, ctx_);
    for (const std::string& id : ids) select(id), step("vocal.chain", how, "Escuchar " + name(id) + " y ponerle una cadena a su medida (" + styleName(how) + ")");
    act(Act::Kind::Chain, ids, 0, "vocal.chain", how);
    return true;
}

// Voces entrenadas: abrir la ventana que toca. Usar la de otra persona pide su permiso, y eso lo comprueba Voice Lab.
bool Reader::modelVoice(Clause& c) {
    const bool sings = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Track && (x.val == "voz" || x.val == "voces"); });
    if (c.any({"mis voces", "biblioteca de voces", "que voces tengo", "voces entrenadas", "las voces que tengo"})) {
        c.done();
        step("voice.library", "", "Abrir tus voces");
        act(Act::Kind::Other);
        return true;
    }
    if (c.verb({Do::Train}) || (sings && c.verb({Do::Duplicate}) && c.any({"mi voz", "una voz", "clona", "clonar", "clone", "clonarme"}) && c.t[0].w.rfind("clon", 0) == 0) || c.any({"voz entrenada nueva", "crear mi voz", "crea mi voz"})) {
        c.any({"voz", "mi voz", "una voz", "con", "nueva"});
        step("voice.train", "", "Abrir «Entrenar una voz»");
        act(Act::Kind::Other);
        return true;
    }
    if (!sings) return false;
    if (const bool woman = c.any({"de mujer", "de chica", "femenina", "de nina"}), man = c.any({"de hombre", "de chico", "masculina"}); (woman || man) && !ctx_.song && !lead().empty() && c.verb({Do::Want, Do::Add, Do::Make, Do::Convert, Do::Change, Do::Sound})) {
        c.done();
        const std::string v = track(lead())->name;
        return ask("Puedo moverle el tono, que suena algo artificial, o cambiarla por una voz entrenada.", {{woman ? "Subirla 4 semitonos" : "Bajarla 4 semitonos", (woman ? "sube " : "baja ") + v + " 4 semitonos"}, {"Cambiarla por otra voz", "convierte " + v + " con otra voz"}}), true;
    }
    const bool change = c.verb({Do::Convert}) || (c.verb({Do::Change}) && c.any({"la voz", "mi voz", "de voz"}) && (c.has("por") || c.any({"cambia la voz", "cambiame la voz", "cambiar la voz"}))) || c.any({"con otra voz", "con la voz de", "con mi voz entrenada"});
    if (!change || c.any({"coros", "melodia", "letra"})) return false;
    if (!needProject()) return true;
    Strs ids;
    if (!targets(c, ids, Aim::Voice, false)) return true;
    ids = onlyVoices(ids);
    select(ids.empty() ? "" : ids[0]);
    if (!ids.empty()) step("track.select_clips", "", "Elegir sus clips");
    step("view.voice_lab", "", "Abrir Voice Lab para cambiarla por una de tus voces");
    act(Act::Kind::Other, ids);
    return true;
}

}  // namespace surge::lang
