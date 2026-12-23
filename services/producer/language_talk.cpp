// El hilo de la conversación: lo que se dice detrás de una petición sin pedir otra cosa (por qué, para qué, un remate), las frases cortas que siguen a lo
// último que se hizo, y las dudas y preguntas que se contestan con palabras.
#include <algorithm>
#include <cmath>

#include "services/beat/beat.h"
#include "services/producer/language_internal.h"

namespace surge::lang {
namespace {

const std::set<std::string> kThings = {"eso", "esto", "ese", "este", "esa", "esta", "tema", "temazo", "beat", "cancion", "rola", "base"};

bool only(const Clause& c, const std::set<std::string>& also) {
    return std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) { return also.count(x.w) || x.kind == Kind::Filler || x.kind == Kind::Degree; });
}

}  // namespace

// "el piano está re fuerte, me tapa todo", "una parada antes del estribillo, que se quede en silencio", "..., que se sienta el cambio": ya se ha atendido.
bool Reader::reason(Clause& c) {
    if (i_ == 0 || acts_.empty() || r_.plan.steps.empty() || c.question || c.size() > 9) return false;
    const Act& a = acts_.back();
    const std::string last = r_.plan.steps.back().command;
    const std::vector<Hit> f = hits(c);
    const auto told = [&] { return c.done(), c.see(0, c.size()), true; };
    const bool nobody = std::all_of(f.begin(), f.end(), [](const Hit& h) { return h.all; });
    if (nobody && complained_ && a.kind == Act::Kind::Volume && a.value < 0 && (!ownVerb(c) || c.any({"no deja", "no dejan", "no me deja", "no me dejan"})) && (c.verb({Do::Mask, Do::Clash, Do::Annoy}) || (c.has("no") && c.verb({Do::Hear})))) return told();
    if (nobody && (c.t[0].w == "que" || c.t[0].w == "para") && c.any({"el cambio", "la diferencia", "el contraste", "el golpe", "el subidon", "el bajon", "la subida"})) return told();
    if (nobody && last.rfind("section.drop", 0) == 0 && c.any({"en silencio", "callado", "callada", "mudo", "muda", "sin nada", "sin sonido", "en nada"})) return told();
    if (last == "section.delete" && c.any({"arranque", "empiece", "entre", "comience", "arranca", "empieza"}) && !c.first(Kind::Number)) return told();   // "quita la intro y que arranque cantando"
    if (last != "section.solo") return false;
    // "en el puente solo la voz y el piano, que lo demás se calle y luego vuelva todo"
    const bool rest = c.any({"lo demas", "los demas", "las demas", "el resto", "todo lo demas"});
    if (rest && (c.verb({Do::Mute, Do::Stop, Do::Off, Do::Remove}) || c.any({"calle", "callen", "callado", "calladas", "callados", "fuera"}))) return told();
    if (c.any({"vuelva", "vuelve", "vuelvan", "vuelven", "regresa", "regrese", "entre", "entra"}) && (rest || c.any({"todo", "todos"}))) return told();
    if (f.empty() || nobody || ownVerb(c) || level(c) || c.size() > 4 || std::any_of(f.begin(), f.end(), [](const Hit& h) { return h.missing() || h.all; })) return false;
    ProducerStep& s = r_.plan.steps.back();
    const size_t at = s.arg.find(' ');
    if (at == std::string::npos) return false;
    c.done();
    for (const Hit& h : f)
        for (const std::string& id : h.ids)
            if (("|" + s.arg.substr(0, s.arg.find(' ')) + "|").find("|" + id + "|") == std::string::npos) s.arg.insert(s.arg.find(' '), "|" + id), s.text += " y " + name(id);
    return true;
}

// "y si la subo dos semitonos, ¿me va a sonar rara?", "¿se nota si la bajo un tono?": se contesta, y se ofrece probarlo.
bool Reader::worry(Clause& c) {
    // "¿y si la lío?", "me da miedo que se borre lo que he grabado", "¿se puede deshacer?"
    const std::string plain = " " + producerNormalize(text_) + " ";
    const auto says = [&](std::initializer_list<const char*> v) { return std::any_of(v.begin(), v.end(), [&](const char* x) { return plain.find(x) != std::string::npos; }); };
    const bool asking = c.question || asks(c) || text_.find('?') != std::string::npos;
    const bool slip = says({" si la lio ", " si la cago ", " si la jodo ", " si la pifio ", " si la riego ", " si la fastidio ", " si me equivoco ", " si sale mal ", " si meto la pata ", " si no me gusta como queda "}) && !says({" deshaz", " vuelve "});
    const bool loss = says({" se borra", " se pierd", " perder", " pierdo ", " pierda ", " borre ", " borren ", " desaparezca "}) && !says({" por que ", " como "}) &&
                      says({" grab", " hecho ", " hice ", " llevo ", " todo ", " perderlo ", " perderla ", " trabajo ", " proyecto ", " cancion ", " toma ", " tomas ", " cambios "});
    const bool undoes = asking && says({" se puede deshacer", " se puede volver atras", " puedo deshacer", " puedo volver atras", " se deshace ", " vuelta atras"}) && !says({" como "});
    if (cl_.size() <= 2 && (slip || undoes || (loss && (asking || says({" miedo ", " preocupa ", " no quiero ", " no quisiera ", " asusta "}))))) {
        for (Clause& x : cl_) x.done(), x.see(0, x.size());
        i_ = cl_.size() - 1;
        return ask("Todo lo que haga se deshace: di «deshaz», o pulsa deshacer las veces que quieras. Lo que has grabado no se borra aunque lo quites de la canción, y hay una copia automática cada poco.", {{"Guardarla ahora", "guarda la canción"}}), true;
    }
    if ((!c.question && !asks(c) && text_.find('?') == std::string::npos) || !c.any({"si la", "si lo", "si le", "si subo", "si bajo", "si me la"})) return false;
    const bool lower = c.any({"bajo", "bajas", "baja", "bajamos"});
    if (!lower && !c.verb({Do::Up})) return false;
    const Token* const n = c.first(Kind::Number);
    const bool tones = c.any({"tono", "tonos"}), half = c.any({"semitono", "semitonos", "medio tono"});
    if (!tones && !half) return false;
    const double much = std::fabs(n ? n->num : 1) * (tones && !half ? 2 : 1);
    if (much < 1 || much > 12) return false;
    const bool up = !lower, song = c.first(Kind::All) || (hits(c).empty() && lead().empty());
    const std::string by = much == 1 ? "un semitono" : spoken(much) + " semitonos", who = song || lead().empty() ? "la canción" : track(lead())->name;
    c.done(), c.see(0, c.size());
    std::string t = much <= 2 ? (much == 2 && n && half ? "Dos semitonos" : tones && !half ? "Un tono" : "Un semitono") + std::string(" casi no se nota en una voz.") :
                    much <= 4 ? "Con " + by + " ya se nota: la voz suena " + (up ? "más fina." : "más gruesa.") : "Con " + by + " suena raro: " + (up ? "a ardilla." : "a gigante.");
    t += " Pruébalo: si no te gusta, «deshaz» y se queda como estaba.";
    return ask(t, {{(up ? "Subirla " : "Bajarla ") + by, (up ? "sube " : "baja ") + who + " " + by}, {"Dejarla así", "déjalo así"}}), true;
}

