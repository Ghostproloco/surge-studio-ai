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

// Lo que se mete en una grabación sin que nadie lo llame.
const std::initializer_list<const char*> kIntruders = {"perro", "perros", "ladrido", "ladridos", "ladra", "ladran", "ladrando", "claxon", "bocina", "bocinazo", "moto", "motos", "sirena", "sirenas", "avion", "timbre", "tos", "estornudo", "taladro", "martillo", "pajaro", "pajaros", "tele", "television", "vecinos", "lavadora", "ambulancia", "pitando", "bebe llorando"};

}  // namespace

// Quien hace las instrumentales conoce a los artistas y su género: aquí solo se le pregunta quién es.
std::string artistIn(const std::string& words, std::string* genre) {
    const beat::ParsedRequest q = beat::parseRequest("tipo " + words);
    static const std::string said = "Has nombrado a ";
    for (const std::string& w : q.warnings)
        if (w.rfind(said, 0) == 0) {
            if (genre) *genre = beat::genreKey(q.request.genre);
            return w.substr(said.size(), w.find(':') - said.size());
        }
    return {};
}

// "a ratos grito y a ratos ni se me oye", "unas veces grito y otras susurro, iguálamelo": la voz sube y baja sola. La iguala un compresor.
void Reader::uneven() {
    int turns = 0;
    bool loud = false, soft = false;
    std::vector<size_t> mine;
    for (size_t k = 0; k < cl_.size(); ++k) {
        const Clause& c = cl_[k];
        const std::vector<char> seen = c.seen();
        const bool when = c.any({"a ratos", "ratos", "a veces", "unas veces", "otras veces", "otras", "de repente", "de pronto", "por momentos"});
        const bool up = c.any({"grito", "gritando", "fuerte", "alto", "alta", "chillo"}), down = c.any({"susurro", "susurrando", "bajito", "bajita", "flojo", "flojito", "floja", "baja", "ni se me escucha", "ni se me oye", "ni se me entiende", "no se me oye", "no se me escucha", "no se oye", "ni se oye", "ni se escucha"});
        if (when && (up || down)) turns += up && down ? 2 : 1, loud = loud || up, soft = soft || down, mine.push_back(k);
        else if (turns && c.verb({Do::Level, Do::Compress, Do::Fix}) && hits(c).empty()) mine.push_back(k);   // "emparéjalo"
        else c.restore(seen);
    }
    if (turns < 2 || !loud || !soft) return;
    Strs ids;
    for (const size_t k : mine) {
        for (const Hit& h : hits(cl_[k]))
            if (!h.all && !h.missing() && ids.empty()) ids = {h.ids[0]};
        cl_[k].told = true;
    }
    if (ids.empty() && !lead().empty()) ids = {lead()};
    if (ids.empty()) return ask("¿Qué pista sube y baja?", which(cl_[mine[0]], {}));
    addFx(ids, "compressor");
    r_.plan.steps.back().text = "Compresor en " + name(ids[0]) + ": iguala lo que suena fuerte y lo que suena flojo";
}

