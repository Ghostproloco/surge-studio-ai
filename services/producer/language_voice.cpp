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
const std::initializer_list<const char*> kIntruders = {"perro", "perros", "ladrido", "ladridos", "ladra", "ladran", "ladrando", "claxon", "bocina", "bocinazo", "moto", "motos", "sirena", "sirenas", "avion", "timbre", "tos", "estornudo", "taladro", "martillo", "pajaro", "pajaros", "tele", "television", "vecinos", "lavadora", "ambulancia", "pitando", "bebe llorando", "madre", "padre", "mama", "papa", "hermano", "hermana", "abuela", "gente hablando", "alguien hablando", "hablando de fondo", "ninos"};

}  // namespace

bool offKey(const Clause& c) {
    return c.any({"se me va el tono", "se me fue el tono", "me voy de tono", "me voy del tono", "me sali de tono", "me sali del tono", "me salgo del tono", "me salgo de tono", "me fui de tono", "me fui del tono", "me salia del tono", "se me va la nota", "se me fue la nota", "se me van las notas", "se me fueron las notas", "se va de tono", "se fue de tono", "pierdo el tono", "perdi el tono", "no doy la nota", "no doy el tono", "no llegue a la nota"});
}
bool offBeat(const Clause& c) {
    return c.any({"fuera de tiempo", "destiempo", "a destiempo", "descuadrado", "descuadrada", "descuadrados", "descuadradas", "desfasado", "desfasada", "desfasados", "desacompasado", "atrasado", "atrasada", "atrasados", "adelantado", "adelantada", "adelantados", "van tarde", "va tarde", "voy tarde", "entro tarde", "entre tarde", "entra tarde", "entran tarde", "entrando tarde", "llega tarde", "arrastrada", "arrastrado", "arrastradas", "arrastrados", "me atraso", "me retraso", "se atrasa", "se retrasa", "me quede atras",
                  "antes de tiempo", "antes de hora", "demasiado pronto", "entra pronto", "entran pronto", "entro pronto", "entrando pronto", "entro antes", "entrando antes", "se adelanta", "se adelantan", "me adelanto", "me adelante"});
}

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
        const Token* const part = c.first(Kind::Section);
        const bool asks_ = c.question || (part && part->val != "partes") || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return (x.order || x.wish || x.infinitive) && (x.verb == Do::Up || x.verb == Do::Down || x.verb == Do::Remove || x.verb == Do::Add || x.verb == Do::Make); });
        const bool when = c.any({"a ratos", "ratos", "a veces", "unas veces", "otras veces", "otras", "de repente", "de pronto", "por momentos"});
        const bool up = c.any({"grito", "gritando", "fuerte", "alto", "alta", "chillo", "grita", "gritan", "chilla", "chillan", "se dispara", "se disparan", "se sube", "revienta"}), down = c.any({"susurro", "susurrando", "bajito", "bajita", "flojo", "flojito", "floja", "baja", "se va", "se pierde", "se pierden", "desaparece", "se apaga", "se hunde", "se queda corta", "ni se me escucha", "ni se me oye", "ni se me entiende", "no se me oye", "no se me escucha", "no se oye", "ni se oye", "ni se escucha"});
        // "el volumen me va a saltos", "hay partes donde no se me oye", "unas palabras se oyen y otras no": con una basta
        const bool jumps = c.any({"a saltos", "saltos", "altibajos", "bajones", "subidas y bajadas", "desigual", "desiguales", "irregular"}) && (c.any({"volumen", "nivel", "me", "voz"}) || c.first(Kind::Track));
        const bool where = c.any({"cuando canto bajito", "cuando canto flojo", "cuando canto suave", "cuando canto flojito", "cuando hablo bajito", "cuando hablo", "cuando susurro", "cuando bajo la voz", "hay partes", "en algunas partes", "en partes", "hay trozos", "hay cachos", "hay ratos", "hay veces", "a ratos", "a veces", "algunas palabras", "unas palabras", "unas partes", "unos trozos", "a trozos", "ciertas palabras", "hay palabras", "algunas frases", "unas frases", "hay frases", "algunas silabas", "por momentos", "en algunos sitios", "en algunos momentos"});
        const bool faint = c.any({"no se oye", "no se oyen", "no se escucha", "no se escuchan", "no se me oye", "no se me escucha", "no se entiende", "no se entienden", "no se me entiende", "ni se oye", "ni se me oye", "ni se escucha", "casi no se oye", "casi no se me oye", "se pierden", "se pierde", "me pierdo"});
        const bool half = where && c.any({"se oyen", "se oye", "se escuchan", "se escucha", "se entienden", "se entiende"}) && k + 1 < cl_.size() && cl_[k + 1].size() <= 3 && cl_[k + 1].any({"otras no", "otros no", "otras ni", "otras menos"});
        if (!asks_ && (jumps || (where && faint) || half)) {
            turns = std::max(turns, 2), loud = soft = true;
            mine.push_back(k);
            if (half) mine.push_back(++k);
        } else if (when && (up || down)) turns += up && down ? 2 : 1, loud = loud || up, soft = soft || down, mine.push_back(k);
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
    if (leaks && take && (wears || (c.any({"se cuela", "se cuelan", "se colo", "se me cuela", "se mete", "se me mete", "se filtra"}) && (c.first(Kind::Track, "beat") || c.any({"pista", "claqueta", "metronomo"}))) || (c.any({"por el micro", "por el microfono", "en el micro", "en el microfono"}) && c.first(Kind::Track, "beat"))) && !voice().empty()) {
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

Strs Reader::recorded(Strs ids) const {
    Strs mine = ids;
    std::erase_if(mine, [&](const std::string& id) {
        const ProducerTrack* const t = track(id);
        return !vocal(id) && (!t || t->instrument || !t->hasClips);
    });
    return mine.empty() ? onlyVoices(ids) : mine;
}

bool Reader::voice(Clause& c) { return noise(c) || align(c) || parts(c) || chain(c); }

// Respiraciones, silencios, golpes de aire y ruido.
bool Reader::noise(Clause& c) {
    const std::vector<Hit> found = hits(c);
    const bool still = c.any({"donde no canto", "donde no cante", "donde no canta", "donde no se canta", "donde no hay voz", "donde no digo nada", "donde no hablo", "donde no hablo nada", "donde me callo", "donde estoy callado", "donde estoy callada", "donde no suena nada", "cuando no canto", "cuando no canta", "cuando no hablo", "cuando no digo nada", "cuando me callo", "cuando estoy callado", "cuando estoy callada", "que no canto", "que no se canta"});
    const bool drop = (still && c.verb({Do::Mute, Do::Off})) || c.verb({Do::Remove, Do::Clean, Do::Take, Do::Cut, Do::Shorten, Do::Fix}) || (i_ > 0 && !ownVerb(c) && !c.join.empty() && cl_[i_ - 1].verb({Do::Remove, Do::Clean, Do::Take}));
    Strs ids;
    if (c.any({"no me da tiempo", "no me deja", "no llego a"})) return false;   // "va muy rápido, no me da tiempo a respirar"
    if (c.any({"respiraciones", "respiracion", "respiro", "respiros", "agarro aire", "tomo aire", "cojo aire", "jalo aire", "pillo aire", "trago aire", "agarrar aire", "tomar aire", "coger aire", "jadeo", "jadeos", "resuello", "bocanadas"}) || c.verb({Do::Breathe})) {
        if (!needProject() || !targets(c, ids, Aim::Voice, false)) return true;
        ids = onlyVoices(ids);
        const Amount a = amount(c);
        const double db = a.has && !a.word ? a.v : 10;
        c.any({"saliva", "tanto", "mucho", "que se oyen mucho", "no", "cuando canto", "cuando rapeo", "canto"}), c.verb({Do::Down, Do::Soften});
        for (const std::string& id : ids) select(id), step("edit.breaths", drop && !(a.has && !a.word) ? "quitar" : number(-db), drop && !(a.has && !a.word) ? "Quitar las respiraciones de " + name(id) : "Bajar las respiraciones de " + name(id));
        act(Act::Kind::Other, ids);
        return true;
    }
    const bool edge = c.any({"principio", "final", "inicio", "comienzo"});
    const bool gaps = still || c.any({"silencios", "huecos", "trozos vacios", "partes vacias", "vacios", "entre frases", "entre frase y frase"}) || c.has("silencio");
    if (gaps && drop && !edge && !c.first(Kind::Section)) {
        if (!needProject() || !targets(c, ids, Aim::Voice, false)) return true;
        if (still) c.any({"cachos", "trozos", "pedazos", "partes", "ratos", "huecos", "cacho", "trozo", "pedazo", "micro", "microfono"});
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
    if (c.any({"el pop del micro", "el pop del microfono", "los pops", "el popeo", "los popeos", "golpes en el micro", "golpes del micro", "los puf", "las p", "las b", "plosivas", "golpes de aire", "la p", "la b"})) {
        if (!needProject() || !targets(c, ids, Aim::Voice, false)) return true;
        c.done();
        for (const std::string& id : ids = onlyVoices(ids)) select(id), step("tone.shape", "graves -4", "Quitar golpes de aire (p, b) a " + name(id));
        act(Act::Kind::Tone, ids, -4, "graves");
        return true;
    }
    if (c.verb({Do::Clean}) && found.empty() && c.any({"audio", "audios", "grabacion", "toma", "sonido", "grabaciones"})) return needProject() && (step("view.restore", "", "Abrir «Restaurar audio» con el clip elegido"), act(Act::Kind::Other), true), true;
    const bool leak = c.any({"ventilador", "aire acondicionado", "aire", "clima", "calle", "coches", "perro", "perros", "nevera", "refrigerador", "motor", "trafico", "viento", "aspas", "ordenador", "pitido", "pitidos", "pito", "pitos", "chiflido", "chiflidos", "silbido"}), dirt = c.any({"ruido", "ruidos", "zumbido", "hum", "hiss", "siseo", "estatica", "interferencia", "interferencias", "clics", "clic", "click", "chasquidos", "chasquido", "crujido", "crujidos", "soplido", "soplo"}) || (c.any({"saliva", "babas", "tragar", "trago", "tragando"}) && (c.verb({Do::Hear}) || drop));
    if (c.any({"clic", "click"}) && c.verb({Do::Add, Do::On, Do::Want}) && !drop && !c.any({"hay", "suena"})) return false;   // "ponme el clic": la claqueta
    double when = 0;
    // "mi hermano la escuchó": no se ha colado en el micro
    if (!dirt && c.any({"madre", "padre", "mama", "papa", "hermano", "hermana", "abuela", "ninos"}) && !c.any({"se oye", "se oyen", "se escucha", "se escuchan", "se me oye", "se cuela", "se cuelan", "se colo", "se mete", "se metio", "de fondo", "detras", "hablando", "gritando", "llorando"}) && !drop) return false;
    if (c.any({"como en la calle", "como en un", "como en una"}) && !dirt) return false;   // "que se escuche como en la calle": lo pide
    // "me quedo sin aire al final", "me tiembla la voz": eso se arregla cantando
    if (!c.question && !ctx_.song && !lead().empty() && ((c.any({"sin aire", "falta el aire", "falta aire", "no me da el aire", "me ahogo"}) && c.has("me")) || (c.any({"tiembla", "me tiembla", "temblorosa"}) && c.first(Kind::Track, "voz") && c.has("me")))) {
        const bool air = c.any({"aire", "ahogo"});
        const std::string n = track(lead())->name;
        c.done(), c.any({"final", "al final"});
        std::vector<Option> o = {{"Grabar otra toma", "otra toma"}};
        o.insert(o.begin(), air ? Option{"Bajar las respiraciones", "baja las respiraciones de " + n} : Option{"Afinarla, sin que se note", "afina " + n + " suave"});
        return ask(air ? "Se arregla cantándolo a trozos: graba solo ese final, con aire, y lo demás se queda. ¿Qué hago?" : "Un temblor de verdad no se puede quitar. Afinarla un poco lo disimula.", o), true;
    }
    if ((dirt && !c.any({"metronomo"})) || ((leak || c.any(kIntruders)) && (drop || c.verb({Do::Hear}) || c.any({"de fondo", "hay", "ladra", "ladran", "se cuela", "se colo", "se cuelan", "se mete", "se metio"})))) {
        if (!needProject()) return true;
        c.any({"no haya", "no hayan", "no se oiga", "no se oigan", "no suene", "no se escuche"});
        moment(c, when), c.any({"se cuela", "se colo", "se mete", "del vecino", "de la vecina", "vecino"});
        c.any({"mi cuarto", "de mi cuarto", "el cuarto", "mi casa", "mi habitacion", "detras", "detras de", "por detras", "cuando canto", "cuando grabo", "canto", "todo", "en toda"}), c.first(Kind::Place);
        c.any({"grabacion", "la grabacion", "de fondo", "mucho", "mucha", "algo de", "algun", "de boca", "boca", "cada rato", "todo el rato", "todo el tiempo", "el microfono", "microfono", "raro", "rara", "raros", "extrano", "feo", "molesto", "llena de", "lleno de", "raton", "teclado", "silla", "puerta"});
        if (c.first(Kind::Fx, "gate")) return false;
        if (!found.empty() || !lead().empty())
            if (!targets(c, ids, Aim::Voice, false)) return true;
        // "la guitarra tiene mucho ruido", y la toca el programa: la grabada es otra
        if (!found.empty() && !ids.empty() && std::all_of(ids.begin(), ids.end(), [&](const std::string& id) { return !vocal(id) && track(id) && track(id)->instrument; }) && !lead().empty()) {
            c.done();
            const std::string who = name(ids[0]), sings = track(lead())->name;
            return ask(who + " la toca el programa: no lleva ruido de grabación. ¿Es otra pista?", {{"Quitar el ruido de " + sings, "quita el ruido de " + sings}, {"Escuchar la canción", "escucha la canción"}}), true;
        }
        // Un ruido que no para, y los clics, se quitan sin más; un perro o un pitido hay que mirarlos.
        const char* const what = c.any({"golpes rotos", "golpes saturados", "picos", "lo que satura", "lo saturado", "lo que esta roto"}) ? "picos" : c.any({"clics", "clic", "click", "chasquidos", "chasquido", "crujido", "crujidos", "saliva", "babas", "tragar", "trago", "tragando"}) ? "clics" : c.any({"zumbido", "hum", "de boca", "boca"}) ? nullptr : dirt || c.any({"ventilador", "aire acondicionado", "aire", "clima", "nevera", "refrigerador", "motor", "viento", "aspas", "ordenador"}) ? "ruido" : nullptr;
        if (what && !(ids = recorded(ids)).empty()) {
            if (std::none_of(ids.begin(), ids.end(), [&](const std::string& id) { return vocal(id); })) say("Escúchala después: en una pista con música se puede llevar algo de brillo.");
            for (const std::string& id : ids) select(id), step("track.repair", what, *what == 'p' ? "Reparar los golpes rotos de " + name(id) : std::string("Quitar ") + (*what == 'c' ? "los clics" : "el ruido de fondo") + " de " + name(id));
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
// 0.25, 0.125: con todos sus decimales, que number() deja en uno.
std::string exactly(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%g", v);
    return b;
}
bool Reader::noteValue(const Clause& c, double& beats, std::string& called) const {
    static const std::map<std::string, std::pair<double, const char*>> notes = {
        {"redonda", {4, "redonda"}}, {"redondas", {4, "redonda"}}, {"blanca", {2, "blanca"}}, {"blancas", {2, "blanca"}}, {"negra", {1, "negra"}}, {"negras", {1, "negra"}}, {"corchea", {0.5, "corchea"}}, {"corcheas", {0.5, "corchea"}},
        {"semicorchea", {0.25, "semicorchea"}}, {"semicorcheas", {0.25, "semicorchea"}}, {"fusa", {0.125, "fusa"}}, {"fusas", {0.125, "fusa"}}, {"semifusa", {0.0625, "semifusa"}}, {"semifusas", {0.0625, "semifusa"}}};
    for (size_t i = 0; i < c.size(); ++i) {
        const auto n = notes.find(c.t[i].w);
        if (n == notes.end()) continue;
        const bool counted = i > 0 && c.t[i - 1].kind == Kind::Number && c.t[i - 1].num >= 1 && c.t[i - 1].num <= 32;
        const double part = i > 0 && (c.t[i - 1].w == "media" || c.t[i - 1].w == "medio") ? 0.5 : i > 1 && c.t[i - 1].w == "de" && c.t[i - 2].w == "cuarto" ? 0.25 : 1;   // "media semicorchea"
        const double many = counted ? c.t[i - 1].num : 1;
        c.see(i, i + 1), c.any({"un", "una", "media", "medio", "un cuarto de", "cuarto de"});
        if (counted) c.see(i - 1, i);
        beats = n->second.first * many * part;
        called = part < 1 ? (part == 0.5 ? "media " : "un cuarto de ") + std::string(n->second.second) : many == 1 ? std::string("una ") + n->second.second : spoken(many) + " " + n->second.second + "s";
        return true;
    }
    // "1/16"
    for (size_t i = 0; i + 1 < c.size(); ++i) {
        const int of = int(c.t[i + 1].num);
        if (c.t[i].kind != Kind::Number || c.t[i].num != 1 || c.t[i + 1].kind != Kind::Number || (of != 2 && of != 4 && of != 8 && of != 16 && of != 32 && of != 64) || said(c.t[i].at, c.t[i + 1].end).find('/') == std::string::npos) continue;
        c.see(i, i + 2);
        beats = 4.0 / of;
        for (const auto& [word, n] : notes)
            if (n.first == beats) called = std::string("una ") + n.second;
        return true;
    }
    return false;
}

bool Reader::align(Clause& c) {
    const bool early = c.any({"antes de tiempo", "antes de hora", "demasiado pronto", "entra pronto", "entran pronto", "entro pronto", "entrando pronto", "entro antes", "entrando antes", "se adelanta", "se adelantan", "me adelanto", "me adelante"}), apart = c.has("no") && c.any({"al mismo tiempo", "a la vez", "a la par", "van juntos", "van juntas", "van iguales", "coinciden"});
    const bool exact = c.any({"entra", "entran", "entro", "va", "van", "llega", "suena"}) && c.any({"segundo tarde", "segundos tarde", "milisegundos tarde", "ms tarde", "segundo antes", "segundos antes", "milisegundos antes", "ms antes", "segundo pronto", "segundo despues", "segundos despues"}) && !c.first(Kind::Section);
    const bool late = early || apart || offBeat(c) || exact || (c.has("no") && c.any({"va con el", "va con la", "va con", "van con", "voy con el", "voy con la"}) && c.size() <= 7 && !c.first(Kind::Fx) && [&] { const std::vector<Hit> f = hits(c); return f.empty() || f[0].all || f[0].missing() || f[0].from > c.find("con") || vocal(f[0].ids[0]); }()) ||
                      (c.has("no") && (c.any({"a tiempo", "cuadran", "cuadra", "encajan", "encaja"})));
    double beats = 0;
    std::string called;
    const bool note = noteValue(c, beats, called), slips = c.any({"tarde", "pronto"}) && c.any({"entra", "entran", "va", "van", "llega", "llegan", "cae", "caen"}) && !c.any({"cascos", "auriculares", "audifonos", "que entre", "mas tarde", "mas pronto"}) && (note || c.size() <= 7);   // "la voz entra una corchea tarde", "la voz llega un poco tarde"
    if (!late && !slips && !c.verb({Do::Align})) return false;
    if (c.any({"tempo", "bpm", "compas", "volumen", "nivel"}) || c.has("clip")) return false;
    if (!needProject()) return true;
    if (late && next() && next()->verb({Do::Align})) {   // "...van tarde, cuádralos"
        for (const Hit& h : hits(c))
            if (!h.all && !h.missing()) about_ = h.ids;
        return true;
    }
    Strs what;
    std::string guide;
    const bool me = late && c.any({"no va con", "no voy con", "voy", "entro", "llego", "canto", "rapeo", "me atraso", "me adelanto", "estoy", "me voy", "me salgo", "me quedo"});   // "voy atrasado del beat": es la voz, no el beat
    size_t with = std::min(c.find("con"), c.find("a la"));
    for (const Hit& h : hits(c)) {
        if (h.missing()) return missing(c, h.noun);
        if (h.all || (me && !vocal(h.ids[0]))) continue;
        if (h.from > with) guide = h.ids[0];
        else what.insert(what.end(), h.ids.begin(), h.ids.end());
    }
    if (what.empty() && guide != "" && with == c.size()) std::swap(what.emplace_back(), guide);
    // "la voz entra medio segundo tarde": justo eso
    for (size_t i = 0; late && i + 1 < c.size(); ++i)
        if (c.t[i].kind == Kind::Number && measureWord(c.t[i + 1].w) && c.any({"tarde", "despues", "atrasada", "atrasado", "pronto", "antes", "adelantada", "adelantado"})) {
            const std::string& u = c.t[i + 1].w;
            const double by = std::fabs(c.t[i].num) * (u.rfind("segundo", 0) == 0 ? 1000 : u == "ms" || u.rfind("milisegundo", 0) == 0 ? 1 : u.rfind("decima", 0) == 0 ? 100 : 0);
            const Strs ids = !what.empty() ? what : !lead().empty() ? Strs{lead()} : Strs();
            if (by < 1 || by > 10000 || ids.empty()) break;
            const bool behind = c.any({"tarde", "despues", "atrasada", "atrasado"});
            c.done(), c.see(i, i + 2);
            for (const std::string& id : ids) {
                select(id);
                step("track.select_clips", "", "Elegir sus clips");
                step("clip.move", number(behind ? -by : by) + " ms", std::string(behind ? "Adelantar " : "Retrasar ") + name(id) + " " + number(by) + " ms");
            }
            return act(Act::Kind::Other, ids), true;
        }
    if (what.empty()) what = me && !lead().empty() ? Strs{lead()} : about_;
    if (what.empty() && guide.empty() && late && !lead().empty() && !c.any({"voces", "los coros", "los dobles", "dobles"}) && c.size() <= 5) what = {lead()};   // "va fuera del beat", sin decir quién: quien canta
    const bool lone = (late || slips || (with == c.size() && !c.any({"voces"}))) && guide.empty() && what.size() == 1 && what[0] == lead();   // "la voz va adelantada": con la música
    c.verb({Do::Fix});
    if (const bool behind = c.any({"tarde", "arrastrada", "arrastrado", "atrasado", "atrasada", "atrasados", "me atraso", "me retraso", "se atrasa", "se retrasa", "me quede atras"}), ahead = early || (slips && c.has("pronto")) || c.any({"adelantado", "adelantada", "adelantados"}); lone && behind != ahead) {
        const auto moves = [](const Clause& x) { return x.size() <= 4 && !x.t[0].clitic.empty() && (x.t[0].w.rfind("adelant", 0) == 0 || x.t[0].w.rfind("atras", 0) == 0 || x.t[0].w.rfind("retras", 0) == 0 || x.verb({Do::Move, Do::Align, Do::Fix})) && !x.first(Kind::Number); };
        if (next() && moves(*next())) ++i_, cl_[i_].done();   // "entra tarde, adelántala un pelín"
        select(what[0]);
        step("track.select_clips", "", "Elegir sus clips");
        step("clip.move", (behind ? "-" : "") + (note ? exactly(beats) + " tiempos" : std::string("30 ms")), std::string(behind ? "Adelantar " : "Retrasar ") + name(what[0]) + " " + (note ? called : "30 ms"));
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
    // "hazme una voz de demonio por debajo de la mía": otra voz, y la suya se queda
    const bool beside = c.any({"de la mia", "de la voz", "de mi voz", "de la principal", "de la original", "a la mia"}) && c.any({"debajo", "por debajo", "detras", "por detras", "encima", "por encima", "abajo", "arriba", "junto", "al lado", "de fondo", "al fondo"});
    if (const Token* const x = c.first(Kind::Tone); beside && c.any({"una voz", "otra voz", "voz grave", "voz aguda", "una capa"}) && c.verb({Do::Make, Do::Add, Do::Want}) && !lead().empty() && (!x || x->val == "demonio" || x->val == "ardilla" || x->val.rfind("graves", 0) == 0 || x->val.rfind("agudos", 0) == 0 || x->val.rfind("cuerpo", 0) == 0)) {
        const bool high = (x && (x->val == "ardilla" || x->val.rfind("agudos", 0) == 0)) || (!x && c.any({"encima", "por encima", "arriba"}));
        if (!needProject()) return true;
        c.done();
        select(lead());
        step("vocal.parts", high ? "quinta" : "octava-abajo", high ? "Crear una voz a la quinta, por encima de " + name(lead()) : "Crear una voz una octava más abajo que " + name(lead()));
        return act(Act::Kind::Voices, {lead()}, 0, "coros"), true;
    }
    if (std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Tone && x.val.find_first_of("+-=") == std::string::npos && x.val != "seca" && x.val != "mojada"; })) return false;   // "voz de ardilla en los dobles"
    if (c.verb({Do::Record}) || foreign(c) || c.any({"volumen", "nivel", "ganancia"}) || (c.any({"a los lados", "a los dos lados", "por los lados", "derecha", "izquierda", "al centro"}) && !group("coros").empty() && c.first(Kind::Track, "coros")) || (c.has("no") && c.any({"tanto", "tanta", "tantos", "tantas"}))) return false;   // "quiero grabar los coros", "échale volumen a los coros", "no quiero tanto coro"
    // "que canten más voces", "coros a tres voces"
    if ((c.has("mas voces") && (c.verb({Do::Sing}) || c.verb({Do::Make, Do::Add}))) || (c.any({"a dos voces", "a varias voces"}) || std::any_of(c.t.begin(), c.t.end(), [&](const Token& x) { return x.kind == Kind::Number && &x + 1 < c.t.data() + c.size() && (&x + 1)->w == "voces"; }))) {
        if (!needProject()) return true;
        if (lead().empty()) return ask("No hay ninguna voz de la que sacarlas. Graba o importa una primero.", {{"Crear una pista de voz", "crea una pista de voz"}, {"Importar audio", "importa un audio"}}), true;
        for (const Token& x : c.t)
            if (x.kind == Kind::Number) c.see(size_t(&x - c.t.data()), size_t(&x - c.t.data()) + 1);
        c.done();
        select(lead());
        c.any({"detras", "por detras", "de fondo", "atras"});
        while (next() && next()->size() <= 4 && next()->any({"otra abajo", "otra arriba", "una abajo", "una arriba", "otra por debajo", "otra por encima", "una por debajo", "una por encima"})) ++i_, cl_[i_].done();   // "una arriba y otra abajo"
        step("vocal.parts", "terceras", "Crear coros: una voz por encima y otra por debajo, a partir de " + name(lead()));
        return act(Act::Kind::Voices, {lead()}, 0, "coros"), true;
    }
    if (c.any({"velocidad", "tempo", "bpm", "lo mismo que", "los mismos efectos que", "el mismo sonido que", "el mismo efecto que"})) return false;   // "dobla la velocidad", "ponle a mi voz lo mismo que a los coros"
    const bool makes = c.verb({Do::Make, Do::Add, Do::Want, Do::Take, Do::Double}) && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Want || ((x.verb == Do::Make || x.verb == Do::Add || x.verb == Do::Take || x.verb == Do::Double) && (x.order || x.wish || x.infinitive || !(x.w == "hacen" || x.w == "hace" || x.w == "ponen" || x.w == "dan"))); }), other = c.verb({Do::Up, Do::Down, Do::Mute, Do::Remove, Do::Off, Do::Move, Do::Center, Do::Widen, Do::Sing, Do::Hear, Do::Sound}) || c.first(Kind::Fx) || c.first(Kind::Chain) || c.first(Kind::Loud) || c.first(Kind::Quiet) || c.any({"pista", "pistas"});
    const bool dbl = c.verb({Do::Double}) || c.first(Kind::Track, "dobles") != nullptr, third = c.any({"tercera", "terceras"}) && !c.any({"tercera frase", "tercera linea", "tercera estrofa", "tercera parte", "tercera toma", "tercera vez", "tercera pista", "tercera cancion"}), fifth = c.has("quinta"), octave = c.has("octava");
    const bool choir = c.first(Kind::Track, "coros") != nullptr, low = c.any({"grave", "abajo", "debajo", "por debajo", "mas grave"});
    const bool another = c.any({"otra voz", "una voz mas", "una voz"}) && (low || octave);
    const bool pitched = makes && (another || c.any({"armonia", "armonias"})) && (beside || c.any({"mas aguda", "mas alta", "mas grave", "mas baja", "mas agudas", "mas altas", "mas graves", "mas bajas", "mas abajo", "mas arriba", "por debajo", "por encima"}));   // "una segunda voz más aguda", "...por debajo de la mía"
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
        if (!h.all && h.noun == "voces" && !lead().empty()) ids.push_back(lead());   // "dóblame los vocales": su voz, y no los dobles de los dobles
        else if (!h.all && h.noun != "coros" && h.noun != "dobles" && !h.missing() && vocal(h.ids[0])) ids.insert(ids.end(), h.ids.begin(), h.ids.end());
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
        if (pitched && (low || c.any({"mas grave", "mas baja", "mas graves", "mas bajas", "detras", "por detras", "de fondo"}))) add("tercera-abajo", "una segunda voz por debajo");
        else if (pitched) add("tercera", "una segunda voz por encima");
        else if (c.any({"coros", "armonias"}) && !harmony) add("terceras", "coros: una voz por encima y otra por debajo");
        else if (low) add("tercera-abajo", "una segunda voz por debajo");
        else add("tercera", "una segunda voz por encima");
    }
    std::string arg;
    for (const std::string& x : list) arg += (arg.empty() ? "" : " ") + x;
    c.any({"misma", "propia", "mi misma voz", "detras", "por detras", "de fondo"});
    for (const std::string& id : ids) select(id), step("vocal.parts", arg, "Crear " + text + ", a partir de " + name(id));
    act(Act::Kind::Voices, ids, 0, dbl && list.size() == 1 ? "dobles" : "coros");
    return true;
}

// Afinar, la cadena de voz, "arregla la voz", "que suene como la de un rapero".
bool Reader::chain(Clause& c) {
    const std::vector<Hit> found = hits(c);
    // "la voz y el beat van en distinto tono", "la voz no pega con el tono del beat"
    if (!c.question && std::any_of(found.begin(), found.end(), [&](const Hit& h) { return !h.all && !h.missing() && vocal(h.ids[0]); }) && std::any_of(found.begin(), found.end(), [&](const Hit& h) { return h.all || (!h.missing() && !vocal(h.ids[0])); }) && !c.verb({Do::Up, Do::Down, Do::Add}) &&
        (c.any({"otro tono", "distinto tono", "tono distinto", "diferente tono", "tono diferente", "tonos distintos", "tonos diferentes", "distintos tonos", "otra tonalidad", "distinta tonalidad", "otra nota"}) || (c.has("no") && c.any({"mismo tono", "misma tonalidad", "con el tono", "en el tono", "misma nota", "en tono"})))) {
        if (!needProject()) return true;
        std::string id;
        for (const Hit& h : found)
            if (!h.all && !h.missing() && vocal(h.ids[0]) && id.empty()) id = h.ids[0];
        const std::string n = track(id)->name;
        c.done();
        return ask("Primero hay que saber en qué tono va la música. La escucho y te lo digo, o afino la voz al tono que tiene puesto la canción" + (ctx_.key.empty() ? std::string() : ", " + keyText(ctx_.key)) + ".", {{"Escuchar en qué tono está", "en qué tono está"}, {"Afinar " + inQuotes(n), "afina " + n}}), true;
    }
    bool sings = false, plays = false;
    for (const Hit& h : found) {
        if (h.missing() && !c.first(Kind::Chain)) return false;
        for (const std::string& id : h.ids) (vocal(id) ? sings : plays) = true;
    }
    const bool tune = c.any({"que este afinada", "que este afinado", "que quede afinada", "que quede afinado", "que suene afinada", "que suene afinado", "que salga afinada"}) || c.verb({Do::Tune, Do::Detune}) || c.any({"gallos", "gallo", "notas falsas", "nota falsa", "desafinado", "desafinada", "desafinados", "desafinadas", "afinacion", "autotune"}) || (c.verb({Do::Sing}) && c.any({"fatal", "mal"}));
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
    // "ponle el efecto de Bad Bunny", "ponle lo que usan los traperos en la voz"
    if (!plays && !c.question && c.verb({Do::Add, Do::Want, Do::Make})) {
        const size_t of = std::min({c.find("efecto de"), c.find("efectos de"), c.find("que usa"), c.find("que lleva"), c.find("que tiene"), c.find("que le pone"), c.find("voz de")});
        std::string genre;
        const std::string who = of + 2 < c.size() ? artistIn(said(c, of + 2, c.size()), &genre) : std::string();
        const bool folk = c.any({"traperos", "trapero", "raperos", "rapero", "reggaetonero", "reggaetoneros", "cantantes", "artistas", "famosos", "profesionales"}) && c.any({"lo que usan", "lo que llevan", "lo que se ponen", "lo que ponen", "lo que le ponen", "lo que tienen", "los efectos de los", "el efecto de los", "como los"});
        if (!who.empty() || folk) {
            if (!needProject() || !targets(c, ids, Aim::Voice, false)) return true;
            const bool rap = c.any({"raperos", "rapero"}) || genre == "boombap";
            c.done();
            const std::string how = (folk || genre == "perreo" || genre == "reggaeton" || genre == "trap" || genre == "drill" || genre == "dembow" ? std::string(rap ? "rap" : "urbano") : styleFor(genre, ctx_)) + " afinar";
            for (const std::string& id : ids = onlyVoices(ids)) select(id), step("vocal.chain", how, "Escuchar " + name(id) + " y ponerle una cadena a su medida (" + styleName(how) + ", con autotune)");
            if (!who.empty()) say("Te acerco al sonido de " + who + ": efectos y autotune. Su voz no la copio, ni la de nadie.");
            return act(Act::Kind::Chain, ids, 0, "vocal.chain", how), true;
        }
    }
    const bool slips = !c.question && (sings || !plays) && offKey(c);
    if ((tune && !c.first(Kind::Fx) && !c.any({"tono", "tonalidad"})) || slips) {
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
        if (!c.question && c.verb({Do::Tune}) && c.any({"ultima frase", "una frase", "esa frase", "esta frase", "la frase", "ultima palabra", "una palabra", "esa palabra", "unas palabras", "ultima nota", "una nota", "esa nota", "ese trozo", "ese cacho"})) {
            const std::string n = track(ids[0])->name;
            c.done();
            return ask("El autotune va en la pista entera. Solo una frase se afina a mano, nota a nota.", {{"Afinarla nota a nota", "afina " + n + " nota a nota"}, {"Afinar toda " + inQuotes(n), "afina " + n}}), true;
        }
        c.verb({Do::Help}), c.any({"mucho", "que", "no", "se note"});
        // "..., pero que siga sonando a mí", "..., que no se note": afinar sin que se oiga el autotune
        const bool mine = next() && next()->size() <= 7 && !ownVerb(*next()) && next()->any({"sonando a mi", "suene a mi", "mi voz", "natural", "a robot", "se note", "como yo", "se me note"}) && (next()->any({"sonando a mi", "suene a mi", "natural", "como yo"}) || next()->has("no"));
        if (mine) ++i_, cl_[i_].done();
        if (mine || c.any({"suave", "natural", "poco", "un poco", "ligeramente", "no se note", "sutil"})) return tuneTo(ids, "soft"), true;
        return addFx(ids, "tune"), true;
    }
    if (!sings || plays || c.first(Kind::Fx) || (c.first(Kind::AnyFx) && (c.any({"mismos", "iguales", "igual que"}) || c.verb({Do::Duplicate}))) || c.verb({Do::Up, Do::Down}) || c.first(Kind::Section)) return false;
    const bool check = c.verb({Do::Check}) || c.has("que le pasa"), fix = c.verb({Do::Fix, Do::Clean}), bad = c.any({"suena fatal", "suena mal", "suena rara", "suena raro", "suena fea", "suena horrible", "suena de pena", "suena regular", "suena a movil", "suena a telefono", "suena a casa", "suena a grabada con el movil", "suena a karaoke", "suena a casera"}) || (!c.question && c.verb({Do::Hear, Do::Sound}) && !c.has("no") && c.any({"horrible", "fatal", "feo", "fea", "rara", "raro", "espantosa", "terrible", "asquerosa", "mal"}) && c.size() <= 8) || (!c.question && !c.any({"mas", "menos"}) && c.first(Kind::Poor) && !c.any({"vacio", "vacia"}) && (c.verb({Do::Sound, Do::Hear}) || c.any({"esta", "quedo", "queda", "salio", "es", "muy", "parece"})));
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
    c.any({"solo", "voz", "limpia", "suene", "que suene", "que", "la calidad", "calidad", "audio", "sonido", "grabacion"});
    const std::string how = styleFor(words, ctx_);
    for (const std::string& id : ids) select(id), step("vocal.chain", how, "Escuchar " + name(id) + " y ponerle una cadena a su medida (" + styleName(how) + ")");
    act(Act::Kind::Chain, ids, 0, "vocal.chain", how);
    return true;
}

// Entrenar una voz con audios que ya son la voz sola: "entrena mi voz, son acapellas", "mis audios ya están sin instrumental". Se abre con su casilla
// marcada, y si solo pregunta, se le dice dónde está.
bool Reader::trainAlone(const std::string& urls, const std::string& rest) {
    if (ctx_.web && !urls.empty()) return false;   // el navegador no deja bajarlos: se dice donde los demás enlaces
    std::string r = " " + producerNormalize(rest) + " ";
    for (char& ch : r)
        if (!std::isalnum(static_cast<unsigned char>(ch))) ch = ' ';
    for (size_t at; (at = r.find("  ")) != std::string::npos;) r.erase(at, 1);
    const auto has = [&](std::initializer_list<const char*> l) { return std::any_of(l.begin(), l.end(), [&](const char* x) { return r.find(x) != std::string::npos; }); };
    const size_t word = r.find(" entren");
    const bool trains = (word != std::string::npos && r.compare(word, 9, " entrenad") != 0) || has({" clona", " aprenda mi voz ", " aprenda de mi voz "});
    const bool follows = talk_.topic_ == "entrenar" && std::count(r.begin(), r.end(), ' ') <= 13;   // justo después de hablar de ello, y en corto
    if (has({" cant", " exporta", " separa", " sacame ", " ponme ", " hazme "}) && !trains) return false;   // "que la cante a capela": es la canción
    const bool alone = has({" acapel", " acappel", " accapel", " a capel", " a cappel", " sin instrumental", " sin la instrumental", " sin el instrumental", " sin base ",
                            " sin la base ", " sin beat ", " sin el beat ", " sin musica ", " sin la musica ", " sin nada de musica ", " solo voz ", " solo la voz ",
                            " solo mi voz ", " solo su voz ", " solo voces ", " solo las voces ", " solo es voz ", " solo es la voz ", " solo son voz ",
                            " solo son voces ", " voz sola ", " voces solas ", " solo vocales ", " solo las vocales ", " solo vocal ", " voz aislada ",
                            " vocales aisladas "}) && !has({" solo la voz de la ", " solo la voz del "});
    const bool about = has({" audios ", " grabaciones ", " archivos ", " acapellas ", " acapelas "}) && has({" ya ", " son ", " estan ", " vienen "});
    const bool asks_ = text_.find('?') != std::string::npos ||
                       has({" puedo ", " se puede ", " tengo que ", " hace falta ", " y si ", " que pasa si ", " sirve ", " sirven ", " vale con ", " valen "});
    static const std::string box = "«Mis audios ya son la voz sola, sin instrumental»";
    const std::vector<Option> open = {{"Abrirlo con la casilla marcada", "entrena mi voz con la voz sola"}};
    if (!alone) {   // "¿tengo que quitarle la música a las canciones para entrenar mi voz?"
        const bool clean = has({" quitar", " quito ", " separar", " limpiar"}) && has({" music", " instrumental", " base ", " beat ", " canciones "});
        if (!(trains || follows) || !asks_ || !urls.empty() || !clean) return false;
        say("No hace falta: valen canciones normales y la música se quita sola. Si ya tienes la voz sola, marca " + box +
            ", en «Sus audios»: tarda menos y la voz queda tal cual.");
        r_.ask = Question{"", {{"Entrenar mi voz", "entrena mi voz"}}};
        return topic_ = "entrenar", true;
    }
    if (!trains && !follows && !about) return false;
    if (follows && !trains && !about) {   // "súbeme solo la voz", después de hablar de entrenar: es otra cosa
        const std::vector<Token> t = readWords(rest, ctx_);
        const auto does = [](const Token& x) { return x.order && x.verb != Do::None && x.verb != Do::Other && x.verb != Do::Leave && x.verb != Do::Train && x.verb != Do::Sing; };
        if (std::any_of(t.begin(), t.end(), does)) return false;
    }
    topic_ = "entrenar";
    if (has({" no son ", " no es ", " no estan ", " no esta ", " no tengo ", " no las tengo ", " no los tengo ", " todavia ", " aun "})) {
        say("Valen igual: no marques " + box + " y la música se quita sola.");
        if (trains || !urls.empty()) step("voice.train", urls, "Abrir «Entrenar una voz»"), act(Act::Kind::Other);
        return true;
    }
    if (asks_ && urls.empty()) {
        say("Sí, y es lo mejor. En «Entrenar una voz», en «Sus audios», marca " + box + ": no se separa nada, tarda menos y la voz queda tal cual.");
        r_.ask = Question{"", open};
        return true;
    }
    if (!trains && !follows && urls.empty()) return ask("¿Es para entrenar una voz? Ahí hay una casilla para eso: " + box + ".", open), true;
    step("voice.alone", urls, "Abrir «Entrenar una voz» con " + std::string(urls.empty() ? "" : "tus enlaces y ") + box + " marcado");
    act(Act::Kind::Other);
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
        topic_ = "entrenar";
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
        topic_ = "entrenar";
        act(Act::Kind::Other);
        return true;
    }
    if (!sings || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Tone && (x.val == "ardilla" || x.val == "demonio" || x.val == "robot"); })) return false;   // "voz de ardilla" es un efecto
    const bool grumble = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Sound && !x.wish; }) && !c.verb({Do::Want, Do::Add, Do::Make, Do::Convert, Do::Change});
    if (const bool woman = !grumble && c.any({"de mujer", "de chica", "femenina", "de nina", "a mujer", "como una mujer", "como mujer", "una mujer"}), man = c.any({"de hombre", "de chico", "masculina", "a hombre", "como un hombre", "como hombre", "un hombre"}); (woman || man) && !ctx_.song && !lead().empty() && c.verb({Do::Want, Do::Add, Do::Make, Do::Convert, Do::Change, Do::Sound})) {
        c.done();
        const std::string v = track(lead())->name;
        return ask("Puedo moverle el tono, que suena algo artificial, o cambiarla por una voz entrenada.", {{woman ? "Subirla 4 semitonos" : "Bajarla 4 semitonos", (woman ? "sube " : "baja ") + v + " 4 semitonos"}, {"Cambiarla por otra voz", "convierte " + v + " con otra voz"}}), true;
    }
    if (const bool kid = c.any({"joven", "juvenil", "aninada", "infantil", "de nino", "adolescente"}), old = c.any({"madura", "de viejo", "de vieja", "de adulto", "mayor", "vieja"}), up = grumble ? old : kid, down = grumble ? kid : old; (up || down) && !c.any({"radio", "efecto", "telefono", "disco", "cinta", "vinilo"}) && !ctx_.song && !lead().empty() && c.verb({Do::Want, Do::Add, Do::Make, Do::Convert, Do::Change, Do::Sound})) {   // "haz la voz más joven"
        c.done();
        const std::string v = track(lead())->name;
        return ask("La edad de una voz no la cambio. Puedo moverle el tono, que suena algo artificial.", {{up ? "Subirla 2 semitonos" : "Bajarla 2 semitonos", (up ? "sube " : "baja ") + v + " 2 semitonos"}, {up ? "Más brillo" : "Más cuerpo", (up ? "más brillo en " : "más cuerpo en ") + v}}), true;
    }
    // "ponme otra voz", "cámbiale la voz", sin decir por cuál
    if (!ctx_.song && !lead().empty() && !c.question && c.size() <= 4 && !c.first(Kind::Fx) && ((c.any({"otra voz"}) && c.verb({Do::Add, Do::Want, Do::Change, Do::Make})) || (c.any({"la voz", "mi voz"}) && c.t[0].verb == Do::Change && c.t[0].clitic.ends_with("le"))) && !c.verb({Do::Record})) {
        const std::string n = track(lead())->name;
        c.done();
        return ask("¿Otra voz? Puedo cambiarla por una voz entrenada, o preparar una pista para que la grabe otra persona.", {{"Cambiarla por una voz entrenada", "convierte " + n + " con otra voz"}, {"Grabar otra voz", "crea una pista de voz para grabar"}, {"Moverle el tono", "cambia el tono de " + n}}), true;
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