// Lo que sigue a lo último que se hizo, sin nombrarlo: "me pasé, súbela un pelín", "ahora está muy dura", "no ese no, otro", "pero más alegre".
bool Reader::thread(Clause& c) {
    const std::vector<Act>& L = lately();
    if (L.empty() || !acts_.empty() || !r_.plan.steps.empty() || c.question) return false;
    const Act a = L.back();
    const std::vector<Hit> f = hits(c);
    const bool noun = std::any_of(f.begin(), f.end(), [](const Hit& h) { return !h.all; });
    const auto redo = [&](const std::function<void()>& g) {
        if (pending_) resume(L.size() - 1);
        g();
        return true;
    };
    if (c.size() <= 3 && !noun && next() && c.any({"me pase", "me he pasado", "me pase un poco", "me pase tres pueblos"})) return c.done(), true;   // lo que sigue dice cuánto
    // "bájale a la batería" "súbela un pelín": las tres pistas, no la última
    if (a.kind == Act::Kind::Volume && a.ids.size() > 1 && !a.absolute && !pending_ && !noun && c.size() <= 5 && !c.t[0].clitic.empty() && c.verb({Do::Up, Do::Down, Do::Soften}) && !c.first(Kind::Section) && !c.first(Kind::Fx)) {
        const Amount m = amount(c);
        const double by = m.has && !m.word ? std::fabs(m.v) : c.any({"un poco", "un poquito", "poquito", "chin", "pelin", "chispa", "un pelo", "tantito"}) ? 1 : 2;
        const bool up = c.verb({Do::Up});
        c.done();
        return volume(a.ids, up ? by : -by, false), true;
    }
    // "sube todo un tono" "y la voz también": ha ido con lo demás
    if (a.kind == Act::Kind::Pitch && (a.how == "key" || a.what == "project.transpose") && noun && c.size() <= 5 && !ownVerb(c) && c.any({"tambien", "igual"})) return c.done(), c.see(0, c.size()), say("Ya ha ido con todo lo demás: la voz también está en el tono nuevo."), true;
    // "súbela" "ahora está muy dura": la mitad de lo que se subió
    if (a.kind == Act::Kind::Volume && !a.absolute && a.value > 0 && !noun && c.size() <= 6 && !ownVerb(c) && c.any({"muy dura", "muy duro", "demasiado dura", "demasiado duro", "muy fuerte", "muy alta", "muy alto"})) return c.done(), redo([&] { again(a, a.ids, pending_ ? 0.5 : -0.5); });
    // "la melodía fuera" "bueno, ponla solo en el estribillo"
    if (a.kind == Act::Kind::Mute && a.what == "on" && !noun && c.size() <= 8 && c.has("solo") && c.first(Kind::Section) && c.verb({Do::Add, Do::Leave, Do::Back, Do::On, Do::Sound}))
        if (const std::string where = sectionOf(c); !where.empty())
            if (const std::string rest = elsewhere(where); !rest.empty()) {
                c.done();
                if (pending_) resume(L.size() - 1);
                else for (const std::string& id : a.ids) select(id), step("track.mute", "off", "Volver a oír " + name(id));
                return sectionGain(rest, a.ids, -60), true;
            }
    // "quiero que suene más profesional" "más que todo la voz"
    if ((a.kind == Act::Kind::Master || a.kind == Act::Kind::Chain) && noun && c.size() <= 7 && !ownVerb(c) && c.any({"mas que todo", "sobre todo", "especialmente", "mayormente", "mas que nada", "mas la voz"})) {
        Strs ids;
        if (!targets(c, ids, Aim::Voice, false)) return true;
        c.done();
        for (const std::string& id : ids)
            if (vocal(id)) select(id), step("vocal.chain", "pop", "Escuchar " + name(id) + " y ponerle una cadena a su medida");
        if (r_.plan.steps.empty()) return false;
        return act(Act::Kind::Chain, ids, 0, "vocal.chain", "pop"), true;
    }
    if (a.kind != Act::Kind::Music || noun || a.said.empty() || c.first(Kind::Fx)) return false;
    if (c.t[0].w == "no" && c.size() <= 3 && next() && next()->size() <= 2 && next()->any({"otro", "otra"}) && (a.said.find("cambi") != std::string::npos || a.said.find("vari") != std::string::npos)) {
        c.see(0, c.size()), ++i_, cl_[i_].see(0, cl_[i_].size());
        return redo([&] { step(a.what, a.said, "Otra vez, con otra idea: " + inQuotes(a.said)), act(a.kind, {}, 0, a.what, a.how), acts_.back().said = a.said; });
    }
    // "cámbiale el bajo" "no, ese no, otro": otra vez lo mismo, con otra idea
    static const std::set<std::string> other = {"no", "ese", "esa", "este", "otro", "otra", "distinto", "distinta", "mejor", "asi", "tampoco", "prueba", "dame", "hazme", "con", "uno", "una", "pon", "ponme"};
    if (c.size() <= 6 && c.any({"otro", "otra"}) && only(c, other) && (a.said.find("cambi") != std::string::npos || a.said.find("vari") != std::string::npos)) {
        c.done(), c.see(0, c.size());
        return redo([&] { step(a.what, a.said, "Otra vez, con otra idea: " + inQuotes(a.said)), act(a.kind, {}, 0, a.what, a.how), acts_.back().said = a.said; });
    }
    // "hazme una base" "de reguetón" "pero más alegre": un cambio de la que hay, no la misma otra vez
    static const std::set<std::string> plain = {"mas", "menos", "todavia", "aun", "poco", "poquito", "un", "mucho", "bastante", "otra", "vez", "de", "nuevo", "y", "pero", "dale", "sigue", "asi", "no"};
    if (pending_ || c.size() > 8 || !(c.has("mas") || c.has("menos") || c.t[0].w == "mejor") || only(c, plain)) return false;
    if ((c.t[0].w == "mejor" || c.t[0].w == "pero") && c.size() > 1) c.set(std::vector<Token>(c.t.begin() + 1, c.t.end()));
    return changeMusic(c, true);
}