// Un ladrido, un claxon o lo que suena en los cascos y se cuela en el micro.
bool Reader::intruder(Clause& c) {
    const bool leaks = c.any({"se cuela", "se cuelan", "se colo", "se me cuela", "se me colo", "se mete", "se me mete", "se metio", "se me metio", "se filtra", "se oye", "se escucha", "se me oye"}), wears = c.any({"cascos", "auriculares", "audifonos"});
    const bool take = c.any({"grabacion", "la voz", "mi voz", "la toma", "el micro", "el microfono", "la grabacion"});
    const auto voice = [&]() -> std::string { return vocal(ctx_.selectedTrack) ? ctx_.selectedTrack : lead(); };
    if (leaks && take && (wears || (c.any({"se cuela", "se cuelan", "se colo", "se me cuela", "se mete", "se me mete", "se filtra"}) && (c.first(Kind::Track, "beat") || c.any({"pista", "claqueta", "metronomo"})))) && !voice().empty()) {
        c.done();
        addFx({voice()}, "gate");
        return note("Eso calla lo que se cuela entre frase y frase. Lo que suena a la vez que la voz no se puede quitar: para la próxima, baja el volumen de los cascos."), true;
    }
    double at = 0;
    if (!c.any(kIntruders) || c.verb({Do::Make, Do::Add, Do::Want}) || !moment(c, at)) return false;   // sin un momento, a «Restaurar audio»: lo ve noise()
    if (!needProject()) return true;
    c.done();
    const std::string id = voice(), n = id.empty() ? std::string() : track(id)->name;
    std::vector<Option> o = {{"Oírlo", "ponla desde el " + clock(std::max(0.0, at - 2))}};
    if (!id.empty()) o.insert(o.begin(), {"Callar " + inQuotes(n) + " en " + clock(at), "calla " + n + " del " + clock(at) + " al " + clock(at + 2)});
    return ask("Un ruido así, si suena encima de la voz, no se puede quitar. Si en " + clock(at) + " no canta nadie, puedo callar ese trozo.", o), true;
}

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
    if (c.any({"no me da tiempo", "no me deja", "no llego a"})) return false;   // "va muy rápido, no me da tiempo a respirar"
    if (c.any({"respiraciones", "respiracion", "respiro", "respiros", "agarro aire", "tomo aire", "cojo aire", "jalo aire", "pillo aire", "trago aire", "agarrar aire", "tomar aire", "coger aire"}) || c.verb({Do::Breathe})) {
        if (!needProject() || !targets(c, ids, Aim::Voice, false)) return true;
        ids = onlyVoices(ids);
        const Amount a = amount(c);
        const double db = a.has && !a.word ? a.v : 10;
        c.any({"saliva", "tanto", "mucho", "que se oyen mucho", "no"}), c.verb({Do::Down, Do::Soften});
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
    const bool leak = c.any({"ventilador", "aire acondicionado", "calle", "coches", "perro", "perros", "nevera", "ordenador", "pitido", "pitidos"}), dirt = c.any({"ruido", "ruidos", "zumbido", "hum", "hiss", "siseo", "estatica", "interferencia", "interferencias", "clics", "clic", "click", "chasquidos", "chasquido", "crujido", "crujidos", "soplido", "soplo"});
    if (c.any({"clic", "click"}) && c.verb({Do::Add, Do::On, Do::Want}) && !drop && !c.any({"hay", "suena"})) return false;   // "ponme el clic": la claqueta
    double when = 0;
    if ((dirt && !c.any({"metronomo"})) || ((leak || c.any(kIntruders)) && (drop || c.verb({Do::Hear}) || c.any({"de fondo", "hay", "ladra", "ladran", "se cuela", "se colo", "se cuelan", "se mete", "se metio"})))) {
        if (!needProject()) return true;
        moment(c, when), c.any({"se cuela", "se colo", "se mete", "del vecino", "de la vecina", "vecino"});
        c.any({"grabacion", "la grabacion", "de fondo", "mucho", "mucha", "algo de", "algun", "de boca", "boca", "cada rato", "todo el rato", "todo el tiempo", "el microfono", "microfono", "raro", "rara", "raros", "extrano", "feo", "molesto"});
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
    const bool early = c.any({"antes de tiempo", "antes de hora", "demasiado pronto", "entra pronto", "entran pronto", "se adelanta", "se adelantan"}), apart = c.has("no") && c.any({"al mismo tiempo", "a la vez", "a la par", "van juntos", "van juntas", "van iguales", "coinciden"});
    const bool late = early || apart || c.any({"descuadrado", "descuadrada", "descuadrados", "descuadradas", "desfasado", "desfasada", "desfasados", "destiempo", "a destiempo", "atrasado", "atrasada", "atrasados", "adelantado", "adelantada", "adelantados", "van tarde", "va tarde", "entra tarde", "entran tarde", "fuera de tiempo", "desacompasado"}) ||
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
    const bool me = late && c.any({"voy", "entro", "llego", "canto", "rapeo", "me atraso", "me adelanto"});   // "voy atrasado del beat": es la voz, no el beat
    size_t with = std::min(c.find("con"), c.find("a la"));
    for (const Hit& h : hits(c)) {
        if (h.missing()) return missing(c, h.noun);
        if (h.all || (me && !vocal(h.ids[0]))) continue;
        if (h.from > with) guide = h.ids[0];
        else what.insert(what.end(), h.ids.begin(), h.ids.end());
    }
    if (what.empty() && guide != "" && with == c.size()) std::swap(what.emplace_back(), guide);
    if (what.empty()) what = me && !lead().empty() ? Strs{lead()} : about_;
    const bool lone = late && guide.empty() && what.size() == 1 && what[0] == lead();   // "la voz va adelantada": con la música
    c.verb({Do::Fix});
    if (const bool behind = c.any({"tarde", "atrasado", "atrasada", "atrasados"}), ahead = early || c.any({"adelantado", "adelantada", "adelantados"}); lone && behind != ahead) {
        select(what[0]);
        step("track.select_clips", "", "Elegir sus clips");
        step("clip.move", behind ? "-30 ms" : "30 ms", std::string(behind ? "Adelantar " : "Retrasar ") + name(what[0]) + " 30 ms");
        act(Act::Kind::Other, what);
        return true;
    }
    c.verb({Do::Fix});
    if (guide.empty()) guide = lead();
    if (what.empty() || (what.size() == 1 && what[0] == guide)) what = byRole({TrackRole::Doubles, TrackRole::Harmonies, TrackRole::Adlibs});
    std::erase(what, guide);
    if (what.empty() || guide.empty()) return ask("¿Qué pista cuadro, y con cuál?", which(c, {})), true;
    if (!vocal(guide) || lone) {   // cuadrar compara dos voces que dicen lo mismo: con un beat no sirve
        const std::string n = track(lone ? lead() : what[0])->name;
        c.done();
        while (next() && next()->size() <= 5 && next()->any({"por otro", "por el otro", "por su lado"})) ++i_, cl_[i_].done();
        return ask("¿Qué le pasa a " + inQuotes(n) + "?", {{"Entra tarde", "adelanta " + n + " 30 ms"}, {"Entra pronto", "retrasa " + n + " 30 ms"}, {"Va a otro tempo", "ajusta " + n + " al tempo"}}), true;
    }
    for (const std::string& id : what) select(id), step("edit.align", track(guide)->name, "Cuadrar " + name(id) + " con " + name(guide));
    act(Act::Kind::Other, what);
    return true;
}

// Dobles, coros y otras voces sacadas de la que hay.
bool Reader::parts(Clause& c) {
    if (std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Tone && x.val.find_first_of("+-=") == std::string::npos && x.val != "seca" && x.val != "mojada"; })) return false;   // "voz de ardilla en los dobles"
    if (c.verb({Do::Record}) || foreign(c) || c.any({"volumen", "nivel", "ganancia"}) || (c.has("no") && c.any({"tanto", "tanta", "tantos", "tantas"}))) return false;   // "quiero grabar los coros", "échale volumen a los coros", "no quiero tanto coro"
    // "que canten más voces", "coros a tres voces"
    if ((c.has("mas voces") && (c.verb({Do::Sing}) || c.verb({Do::Make, Do::Add}))) || (c.any({"a dos voces", "a varias voces"}) || std::any_of(c.t.begin(), c.t.end(), [&](const Token& x) { return x.kind == Kind::Number && &x + 1 < c.t.data() + c.size() && (&x + 1)->w == "voces"; }))) {
        if (!needProject()) return true;
        if (lead().empty()) return ask("No hay ninguna voz de la que sacarlas. Graba o importa una primero.", {{"Crear una pista de voz", "crea una pista de voz"}, {"Importar audio", "importa un audio"}}), true;
        for (const Token& x : c.t)
            if (x.kind == Kind::Number) c.see(size_t(&x - c.t.data()), size_t(&x - c.t.data()) + 1);
        c.done();
        select(lead());
        step("vocal.parts", "terceras", "Crear coros: una voz por encima y otra por debajo, a partir de " + name(lead()));
        return act(Act::Kind::Other, {lead()}), true;
    }
    const bool makes = c.verb({Do::Make, Do::Add, Do::Want, Do::Take, Do::Double}), other = c.verb({Do::Up, Do::Down, Do::Mute, Do::Remove, Do::Off, Do::Move, Do::Center, Do::Widen, Do::Sing, Do::Hear, Do::Sound}) || c.first(Kind::Fx) || c.first(Kind::Chain) || c.first(Kind::Loud) || c.first(Kind::Quiet) || c.any({"pista", "pistas"});
    const bool dbl = c.verb({Do::Double}) || c.first(Kind::Track, "dobles") != nullptr, third = c.any({"tercera", "terceras"}) && !c.any({"tercera frase", "tercera linea", "tercera estrofa", "tercera parte", "tercera toma", "tercera vez", "tercera pista", "tercera cancion"}), fifth = c.has("quinta"), octave = c.has("octava");
    const bool choir = c.first(Kind::Track, "coros") != nullptr, low = c.any({"grave", "abajo", "debajo", "por debajo", "mas grave"});
    const bool another = c.any({"otra voz", "una voz mas", "una voz"}) && (low || octave);
    const bool pitched = makes && (another || c.any({"armonia", "armonias"})) && c.any({"mas aguda", "mas alta", "mas grave", "mas baja", "mas agudas", "mas altas", "mas graves", "mas bajas"});   // "una segunda voz más aguda"
    if (!another && !pitched && c.any({"mas", "menos"})) return false;   // "más coros": eso es volumen
    const bool heardTwice = dbl && c.any({"voz doble", "voz doblada", "voces dobles"});   // "quiero que se oiga mi voz doble"
    if ((other && !heardTwice && !pitched) || !(dbl || third || fifth || octave || choir || another)) return false;
    if (!makes && !third && !fifth && !octave && (c.t[0].val != "coros" || !group("coros").empty())) return false;   // "coros bien abiertos": los que ya hay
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
        if (pitched && c.any({"mas grave", "mas baja", "mas graves", "mas bajas"})) add("tercera-abajo", "una segunda voz por debajo");
        else if (pitched) add("tercera", "una segunda voz por encima");
        else if (c.any({"coros", "armonias"}) && !harmony) add("terceras", "coros: una voz por encima y otra por debajo");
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
    const bool tune = c.verb({Do::Tune, Do::Detune}) || c.any({"gallos", "gallo", "notas falsas", "nota falsa", "desafinado", "desafinada", "desafinados", "desafinadas", "afinacion", "autotune"}) || (c.verb({Do::Sing}) && c.any({"fatal", "mal"}));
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
    // "hazme sonar como Bad Bunny": el sonido de su género, no su voz.
    if (const size_t as = std::min({c.find("como"), c.find("tipo"), c.find("estilo")}); as + 1 < c.size() && c.verb({Do::Sound}) && (sings || c.any({"hazme sonar", "quiero sonar", "que yo suene", "hazme que suene", "sonar yo"})) && !plays) {
        std::string genre;
        if (const std::string who = artistIn(said(c, as + 1, c.size()), &genre); !who.empty()) {
            if (!needProject() || !targets(c, ids, Aim::Voice, false)) return true;
            c.done();
            const std::string how = styleFor(genre == "perreo" || genre == "reggaeton" || genre == "trap" || genre == "drill" || genre == "dembow" ? "urbano" : genre == "boombap" ? "rap" : genre, ctx_) + " afinar";
            for (const std::string& id : onlyVoices(ids)) select(id), step("vocal.chain", how, "Escuchar " + name(id) + " y ponerle una cadena a su medida (" + styleName(how) + ", con autotune)");
            say("Te acerco al sonido de " + who + ": efectos y autotune. Su voz no la copio, ni la de nadie.");
            act(Act::Kind::Chain, ids, 0, "vocal.chain", how);
            return true;
        }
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
        c.verb({Do::Help}), c.any({"mucho", "que", "no", "se note"});
        // "..., pero que siga sonando a mí", "..., que no se note": afinar sin que se oiga el autotune
        const bool mine = next() && next()->size() <= 7 && !ownVerb(*next()) && next()->any({"sonando a mi", "suene a mi", "mi voz", "natural", "a robot", "se note", "como yo", "se me note"}) && (next()->any({"sonando a mi", "suene a mi", "natural", "como yo"}) || next()->has("no"));
        if (mine) ++i_, cl_[i_].done();
        if (mine || c.any({"suave", "natural", "poco", "un poco", "ligeramente", "no se note", "sutil"})) return tuneTo(ids, "soft"), true;
        return addFx(ids, "tune"), true;
    }
    if (!sings || plays || c.first(Kind::Fx) || (c.first(Kind::AnyFx) && (c.any({"mismos", "iguales", "igual que"}) || c.verb({Do::Duplicate}))) || c.verb({Do::Up, Do::Down}) || c.first(Kind::Section)) return false;
    const bool check = c.verb({Do::Check}) || c.has("que le pasa"), fix = c.verb({Do::Fix, Do::Clean}), bad = c.any({"suena fatal", "suena mal", "suena rara", "suena raro", "suena fea", "suena horrible", "suena de pena", "suena regular"});
    c.first(Kind::AnyFx);
    const bool pro = c.any({"como en un disco", "como un disco", "como en los discos", "como en la radio", "pro", "profesional", "de estudio", "como la de", "como el de", "cantante", "artista", "artistas", "rapero", "estrella", "famoso", "famosa", "famosos", "mas limpia", "mas limpio", "bien limpia", "muy limpia"}) || (c.first(Kind::AnyFx) && !c.verb({Do::Remove, Do::Off, Do::On, Do::Mute}) && !c.has("sin"));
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
    if (c.has("entrenamiento") && !c.verb({Do::Fix, Do::Remove})) {   // "¿cómo va lo del entrenamiento?"
        c.done();
        step("voice.train", "", "Abrir «Entrenar una voz»: ahí se ve cómo va");
        return act(Act::Kind::Other), true;
    }
    if (c.any({"ia", "inteligencia artificial"}) && c.verb({Do::Sing}) && !ctx_.song) {   // "quiero que cante la IA, pero con mi voz: ¿qué tengo que hacer?"
        bool mine = c.has("mi voz");
        while (next() && (next()->has("mi voz") || next()->any({"que tengo que hacer", "que hago", "como se hace", "como hago"}))) mine = mine || next()->has("mi voz"), ++i_, cl_[i_].done();
        c.done();
        return ask(mine ? "Son dos pasos: entrenar tu voz con unos 10 minutos tuyos cantando o hablando, y pegar la letra. Después la canta el programa con tu voz." : "La canta una voz entrenada, con la letra que tú pongas. Puede ser la tuya.", {{"Entrenar mi voz", "entrena mi voz"}, {"Canción desde mi letra", "abre canción desde la letra"}}), true;
    }
    const bool trains = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Train && x.w.rfind("entrenad", 0) != 0; });   // "mi voz entrenada" ya lo está
    if (!trains && c.verb({Do::Train}) && c.verb({Do::Sing}) && ctx_.song) return false;
    if ((trains && c.verb({Do::Train})) || (sings && c.verb({Do::Train}) && !c.verb({Do::Sing})) || (sings && c.verb({Do::Duplicate}) && c.any({"mi voz", "una voz", "clona", "clonar", "clone", "clonarme"}) && c.t[0].w.rfind("clon", 0) == 0) || c.any({"voz entrenada nueva", "crear mi voz", "crea mi voz"})) {
        c.any({"voz", "mi voz", "una voz", "con", "nueva"});
        step("voice.train", "", "Abrir «Entrenar una voz»");
        act(Act::Kind::Other);
        return true;
    }
    if (!sings || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Tone && (x.val == "ardilla" || x.val == "demonio" || x.val == "robot"); })) return false;   // "voz de ardilla" es un efecto
    if (const bool woman = c.any({"de mujer", "de chica", "femenina", "de nina"}), man = c.any({"de hombre", "de chico", "masculina"}); (woman || man) && !ctx_.song && !lead().empty() && c.verb({Do::Want, Do::Add, Do::Make, Do::Convert, Do::Change, Do::Sound})) {
        c.done();
        const std::string v = track(lead())->name;
        return ask("Puedo moverle el tono, que suena algo artificial, o cambiarla por una voz entrenada.", {{woman ? "Subirla 4 semitonos" : "Bajarla 4 semitonos", (woman ? "sube " : "baja ") + v + " 4 semitonos"}, {"Cambiarla por otra voz", "convierte " + v + " con otra voz"}}), true;
    }
    if (const bool up = c.any({"joven", "juvenil", "aninada", "infantil", "de nino", "adolescente"}), down = c.any({"madura", "de viejo", "de vieja", "de adulto", "mayor", "vieja"}); (up || down) && !ctx_.song && !lead().empty() && c.verb({Do::Want, Do::Add, Do::Make, Do::Convert, Do::Change, Do::Sound})) {   // "haz la voz más joven"
        c.done();
        const std::string v = track(lead())->name;
        return ask("La edad de una voz no la cambio. Puedo moverle el tono, que suena algo artificial.", {{up ? "Subirla 2 semitonos" : "Bajarla 2 semitonos", (up ? "sube " : "baja ") + v + " 2 semitonos"}, {up ? "Más brillo" : "Más cuerpo", (up ? "más brillo en " : "más cuerpo en ") + v}}), true;
    }
    c.has("otra voz");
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