bool Reader::singAgain(const std::string& where) {
    if (where.empty() || lead().empty()) return false;
    const std::string one = where.substr(0, where.find('|')), id = lead();
    step("section.go", one, "Ir a " + one);
    select(id);
    step("record.arm", "", "Preparar " + name(id) + " para grabar");
    step("record.toggle", "", "Empezar a grabar (otra vez, para parar)");
    return act(Act::Kind::Other, {id}, 0, "grabar"), true;
}

bool Reader::askMusic(const std::string& text) {
    beat::BeatRequest now;
    beat::requestFromText(ctx_.beat, now);
    const beat::ParsedRequest q = beat::parseRequest(text, &now);
    if (q.kind == beat::RequestKind::Nothing || !q.notUnderstood.empty()) return false;
    std::string list;
    for (const std::string& u : q.understood) list += (list.empty() ? "" : " · ") + u;
    const std::string command = ctx_.song ? "song.change" : "beat.create";
    step(command, text, std::string("Cambiar la ") + (ctx_.song ? "canción" : "instrumental") + ": " + list);
    act(Act::Kind::Music, {}, 0, command);
    return acts_.back().said = text, true;
}

// "trap oscuro a 140 con campanas", "balada con piano a 70": un estilo y cómo lo quiere es pedir una instrumental, aunque no lo diga. Se mira la frase entera
// y antes que nada: si no, «con campanas» busca una pista, y «a 140» cambia el tempo.
bool Reader::styled(Clause& c) {
    if (i_ > 0 || pending_ || cl_.size() > 3) return false;
    if (cl_.size() == 1 && c.any({"clonar mi voz", "clona mi voz", "clonarme la voz", "copiar mi voz", "copia mi voz", "clonar la mia"})) return c.set(readWords("entrena mi voz", ctx_)), false;
    if (!ctx_.hasProject && cl_.size() == 1) {   // en la pantalla de inicio
        if (c.size() <= 7 && c.any({"lo de ayer", "la de ayer", "lo de anoche", "la de anoche", "donde lo deje", "donde lo dejamos", "la ultima que hice", "lo ultimo que hice"})) return c.set(readWords("abre mi ultima cancion", ctx_)), false;
        if (c.any({"encima de un beat", "sobre un beat", "encima de una base", "sobre una base", "encima de una instrumental"}) && c.verb({Do::Record, Do::Sing}))
            return c.done(), c.see(0, c.size()), ask("¿Ya tienes el beat, o te lo hago?", {{"Ya lo tengo: traerlo", "tengo un beat y quiero cantar encima"}, {"Házmelo tú", "hazme una instrumental"}}), true;
        if (c.any({"ayudame a hacer", "ayudame a crear", "ayudame con"}) && c.any({"cancion", "tema", "temazo", "canciones"})) return c.set(readWords("hazme una cancion", ctx_)), false;
    }
    const auto starts = [&](size_t i) { return i < c.size() && (c.t[i].kind == Kind::Style || genreWord(c.t[i].w)); };
    const bool base = c.t[0].w == "beat" || c.t[0].w == "base" || c.t[0].w == "instrumental", like = c.any({"algo tipo", "algo estilo", "algo como de", "algo al estilo"}) && c.t[0].w == "algo";
    if (base && cl_.size() == 1 && c.size() == 1 && tracks_.empty()) return c.set(readWords("hazme una instrumental", ctx_)), false;
    if (!starts(0) && !like && !(base && (starts(1) || starts(2)))) return false;   // "un trap con flauta": ya lo pide, y ya se sabe leer
    std::string text;
    for (const Clause& x : cl_) {
        if (x.question || x.first(Kind::Section) || std::any_of(x.t.begin(), x.t.end(), [](const Token& y) { return y.verb != Do::None && (y.order || y.wish || y.infinitive); })) return false;
        text += (text.empty() ? "" : ", ") + said(x, 0, x.size());
    }
    text = beatWords(text, false);
    const std::string full = (base ? "hazme " : like ? "hazme " : "hazme una base de ") + text;
    const beat::ParsedRequest q = beat::parseRequest(full);
    const bool artist = std::any_of(q.warnings.begin(), q.warnings.end(), [](const std::string& w) { return w.rfind("Has nombrado a ", 0) == 0; });
    if (q.kind != beat::RequestKind::New || !q.notUnderstood.empty() || (!artist && (q.understood.empty() || q.understood[0].rfind("Género", 0) != 0))) return false;
    if (tracks_.empty() ? false : !artist && q.understood.size() < 2) return false;   // "trap", "dembow", con una canción abierta: ya se sabe preguntar
    std::string list;
    for (const std::string& u : q.understood) list += (list.empty() ? "" : " · ") + u;
    for (const std::string& w : q.warnings)
        if (artist && w.rfind("Has nombrado a ", 0) == 0) note(w);
    for (Clause& x : cl_) x.done(), x.see(0, x.size());
    i_ = cl_.size() - 1;
    if (!ctx_.beat.empty() && !ctx_.song) return ask("Ya hay una instrumental. ¿La paso a ese estilo, o hago otra desde cero?", {{"Pasar esta a " + text, "que suene a " + text}, {"Otra desde cero", full}}), true;
    step("beat.create", tracks_.empty() ? text : full, "Crear una instrumental. " + list);
    act(Act::Kind::Music, {}, 0, "beat.create"), acts_.back().said = text;
    if (!tracks_.empty()) unsure();
    return true;
}

// Lo que se pide con rodeos y otra regla entendería a medias.
bool Reader::wants(Clause& c) {
    // "que caiga el beat en el segundo 30": hasta ahí, sin batería ni bajo. Si la base es un solo audio, se mueve entera, y eso ya se sabe hacer
    if (c.size() <= 12 && c.any({"caiga", "entre", "empiece", "arranque", "reviente", "rompa", "cae"}) && c.any({"beat", "base", "bateria", "ritmo", "bombo"}) && c.t[0].w == "que" && c.any({"en el", "en", "a los", "al"}) && c.first(Kind::Number) && !c.first(Kind::Section) && !c.any({"semicorchea", "corchea", "compas", "compases"})) {
        double from = 0, to = -1;
        std::string unit;
        Strs ids;
        const bool drums = std::any_of(tracks_.begin(), tracks_.end(), [](const ProducerTrack& t) { return t.role == TrackRole::Drums; });
        for (const ProducerTrack& t : tracks_)
            if (drums && (t.role == TrackRole::Drums || (t.role == TrackRole::Bass && !c.any({"bateria", "bombo", "ritmo"})))) ids.push_back(t.id);
        if (!moment(c, from) && (!range(c, from, to, unit) || unit != "s")) from = 0;
        if (const Strs whole = backing(); ids.empty() && whole.size() == 1 && from > 0 && c.any({"caiga", "entre"})) {
            c.done(), c.see(0, c.size());
            select(whole[0]);
            step("clip.move", "a " + number(from) + " s", "Que " + name(whole[0]) + " empiece en " + clock(from));
            return act(Act::Kind::Other, whole), true;
        }
        if (!ids.empty() && from > 0 && (ctx_.seconds <= 0 || from < ctx_.seconds)) return c.done(), c.see(0, c.size()), timeGain(ids, -60, 0, from, "s"), true;
    }
    // "quédate con la segunda toma", "pon la toma 3". En una canción desde la letra que el programa no puede cantar, las tomas son de la persona
    if ((!ctx_.song || !ctx_.noVoice.empty()) && !lead().empty() && c.size() <= 7 && c.any({"toma"}) && !c.verb({Do::Record, Do::Repeat, Do::Remove}) && (c.verb({Do::Select, Do::Add, Do::Leave, Do::Want}) || c.any({"quedate con", "me quedo con", "usa", "es mejor", "me gusta mas"}))) {
        const Token* const n = c.first(Kind::Number);
        const int which = n ? int(n->num) : c.any({"primera"}) ? 1 : c.any({"segunda"}) ? 2 : c.any({"tercera"}) ? 3 : c.any({"cuarta"}) ? 4 : 0;
        if (which >= 1 && which <= 99) {
            const std::string id = vocal(ctx_.selectedTrack) ? ctx_.selectedTrack : lead();
            c.done(), c.see(0, c.size());
            select(id);
            step("take.choose", std::to_string(which), "Que suene la toma " + std::to_string(which) + " de " + name(id));
            return act(Act::Kind::Other, {id}), true;
        }
    }
    // "quiero repetir solo la última frase": falta saber en qué segundo está
    if (!ctx_.song && c.size() <= 9 && c.any({"repetir", "repito", "volver a grabar", "grabar otra vez", "regrabar", "vuelvo a grabar"}) && c.any({"frase", "linea", "palabra", "palabras", "trozo", "cacho", "trocito"}) && !c.first(Kind::Number) && !c.any({"eco", "delay"}))
        return c.done(), c.see(0, c.size()), ask("¿De qué segundo a qué segundo? Escríbelo así: «quiero repetir del 0:45 al 1:05». Empiezo un poco antes y paro solo.", {{"Otra toma entera", "graba otra toma"}}), true;
    // "que la voz suene lejos": más sala y un poco menos de volumen. "La voz suena lejos" es una queja, y es otra cosa
    if (c.any({"lejos", "lejana", "lejano", "a lo lejos", "distante", "en otra habitacion", "en la otra habitacion"}) && !c.any({"no", "menos", "tan", "muy", "demasiado", "mas cerca", "mas lejos", "mas y mas"}) && !lead().empty() &&
        (std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.wish && (x.verb == Do::Sound || x.verb == Do::Hear); }) || c.verb({Do::Make, Do::Want, Do::Add, Do::Leave}))) {
        Strs ids;
        for (const Hit& h : hits(c))
            if (!h.all && !h.missing()) ids.insert(ids.end(), h.ids.begin(), h.ids.end());
        if (ids.empty()) ids = {lead()};
        c.done(), c.see(0, c.size());
        send(ids, -8);
        volume(ids, -3, false);
        return true;
    }
    // "la voz satura", "satura cuando grito": es una queja, no pide saturación
    if (const size_t v = std::min({c.find("satura"), c.find("saturan"), c.find("distorsiona"), c.find("revienta"), c.find("peta")}); v < c.size() && c.size() <= 7 && !lead().empty() && !c.any({"no", "que", "si", "por", "como"}) &&
        (c.any({"cuando grito", "al gritar", "cuando canto fuerte", "cuando subo", "me satura", "se satura", "se me satura", "me distorsiona"}) || (v > 0 && c.t[v - 1].noun() && vocal(hits(c).empty() || hits(c)[0].ids.empty() ? std::string() : hits(c)[0].ids[0]) && !c.t[v].wish))) {
        const std::string n = track(hits(c).empty() || hits(c)[0].ids.empty() ? lead() : hits(c)[0].ids[0])->name;
        c.done(), c.see(0, c.size());
        return ask("¿Se rompe ya en la grabación, o solo cuando suena con lo demás? Para la próxima, baja un poco el micro.", {{"En la grabación: repararla", "repara los golpes rotos de " + n}, {"Con lo demás: bajarla", "baja " + n + " 3 dB"}, {"No sé: míralo tú", "revisa " + n}}), true;
    }
    if (c.any({"golpes rotos", "golpes saturados", "lo que satura", "lo saturado", "lo que esta roto"}) && c.verb({Do::Fix, Do::Remove, Do::Clean}) && !lead().empty()) {
        Strs ids;
        for (const Hit& h : hits(c))
            if (!h.all && !h.missing()) ids.insert(ids.end(), h.ids.begin(), h.ids.end());
        if (ids.empty()) ids = {lead()};
        c.done(), c.see(0, c.size());
        for (const std::string& id : ids) select(id), step("track.repair", "picos", "Reparar los golpes rotos de " + name(id));
        return act(Act::Kind::Other, ids), true;
    }
    // "se oye el ratón", "se oyen las teclas"
    if (c.size() <= 8 && !lead().empty() && c.any({"se oye", "se oyen", "se escucha", "se escuchan", "se cuela", "se cuelan"}) && c.any({"raton", "el teclado", "las teclas", "la silla", "el reloj", "el boli"}) && !c.has("no")) {
        c.done(), c.see(0, c.size());
        select(lead());
        step("track.repair", "clics", "Quitar los clics de " + name(lead()));
        return act(Act::Kind::Other, {lead()}), true;
    }
    // "pon un reverse antes de la voz"
    if (c.size() <= 9 && c.any({"reverse", "revers", "al reves"}) && c.any({"antes de la voz", "antes de mi voz", "antes de que entre", "antes de entrar", "antes del estribillo", "antes del coro", "antes de cantar"}))
        return c.done(), c.see(0, c.size()), ask("Esa cola al revés que lleva hasta la voz todavía no la hago sola. A mano: copia la primera sílaba, dale la vuelta y ponla delante.", {{"Un silencio antes del estribillo", "mete un silencio antes del estribillo"}}), true;
    // "vuelve a la versión de ayer"
    if (c.size() <= 8 && c.any({"de ayer", "de anoche", "de antes de ayer", "de la semana pasada"}) && c.any({"version", "la de ayer", "lo de ayer", "copia", "la de anoche", "como estaba"}))
        return c.done(), c.see(0, c.size()), ask(ctx_.web ? "Cada vez que guardas se queda lo último: aquí no hay copias con fecha. Para tenerlas, guarda una copia con otro nombre." : "Al guardar se queda una copia de lo que había en la carpeta «Backups» de la canción, con su fecha. Se abren como cualquier proyecto.",
                                            ctx_.web ? std::vector<Option>{{"Guardar una copia", "guarda una copia"}} : std::vector<Option>{{"Abrir la carpeta", "abre la carpeta de la canción"}, {"Deshacer lo último", "deshaz"}}), true;
    // "que en el estribillo haya más voces": dobles, y solo ahí
    if (c.first(Kind::Section) && !lead().empty() && c.any({"haya mas voces", "hayan mas voces", "suenen mas voces", "se oigan mas voces", "quiero mas voces", "con mas voces", "metele mas voces", "mete mas voces"})) {
        const std::string where = sectionOf(c);
        if (where.empty()) return true;
        std::string list = where;
        if (const size_t p = list.rfind('|'); p != std::string::npos) list.replace(p, 1, " y ");
        for (size_t p; (p = list.find('|')) != std::string::npos;) list.replace(p, 1, ", ");
        c.done(), c.see(0, c.size());
        select(lead());
        step("vocal.parts", "dobles", "Hacer dos dobles de " + name(lead()) + ", uno a cada lado");
        act(Act::Kind::Voices, {lead()}, 0, "dobles");
        step("vocal.parts_in", where, "Y que suene solo en " + list + ": callada en lo demás");
        closed_ = r_.plan.steps.size();
        return true;
    }
    // "el estribillo va demasiado agudo para mí"
    if (const bool high = c.any({"demasiado agudo para mi", "demasiado aguda para mi", "muy agudo para mi", "muy aguda para mi", "demasiado alto para mi", "demasiado alta para mi", "muy alto para mi", "muy alta para mi"}),
        low = c.any({"demasiado grave para mi", "muy grave para mi", "demasiado bajo para mi", "demasiado baja para mi", "muy bajo para mi", "muy baja para mi"}); (high || low) && !c.has("para mi voz")) {
        c.done(), c.see(0, c.size());
        const std::string way = high ? "baja" : "sube", much = high ? "bajo" : "subo";
        if (ctx_.song) return ask("Entonces le " + much + " el tono a la canción entera. ¿Cuánto?", {{"Medio tono", way + " la canción medio tono"}, {"Un tono", way + " la canción un tono"}, {"Dos tonos", way + " la canción dos tonos"}}), true;
        return ask("Entonces conviene " + std::string(high ? "bajar" : "subir") + " el tono y volver a grabar la voz. ¿Cuánto " + much + " la música?", {{"Medio tono", way + " la música 1 semitono"}, {"Un tono", way + " la música 2 semitonos"}, {"Tono y medio", way + " la música 3 semitonos"}}), true;
    }
    // "me suena a ascensor", "suena genérico"
    if (!ctx_.beat.empty() && !ctx_.song && c.size() <= 7 && c.any({"a ascensor", "de ascensor", "a relleno", "generico", "generica", "sin gracia", "sin alma", "a musica de espera", "a nada"}) && c.verb({Do::Sound}))
        return c.done(), c.see(0, c.size()), ask("¿Qué le cambio?", {{"Más energía", "más energía"}, {"Otra melodía", "cambia solo la melodía"}, {"Otros sonidos", "cambia los sonidos"}, {"Otra distinta", "hazme otra distinta"}}), true;
    return false;
}

// Antes de que "puedo" o "si" conviertan la pregunta en una orden, y de que lo que no nombra nada vaya a la pista elegida.
bool Reader::asked(Clause& c) {
    if (worry(c)) return true;
    if (!c.question && (styled(c) || (ctx_.hasProject && wants(c)))) return true;
    // "más alto", y no se venía hablando de nada: ¿el qué?
    if (cl_.size() == 1 && c.size() <= 3 && lately().empty() && talk_.topic_.empty() && !(c.has("bajo") && !ctx_.beat.empty()) && ctx_.hasProject && !lead().empty() && ctx_.selectedTrack != lead() && !text_.empty() && c.has("mas") && c.any({"alto", "alta", "bajo", "bajito", "fuerte", "flojo", "bajita"}) && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.w == "mas" || x.w == "un" || x.w == "poco" || x.w == "poquito" || x.kind == Kind::Loud || x.kind == Kind::Quiet || x.w == "alto" || x.w == "alta" || x.w == "bajo" || x.w == "bajito" || x.w == "fuerte" || x.w == "flojo"; })) {
        const bool up = c.any({"alto", "alta", "fuerte"});
        const std::string how = up ? "sube " : "baja ", selected = track(ctx_.selectedTrack) ? track(ctx_.selectedTrack)->name : "";
        std::vector<Option> o;
        if (!selected.empty()) o.push_back({selected, how + selected});
        o.push_back({track(lead())->name, how + track(lead())->name});
        o.push_back({"Todo", how + "toda la canción"});
        c.done(), c.see(0, c.size());
        blank_ = how + "\x01";
        return ask(up ? "¿Qué subo?" : "¿Qué bajo?", o), true;
    }
    if (c.any({"movil", "celular", "telefono", "cel", "iphone", "android"}) && c.verb({Do::Record}) && c.any({"puedo", "se puede", "podria", "sirve", "vale"}) && !c.any({"grabe", "grabada", "grabado"})) {
        c.done(), c.see(0, c.size());
        return ask("Sí. Entra al estudio desde el navegador del móvil y graba ahí, mejor con auriculares. O graba con la grabadora del teléfono y me traes el archivo.", {{"Grabar mi voz ahora", "quiero grabar mi voz"}, {"Traer un audio", "importa un audio"}}), true;
    }
    return false;
}

// Lo que se calló en unas partes, otra vez. Si lo calló la receta de la instrumental, lo devuelve ella; si fue el volumen, el volumen.
bool Reader::comesBack(Clause& c) {
    // "no, mejor ponla otra vez", "no, vuelve a ponerlo": con el «no» ya ha vuelto
    if (i_ > 0 && !r_.plan.steps.empty() && r_.plan.steps.back().command == "history.undo" && !c.question && c.size() <= 5 && hits(c).empty() && !c.first(Kind::Number) && !c.first(Kind::Section) && !c.first(Kind::Fx) &&
        (c.any({"otra vez", "de nuevo", "como antes", "como estaba"}) || c.verb({Do::Back}))) return c.done(), c.see(0, c.size()), true;
    if (c.question || c.has("no") || c.first(Kind::Fx) || c.size() > 10 || !ctx_.hasProject) return false;
    const std::vector<Hit> f = hits(c);
    if (f.empty() || std::any_of(f.begin(), f.end(), [](const Hit& h) { return h.all || h.missing(); })) return false;
    const bool again = c.any({"otra vez", "de nuevo", "como antes"}), back = c.verb({Do::Back}) || c.any({"vuelve a poner", "vuelve a meter", "que vuelva", "que vuelvan", "que regrese", "regresa"});
    const bool part = c.first(Kind::Section) && c.first(Kind::Section)->val != "partes", puts = c.t[0].w == "con" || c.verb({Do::Add, Do::On});
    if (!(back && (part || again || c.any({"vuelva", "vuelvan", "regrese", "vuelve a poner", "vuelve a meter"}))) && !(puts && again)) return false;
    if (level(c) || amount(c).has || c.verb({Do::Up, Do::Down, Do::Remove}) || (next() && next()->first(Kind::Number))) return false;
    Strs ids;
    for (const Hit& h : f) ids.insert(ids.end(), h.ids.begin(), h.ids.end());
    // Con el botón de silencio o con otra pista en solo, es eso lo que hay que quitar, y ya se hace.
    if (!part && (std::any_of(tracks_.begin(), tracks_.end(), [](const ProducerTrack& t) { return t.solo; }) || std::any_of(ids.begin(), ids.end(), [&](const std::string& id) { return track(id)->mute; }))) return false;
    if (!part && c.t[0].w != "con" && std::none_of(lately().begin(), lately().end(), [](const Act& a) { return a.kind == Act::Kind::Section; })) return false;
    const std::string where = part ? sectionOf(c) : "";
    if (part && where.empty()) return true;
    if (beat::BeatRequest now; !ctx_.beat.empty() && beat::requestFromText(ctx_.beat, now) && std::any_of(now.spots.begin(), now.spots.end(), [](const beat::BeatSpot& s) { return s.who != beat::BeatSpot::Also; })) {
        std::string text = "con " + f[0].noun;
        if (part) text += " en " + said(c, size_t(c.first(Kind::Section) - c.t.data()) - (c.first(Kind::Section) != c.t.data() && ((c.first(Kind::Section) - 1)->w == "el" || (c.first(Kind::Section) - 1)->w == "la" || (c.first(Kind::Section) - 1)->w == "los" || (c.first(Kind::Section) - 1)->w == "las") ? 1 : 0), size_t(c.first(Kind::Section) - c.t.data()) + 1);
        const Saved was = save();
        if (askMusic(text)) return c.done(), c.see(0, c.size()), true;
        load(was);
    }
    c.done(), c.see(0, c.size());
    std::string list = where;
    if (const size_t p = list.rfind('|'); p != std::string::npos) list.replace(p, 1, " y ");
    for (size_t p; (p = list.find('|')) != std::string::npos;) list.replace(p, 1, ", ");
    for (const std::string& id : ids) select(id), step("section.restore", where, "Volver a oír " + name(id) + (list.empty() ? "" : " en " + list));
    return act(Act::Kind::Other, ids, 0, "section.restore", where), true;
}

// "solo la batería, más agresiva", "la batería, más agresiva": se lee entero, que la coma no la separa de lo que se dice de ella.
bool Reader::oneOnly(Clause& c) {
    // "no toques la batería, cambia lo demás", "...lo demás más alegre": todo menos eso
    if (const size_t at = c.find("lo demas") < c.size() ? c.find("lo demas") : c.find("el resto"); at < c.size() && i_ > 0 && !ctx_.beat.empty() && !c.question && c.size() <= 8) {
        const Clause& p = cl_[i_ - 1];
        if (const std::vector<Hit> f = hits(p); !f.empty() && !f[0].all && p.any({"no toques", "no me toques", "no cambies", "no me cambies", "no muevas", "deja", "dejame", "como esta", "igual"})) {
            std::string rest;
            for (size_t k = 0; k < c.size(); ++k)
                if (k != at && k != at + 1 && c.t[k].w != "todo" && c.t[k].verb != Do::Change) rest += (rest.empty() ? "" : " ") + c.t[k].raw;
            const size_t from = f.front().from, art = from > 0 && (p.t[from - 1].w == "la" || p.t[from - 1].w == "el" || p.t[from - 1].w == "las" || p.t[from - 1].w == "los") ? from - 1 : from;
            const std::string text = (rest.empty() ? std::string("cambia todo") : "todo " + rest) + " menos " + said(p, art, f.back().to);
            const Saved was = save();
            if (askMusic(text)) return c.done(), c.see(0, c.size()), true;
            load(was);
        }
    }
    if (ctx_.beat.empty() || c.question || c.size() > 7 || c.verb({Do::Up, Do::Down, Do::Remove, Do::Mute, Do::Hear, Do::Play, Do::Leave, Do::Record, Do::Export}) || c.first(Kind::Section) || c.first(Kind::Fx)) return false;
    const auto says = [](const Clause& x) { return x.has("mas") || x.has("menos"); };
    const bool first = c.t[0].w == "solo" || c.t[0].w == "solamente" || c.t[0].w == "unicamente", here = says(c);
    const Clause* const n = next();
    const bool after = !here && n && n->size() <= 5 && says(*n) && !ownVerb(*n) && hits(*n).empty() && !n->first(Kind::Section) && !n->first(Kind::Fx) && !n->any({"alto", "alta", "bajito", "bajita", "volumen"});
    if (!after && !(first && here)) return false;
    if (std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun() || x.kind == Kind::Compose || x.kind == Kind::Instrument; })) return false;
    const std::string text = said(c, 0, c.size()) + (after ? " " + said(*n, 0, n->size()) : "");
    beat::BeatRequest now;
    beat::requestFromText(ctx_.beat, now);
    const beat::ParsedRequest q = beat::parseRequest(text, &now);
    if (q.kind != beat::RequestKind::Change || !q.notUnderstood.empty() || q.request.touches.empty() || std::none_of(q.understood.begin(), q.understood.end(), [](const std::string& u) { return u.find(": ") != std::string::npos; })) return false;
    c.done(), c.see(0, c.size());
    if (after) ++i_, cl_[i_].done(), cl_[i_].see(0, cl_[i_].size());
    return askMusic(text);
}

// Maneras de pedir un cambio de la música o de una parte que no nombran lo que hay que hacer.
bool Reader::turns(Clause& c) {
    const auto took = [&] { return c.done(), c.see(0, c.size()), true; };
    const auto part = [](const Token& x) { return (x.kind == Kind::Section && x.val != "partes") || x.w == "coro"; };
    // "sube todo un tono y la voz también": la voz ya va en todo
    if (const size_t y = c.find("y"); y >= 3 && y + 1 < c.size() && c.size() - y <= 5 && c.first(Kind::All) && c.any({"tono", "tonos", "semitono", "semitonos"}) && c.t.back().w == "tambien") c.t.resize(y), c.set();
    // "la has liado, vuelve a como estaba": lo segundo ya lo dice
    if (next() && i_ == 0 && c.size() <= 4 && c.any({"la has liado", "la cagaste", "la has cagado", "la jodiste", "lo jodiste", "lo rompiste"})) return took();
    // "me equivoqué en la segunda estrofa, ¿cómo la vuelvo a grabar?"
    if (i_ == 0 && next() && next()->size() <= 7 && c.first(Kind::Section) && c.any({"me equivoque", "me he equivocado", "la cague", "me trabe", "me confundi", "me lie", "me sali", "no me salio", "no me sale"}) && (next()->verb({Do::Record, Do::Repeat}) || next()->any({"otra vez", "de nuevo", "repetir", "repetirlo", "repetirla"}))) {
        const std::string where = sectionOf(c);
        if (where.empty()) return true;
        took(), ++i_, cl_[i_].done(), cl_[i_].see(0, cl_[i_].size());
        return singAgain(where);
    }
    if (c.size() <= 3 && !c.question && c.t[0].verb == Do::Record && c.first(Kind::Section) && c.first(Kind::Section)->val != "partes" && !lead().empty()) {   // "graba estribillo"
        const std::string where = sectionOf(c);
        if (where.empty()) return true;
        return took(), singAgain(where);
    }
    // "que el estribillo suene más duro que el verso"
    if (!c.question && ctx_.hasProject && (c.t[0].w == "que" || c.verb({Do::Want}))) {
        const size_t more = c.find("mas"), than = size_t(std::find_if(c.t.begin() + long(std::min(more, c.size())), c.t.end(), [](const Token& x) { return x.w == "que"; }) - c.t.begin());
        const auto at = [&](size_t from, size_t to) { return size_t(std::find_if(c.t.begin() + long(from), c.t.begin() + long(to), part) - c.t.begin()); };
        if (more < c.size() && than < c.size())
            if (const size_t a = at(0, more), b = at(than, c.size()); a < more && b < c.size() && c.any({"duro", "dura", "fuerte", "alto", "alta", "potente", "grande", "gordo", "lleno", "llena", "fuerza", "energia", "subidon"})) {
                Clause one;
                one.set(std::vector<Token>(c.t.begin(), c.t.begin() + long(more)));
                if (one.t[a].w == "coro") one.t[a].kind = Kind::Section, one.t[a].val = "estribillo", one.set();
                if (const std::string where = sectionOf(one); !where.empty()) return took(), sectionGain(where, {}, 1.5), true;
            }
    }
    // "los dobles, pónmelos uno a cada lado": los que ya hay
    if (!c.question && c.has("dobles") && c.any({"a los lados", "a los 2 lados", "a los dos lados"}) && !group("dobles").empty() && pan(c)) return true;
    // "la voz clarita, pero metida en el beat"
    if (!c.question && !c.has("no") && !lead().empty() && c.any({"se entienda", "se me entienda", "se entiendan"}) && (c.any({"bien", "mejor", "clara", "clarita", "todo"}))) {
        const bool inside = c.any({"metida", "dentro", "encima", "integrada", "pegada"}) || (next() && next()->any({"metida", "dentro", "encima", "integrada", "pegada"})) || (next(2) && next(2)->any({"metida", "dentro", "encima", "integrada", "pegada"}));
        const std::string id = lead();
        took();
        while (next() && inside) ++i_, cl_[i_].done(), cl_[i_].see(0, cl_[i_].size());
        shape({id}, "presencia", 2);
        if (const Strs music = backing(); inside && music.size() == 1) select(music[0]), step("track.sidechain", id, "Que " + name(music[0]) + " baje un poco cuando suena " + name(id)), act(Act::Kind::Other, music);
        else if (!inside) volume({id}, 1, false);
        return true;
    }
    if (ctx_.beat.empty()) return false;
    // "ese piano no me late, pon otro instrumento"
    if (i_ == 0 && next() && next()->any({"otro instrumento", "otro sonido", "otra cosa", "algo distinto", "algo diferente"}) && next()->verb({Do::Add, Do::Change, Do::Want, Do::Make}) && c.has("no") && c.size() <= 7) {
        const auto thing = std::find_if(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun() || x.kind == Kind::Instrument; });
        if (thing != c.t.end()) {
            const std::string what = thing->w;
            const bool there = std::any_of(tracks_.begin(), tracks_.end(), [&](const ProducerTrack& t) { return producerNormalize(t.name).find(what.substr(0, 5)) != std::string::npos; });
            took(), ++i_, cl_[i_].done(), cl_[i_].see(0, cl_[i_].size());
            if (!there) return ask("En esta música no hay ningún " + what + ". ¿Qué cambio?", {{"La melodía", "cambia la melodía"}, {"Los acordes", "cambia los acordes"}, {"Los sonidos", "cambia los sonidos"}}), true;
            std::vector<Option> o;
            for (const char* x : {"piano", "guitarra", "campanas", "sintetizador", "flauta", "violines"})
                if (what.compare(0, 4, x, 0, 4) != 0) o.push_back({std::string(1, char(std::toupper(x[0]))) + (x + 1), "cambia " + what + " por " + x});
            return ask("¿Por cuál cambio " + what + "?", o), true;
        }
    }
    // "la melodía está muy repetitiva"
    if (!c.question && !c.has("no") && c.size() <= 8 && c.any({"repetitiva", "repetitivo", "repetitivos", "aburrida", "aburrido", "monotona", "monotono", "siempre igual", "siempre lo mismo"}))
        for (const auto& [word, text] : std::vector<std::pair<const char*, const char*>>{{"melodia", "cambia la melodia"}, {"bateria", "cambia la bateria"}, {"acordes", "cambia los acordes"}, {"bajo", "cambia el bajo"}})
            if (c.has(word)) return took(), askMusic(text);
    if (ctx_.song) return false;
    // "se me queda corto el beat, me falta sitio para otra estrofa"
    const auto extra = [&](const Clause& x) { return x.any({"otra estrofa", "otro verso", "una estrofa mas", "un verso mas", "otra parte", "otra estrofita"}) && (x.verb({Do::Add, Do::Lack, Do::Want, Do::Make}) || x.any({"sitio", "espacio", "hueco", "lugar"})); };
    if (next() && c.size() <= 6 && c.any({"queda corto", "queda corta", "es corto", "es corta", "muy corto", "muy corta"}) && extra(*next())) return took();
    if (!c.question && c.size() <= 9 && extra(c)) return took(), askMusic("añade un verso");
    // "que en las estrofas haya menos cosas sonando"
    if (!c.question && c.any({"menos cosas", "menos instrumentos", "menos elementos", "mas vacio", "mas vacia", "mas limpio", "mas limpia", "mas despejado", "mas hueco"}))
        if (const auto s = std::find_if(c.t.begin(), c.t.end(), part); s != c.t.end()) {
            const std::string kind = s->val == "verso" ? "los versos" : s->val == "estribillo" || s->w == "coro" ? "los estribillos" : s->val == "puente" ? "el puente" : s->val == "intro" ? "la intro" : "";
            if (!kind.empty()) return took(), askMusic("sin melodia en " + kind);
        }
    // "déjame nada más la pista sin mi voz para pasársela a un compa": para mandarla hay que sacarla
    if (!c.question && !lead().empty() && c.any({"sin mi voz", "sin la voz", "sin voz", "sin voces"}) && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.infinitive && (x.verb == Do::Share || x.w.rfind("pasar", 0) == 0 || x.w.rfind("mandar", 0) == 0 || x.w.rfind("enviar", 0) == 0); })) {
        std::vector<Token> t = readWords("exporta la base sin la voz", ctx_);
        for (Token& x : t) x.at = x.end = c.t[0].at, x.fixed = true;
        c.set(std::move(t));
    }
    return false;
}

// Preguntas que se contestan con palabras, y lo que se dice por decir.
bool Reader::words(Clause& c) {
    const auto says = [&](const std::string& t, std::vector<Option> o = {}) {
        c.done(), c.see(0, c.size());
        if (o.empty()) return say(t), true;
        return ask(t, std::move(o)), true;
    };
    // "está duro eso", "ta durísimo": es bueno
    static const std::set<std::string> great = {"esta", "ta", "quedo", "duro", "dura", "durisimo", "durisima", "heavy", "eso", "esto", "todo", "que", "bien", "ya", "ahora", "el", "la", "de", "manin", "dimelo", "loco", "asi"};
    if (cl_.size() <= 2 && !c.question && c.size() <= 5 && !c.has("no") && !c.has("muy") && c.any({"duro", "dura", "durisimo", "durisima"}) && (c.any({"esta duro", "ta duro", "esta dura", "quedo duro", "quedo dura", "esta durisimo", "esta durisima", "ta durisimo", "que duro", "que dura"})) &&
        std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) { return great.count(x.w) || kThings.count(x.w); }))
        return says("Me alegro. ¿Qué más hacemos?");
    if (c.any({"no se cantar", "no canto bien", "no tengo voz", "canto fatal", "no canto nada", "canto mal"}) && (c.any({"cancion", "tema", "rola", "musica"}) || (next() && next()->any({"cancion", "tema", "rola", "musica", "se puede"})) || (next(2) && next(2)->any({"se puede"})))) {
        while (next()) ++i_, cl_[i_].done(), cl_[i_].see(0, cl_[i_].size());
        return says(ctx_.web ? "Sí. Puedes hacer una instrumental, o la música y la melodía de tu letra para que la cante otra persona." : "Sí. Escribes la letra y la canta una voz entrenada; o haces solo la instrumental.", {{"Canción desde mi letra", "abre canción desde la letra"}, {"Hacer una instrumental", "hazme una instrumental"}});
    }
    if (!ctx_.hasProject && c.any({"donde"}) && (c.verb({Do::Save}) || c.any({"guardadas", "guardados", "guardan", "guarda"})) && c.any({"canciones", "cancion", "proyectos", "proyecto", "temas", "todo", "cosas"}))
        return says(ctx_.web ? "En este navegador, en la carpeta «Proyectos». Para tenerlas también fuera, abre una y saca el proyecto entero." : "En la carpeta «SURGE STUDIO AI/Proyectos» de tu ordenador, cada una en la suya.", {{"Ver mis canciones", "abre un proyecto"}});
    // "¿cómo me aprendo la melodía?"
    if (c.any({"me aprendo", "me la aprendo", "aprenderme", "aprendermela", "aprender", "practico", "practicar", "ensayo", "ensayar"}) && (c.any({"melodia", "cancion", "tema", "estribillo", "verso", "voz", "letra"}) || ctx_.song)) {
        if (ctx_.guide.empty()) return says("Pon la canción en bucle y canta encima, sin grabar todavía. Por trozos sale antes.", {{"Repetir en bucle", "pon el bucle"}, {"Más lenta para practicar", "más lenta"}});
        return says("Deja sola la melodía de guía, en bucle, y canta encima. Cuando te salga, pon la música y graba.", {{"Oír solo la guía", "deja sola la guía"}, {"Repetir en bucle", "pon el bucle"}});
    }
    // "¿qué me falta por grabar?"
    if (ctx_.song && c.any({"falta por grabar", "falta grabar", "faltan por grabar", "queda por grabar", "quedan por grabar", "queda por cantar", "falta por cantar", "faltan por cantar", "sin grabar"}) && (c.question || c.any({"que", "cuales", "cuantos"}))) {
        c.done(), c.see(0, c.size());
        say("Los versos que ya tienen voz salen marcados en la lista; los otros son los que faltan.");
        step("song.open", "", "Abrir la canción, verso a verso");
        act(Act::Kind::Other, {}, 0, "grabar");
        return true;
    }
    // "pues vamos con el coro", después de hablar de grabar
    const std::vector<Act>& L = lately();
    if (!L.empty() && L.back().kind == Act::Kind::Other && L.back().what == "grabar" && !c.question && c.size() <= 7 && c.first(Kind::Section) && !ownVerb(c) && !lead().empty()) {
        const std::string where = sectionOf(c);
        if (where.empty()) return true;
        return c.done(), c.see(0, c.size()), singAgain(where);
    }
    return false;
}

}  // namespace surge::lang
