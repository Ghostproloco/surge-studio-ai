// El proyecto con palabras: tempo y tono, transporte, pistas, clips, guardar y exportar, ventanas, preguntas, y lo que no se puede hacer.
#include <algorithm>
#include <cmath>
#include <set>

#include "dsp/pitch/pitch.h"
#include "services/producer/language_internal.h"
#include "services/producer/mix_moves.h"

namespace surge::lang {

namespace {

using Set = std::set<std::string>;
using moves::fxName;

const std::map<std::string, const char*> kPreset = {{"streaming", "Spotify y YouTube"}, {"apple", "Apple Music"}, {"podcast", "podcast"}, {"loud", "que suene fuerte"}, {"none", ""}};

// Lo que se puede abrir, con las palabras con las que se pide.
struct Window {
    const char* command;
    const char* name;
    std::vector<const char*> words;
};
const std::vector<Window>& windowList() {
    static const std::vector<Window> k = {
        {"song.open", "«Canción desde la letra»", {"cancion desde la letra", "canciones con letra", "cancion con letra"}},
        {"voice.train", "«Entrenar una voz»", {"entrenar una voz", "entrenar la voz", "entrenar mi voz", "entrenamiento"}},
        {"voice.library", "tus voces", {"mis voces", "biblioteca de voces"}},
        {"view.voice_lab", "Voice Lab", {"voicelab", "laboratorio de voz"}},
        {"media.links", "«Audio desde enlaces»", {"enlaces", "links", "audio de youtube", "audio desde enlaces", "bajar de youtube", "descargar de youtube"}},
        {"view.lyrics", "las letras", {"las letras", "la letra", "letras"}},
        {"view.prompter", "el apuntador", {"apuntador", "teleprompter", "prompter"}},
        {"view.pianoroll", "el piano roll", {"pianoroll", "editor de notas", "las notas"}},
        {"view.compose", "Composición", {"composicion", "ventana de componer"}},
        {"view.smartedit", "Edición inteligente", {"edicion inteligente", "editor inteligente"}},
        {"view.tune", "SURGE TUNE", {"surge tune", "afinador", "ventana de afinar"}},
        {"view.stems", "«Separar pistas»", {"separar pistas", "separacion", "stems"}},
        {"view.restore", "«Restaurar audio»", {"restaurar", "restauracion", "restaurar audio"}},
        {"view.vocal", "«Voz inteligente»", {"voz inteligente"}},
        {"view.master", "Mastering", {"mastering"}},
        {"view.fx_editor", "los efectos", {"efectos", "editor de efectos", "los efectos"}},
        {"view.mixer", "el mezclador", {"mezclador", "mixer", "consola", "los faders"}},
        {"view.inspector", "el Inspector", {"inspector"}},
        {"view.browser", "el navegador de archivos", {"navegador", "mis archivos", "explorador"}},
        {"view.history", "el historial", {"historial"}},
        {"view.appearance", "«Apariencia y luces»", {"apariencia", "luces", "tema claro", "tema oscuro", "modo claro", "modo oscuro", "los colores"}},
        {"audio.devices", "«Audio y dispositivos»", {"dispositivos", "ajustes de audio", "tarjeta de sonido", "configuracion de audio", "microfono", "micro", "la salida de audio", "latencia"}},
        {"render.export", "Exportar", {"exportar", "exportacion"}},
        {"beat.create", "«Crear una instrumental»", {"instrumentales", "crear una instrumental", "instrumental"}},
    };
    return k;
}

// Qué es cada cosa, en una frase. Con lo que se puede hacer con ella.
struct Fact {
    std::vector<const char*> words;
    const char* text;
    Option act;
};
const std::vector<Fact>& factList() {
    static const std::vector<Fact> k = {
        {{"compresor", "compresion"}, "El compresor baja lo que suena más fuerte, así la voz se oye igual de cerca todo el rato.", {"Ponérselo a la voz", "ponle compresor a la voz"}},
        {{"ecualizador", "eq", "ecualizacion"}, "El ecualizador sube o baja graves, medios y agudos: quita barro, da brillo o hace sitio.", {"Más brillo a la voz", "más brillo a la voz"}},
        {{"deesser", "eses"}, "El de-esser baja solo las eses cuando silban.", {"Ponérselo a la voz", "quita las eses de la voz"}},
        {{"reverb"}, "La reverb es el eco de una sala: aleja la voz y le da espacio. Con poca, la voz suena cerca.", {"Ponerle un poco a la voz", "ponle un poco de reverb a la voz"}},
        {{"delay", "eco"}, "El delay repite lo que suena, como un eco, al tempo de la canción.", {"Ponerle un poco a la voz", "ponle eco a la voz"}},
        {{"autotune", "afinacion"}, "El autotune lleva cada nota a la más cercana de la escala. Rápido suena a robot; lento, natural.", {"Afinar la voz", "afina la voz"}},
        {{"sidechain"}, "El sidechain baja una pista un momento cuando suena otra: el bajo se aparta cuando pega el bombo.", {"Hacerlo con el bajo y el bombo", "que el bajo se aparte con el bombo"}},
        {{"mastering", "master", "masterizar"}, "El mastering es el último paso: iguala el tono y pone el volumen que piden Spotify y las demás, sin que se rompa.", {"Masterizar", "masteriza la canción"}},
        {{"lufs"}, "Los LUFS miden lo fuerte que suena una canción para el oído. Spotify y YouTube la ponen a -14.", {"Masterizar para Spotify", "masteriza para spotify"}},
        {{"bpm", "tempo"}, "El tempo son los golpes por minuto. El trap suele ir a 140, el reggaetón a 95 y el boom bap a 90.", {}},
        {{"tonalidad", "tono"}, "La tonalidad es la nota en la que descansa la canción. Sirve para afinar la voz y para que los acordes casen.", {}},
        {{"dobles", "doble"}, "Un doble es la misma voz grabada otra vez y puesta debajo: suena más ancha y más gorda.", {"Hacer dobles de la voz", "ponle dobles a la voz"}},
        {{"puerta", "gate", "puerta de ruido"}, "La puerta de ruido calla la pista cuando nadie canta, y así no se oye el fondo.", {"Ponérsela a la voz", "ponle una puerta de ruido a la voz"}},
        {{"saturacion", "distorsion"}, "La saturación redondea y ensucia un poco el sonido: da calor y hace que se note más.", {"Ponerle un poco a la voz", "ponle saturación a la voz"}},
        {{"bus", "buses"}, "Un bus junta varias pistas para subirlas, bajarlas o ponerles un efecto a la vez.", {"Crear uno de reverb", "crea un bus de reverb"}},
        {{"stems"}, "Los stems son las piezas de una canción por separado: voz, batería, bajo y lo demás.", {"Separar la canción", "abre separar pistas"}},
        {{"midi"}, "MIDI son las notas, no el sonido: puedes cambiar el instrumento y mover cada nota.", {"Crear una pista de piano", "crea una pista de piano"}},
    };
    return k;
}

}  // namespace

std::string presetText(const std::string& key) { return kPreset.count(key) ? kPreset.at(key) : key; }
std::string goalText(const std::string& command, const std::string& preset) {
    if (command == "master.auto") return "Masterizar para " + presetText(preset);
    return "Mezclar la canción: volumen de cada pista, cadena de voz y reverb" + (preset == "none" ? ", sin mastering" : ". Después, mastering para " + presetText(preset));
}
std::string clock(double seconds) {
    const int s = std::max(0, int(seconds + 0.5));
    char b[24];
    std::snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60);
    return b;
}
std::string keyText(const std::string& key) {
    int k = 0;
    pitch::Scale s = pitch::Scale::Major;
    return pitch::parseKey(key, k, s) ? pitch::keyName(k, s) : key;
}

// El aspecto del programa: el tema, las luces, el color y el tamaño. No hace falta una canción.
bool Reader::look(Clause& c) {
    using Names = std::vector<std::pair<std::vector<const char*>, const char*>>;
    static const Names kThemes = {{{"claro", "clarito", "blanco", "de dia"}, "claro"}, {{"oscuro", "negro", "de noche"}, "oscuro"}, {{"carbon", "gris"}, "carbon"}, {{"violeta", "morado"}, "violeta"}, {{"oceano", "azul"}, "oceano"}},
                       kColors = {{{"rojo", "roja", "rojas", "rojos"}, "rojo"}, {{"azul", "azules"}, "azul"}, {{"verde", "verdes"}, "verde"}, {{"morado", "morada", "moradas", "violeta", "violetas", "lila", "lilas"}, "violeta"}, {{"rosa", "rosas", "fucsia"}, "rosa"},
                                  {{"naranja", "naranjas", "ambar", "amarillo", "amarilla", "amarillas", "dorado", "doradas"}, "ambar"}, {{"cian", "celeste", "celestes", "turquesa", "turquesas"}, "cian"}, {{"blanco", "blanca", "blancas"}, "blanco"}};
    const auto pick = [&](const Names& v) -> std::string {
        for (const auto& [words, key] : v)
            for (const char* w : words)
                if (c.any({w})) return key;
        return {};
    };
    const auto set = [&](const char* command, const std::string& arg, const std::string& text) {
        c.done();
        step(command, arg, text);
        act(Act::Kind::Other);
        return true;
    };
    if (c.any({"luces", "leds", "rgb", "lucecitas", "luces rgb"})) {
        if (c.verb({Do::Remove, Do::Off, Do::Mute}) || c.any({"sin", "apagadas"})) return set("view.lights", "apagadas", "Apagar las luces");
        if (c.any({"musica", "ritmo", "compas", "cancion", "beat"})) return set("view.lights", "musica", "Que las luces sigan la música");
        if (c.any({"suaves", "flojas", "tranquilas", "discretas"})) return set("view.lights", "suaves", "Luces suaves");
        if (const std::string color = pick(kColors); !color.empty()) return set("view.lights", color, "Luces de color " + color);
        if (c.any({"arcoiris", "espectro", "de colores", "todos los colores", "gamer", "gaming"}) || c.verb({Do::On, Do::Add, Do::Want})) return set("view.lights", "espectro", "Luces de colores");
        return false;
    }
    if (c.any({"alto contraste", "contraste alto", "mas contraste"})) return set("view.theme", "contraste", "Poner el tema de alto contraste");
    if (c.any({"tema", "modo"}))
        if (const std::string theme = pick(kThemes); !theme.empty()) return set("view.theme", theme, "Poner el tema " + theme);
    const bool program = c.any({"programa", "app", "aplicacion", "interfaz", "botones", "acento"});
    if (program && c.any({"color"}))
        if (const std::string color = pick(kColors); !color.empty() && color != "rojo" && color != "blanco") return set("view.accent", color, "Botones de color " + color);
    if (program || c.any({"la letra", "las letras", "letra", "letras", "texto", "textos", "pantalla", "la pantalla"})) {
        if (c.any({"mas grande", "mas grandes", "grande", "grandes", "agranda", "agrandar", "agrandame"})) return set("view.size", "+", "Hacer más grandes las letras y los botones");
        if (c.any({"mas pequena", "mas pequeno", "mas pequenas", "mas pequenos", "mas chica", "mas chicas", "mas chico", "mas chicos", "achica"})) return set("view.size", "-", "Hacer más pequeñas las letras y los botones");
    }
    return false;
}

bool Reader::history(Clause& c) {
    const bool back = c.any({"vuelve atras", "volver atras", "atras", "paso atras"}) && !c.first(Kind::Track) && (c.verb({Do::Back}) || c.size() <= 3);
    if (c.any({"equivocado", "equivoque", "equivoco", "confundido", "la he liado", "la cague", "la he cagado"})) return c.done(), next() || (undoLast("Deshacer lo último"), true);   // "me he equivocado, vuelve atrás"
    const bool mine = c.any({"lo que hiciste", "lo que has hecho", "lo ultimo que hiciste"}) && c.verb({Do::Back, Do::Remove, Do::Other});   // "regresa lo que hiciste"
    const bool earlier = c.any({"la de antes", "el de antes", "la anterior", "el anterior"}) && (c.verb({Do::Back, Do::Leave, Do::Want, Do::Add}) || c.has("mejor")) && hits(c).empty();   // "vuelve a la de antes"
    if (c.verb({Do::Undo}) || back || mine || earlier) {
        const Token* n = c.first(Kind::Number);
        c.any({"eso", "lo ultimo", "ultimo", "ultima", "cambio", "todo", "lo de antes"});
        const int times = n ? std::clamp(int(n->num), 1, 10) : 1;
        if (!n && c.has("todo")) note("Deshago lo último. Para ir más atrás, repítelo o usa el historial.");
        if (pending_ && times == 1) return undoLast({}), true;
        for (int i = 0; i < times; ++i) step("history.undo", "", times > 1 ? "Deshacer (" + std::to_string(i + 1) + " de " + std::to_string(times) + ")" : "Deshacer lo último");
        act(Act::Kind::Other);
        return true;
    }
    if (!c.verb({Do::Redo}) || c.any({"melodia", "bateria", "mezcla"})) return false;
    step("history.redo", "", "Rehacer");
    act(Act::Kind::Other);
    return true;
}

// ------------------------------------------------------------------------------------------------------- Tempo y tonalidad

// "la menor", "do sostenido menor", "C#m", "Fa#": con su modo, o tras "tonalidad".
bool Reader::key(const Clause& c, std::string& out) const {
    static const std::map<std::string, const char*> es = {{"do", "C"}, {"re", "D"}, {"mi", "E"}, {"fa", "F"}, {"sol", "G"}, {"la", "A"}, {"si", "B"}};
    const bool named = c.any({"tonalidad", "tono", "clave", "escala"});
    for (size_t i = 0; i < c.size(); ++i) {
        const auto w = [&](size_t k) { return k < c.size() ? c.t[k].raw : std::string(); };
        std::string note = w(i), k;
        size_t j = i + 1;
        const bool sharp = note.size() > 2 && note.back() == '#';
        if (sharp) note.pop_back();
        if (es.count(note)) {
            k = es.at(note);
            if (sharp) k += "#";
            else if (w(j) == "sostenido") k += "#", ++j;
            else if (w(j) == "bemol") k += "b", ++j;
        } else if (note.size() <= 3 && !note.empty() && note[0] >= 'a' && note[0] <= 'g' && (note.size() > 1 || w(j) == "menor" || w(j) == "mayor")) {   // "f#m", "bbm", "c menor"
            k = std::string(1, char(note[0] - 32));
            size_t p = 1;
            if (p < note.size() && (note[p] == '#' || note[p] == 'b')) k += note[p++];
            else if (sharp) k += "#";
            if (note.substr(p) == "m") {
                out = k + "m";
                c.see(i, i + 1);
                return true;
            }
            if (p < note.size() || (sharp && false)) continue;
        } else {
            continue;
        }
        const bool minor = w(j) == "menor", major = w(j) == "mayor";
        if (!minor && !major && !(named && j == c.size() && !(note == "la" && c.size() == 1))) continue;
        c.see(i, minor || major ? j + 1 : j);
        out = k + (minor ? "m" : "");
        return true;
    }
    return false;
}

bool Reader::project(Clause& c) {
    // Más rápida o más lenta: también los audios, sin cambiar el tono.
    const auto speed = [&](double to) {
        to = std::round(std::clamp(to, 40.0, 300.0));
        step("project.speed", number(to), std::string("Que la canción vaya más ") + (to >= ctx_.bpm ? "rápida" : "lenta") + ": de " + number(ctx_.bpm) + " a " + number(to) + " BPM");
        act(Act::Kind::Tempo, {}, to);
        return true;
    };
    if (const bool up = c.has("spedup"); up || c.has("slowed")) {   // subida o bajada de velocidad con su tono, como en las redes
        if (!needProject()) return true;
        c.any({"version", "una version"}), c.first(Kind::Fx, "reverb");
        const double to = std::round(std::clamp(ctx_.bpm * (up ? 1.2 : 0.85), 40.0, 300.0));
        step("project.transpose", up ? "3" : "-3", up ? "Subir toda la canción 3 semitonos" : "Bajar toda la canción 3 semitonos");
        speed(to);
        if (!up && c.first(Kind::Fx, "reverb") && !lead().empty()) send({lead()}, -10);
        return true;
    }
    if (c.first(Kind::Compose) || c.first(Kind::Fx) || c.has("clip")) return false;
    const Token* n = c.first(Kind::Number);
    const std::vector<Hit> found = hits(c);
    const bool noun = std::any_of(found.begin(), found.end(), [](const Hit& h) { return !h.all; });
    const auto song = [&](const std::string& text) {   // la voz cantada depende del tempo y del tono: el cambio pasa por la canción
        c.done();
        step("song.change", said(c, 0, c.size()), text);
        act(Act::Kind::Music, {}, 0, "song.change");
        return true;
    };
    // "sube la canción dos semitonos", "bájala un tono"
    if (c.any({"semitono", "semitonos", "tono", "tonos", "octava", "octavas"}) && c.verb({Do::Up, Do::Down, Do::Transpose, Do::Change}) && (n || c.any({"medio tono", "una octava", "un tono", "un semitono"}))) {
        double v = 0;
        for (size_t i = 0; i < c.size() && v == 0; ++i) {
            const std::string& w = c.t[i].w;
            const double k = i && c.t[i - 1].kind == Kind::Number ? std::fabs(c.t[i - 1].num) : 1;
            const bool counted = i && (c.t[i - 1].kind == Kind::Number || c.t[i - 1].w == "un" || c.t[i - 1].w == "una");   // "baja el tono de la canción un semitono"
            if (w.rfind("semitono", 0) == 0) v = k;
            else if (w.rfind("tono", 0) == 0 && counted) v = 2 * k;
            else if (w.rfind("octava", 0) == 0) v = 12 * k;
        }
        v = std::round(v) * (c.verb({Do::Down}) ? -1 : 1);
        c.done();
        const std::string much = number(std::fabs(v)) + (std::fabs(v) == 1 ? " semitono" : " semitonos");
        if (!needProject()) return true;
        if (v == 0 || std::fabs(v) > 12) return ask("Puedo mover el tono hasta 12 semitonos. ¿Cuánto?", {{"Un tono arriba", "sube la canción un tono"}, {"Un tono abajo", "baja la canción un tono"}}), true;
        if (noun) {
            Strs ids;
            if (!targets(c, ids, Aim::Any, false)) return true;
            for (const std::string& id : ids) {
                select(id);
                step("track.select_clips", "", "Elegir sus clips");
                step("clip.pitch", number(v), (v > 0 ? "Subir " : "Bajar ") + name(id) + " " + much + " de tono, sin cambiar la velocidad");
            }
            act(Act::Kind::Other, ids);
            return true;
        }
        if (ctx_.song) return song((v > 0 ? "Subir la canción " : "Bajar la canción ") + much);
        step("project.transpose", number(v), (v > 0 ? "Subir toda la canción " : "Bajar toda la canción ") + much + " de tono, sin cambiar la velocidad");
        act(Act::Kind::Other);
        return true;
    }
    if (std::string k; !n && c.any({"el tono", "de tono"}) && c.verb({Do::Up, Do::Down, Do::Transpose, Do::Change}) && !c.question && !key(c, k)) {
        if (!needProject()) return true;
        Strs ids;
        if (noun && !targets(c, ids, Aim::Any, false)) return true;
        const std::string who = ids.empty() ? "la canción" : track(ids[0])->name;
        c.done();
        return ask("¿Cuánto le cambio el tono" + (ids.empty() ? std::string() : " a " + inQuotes(who)) + "?", {{"Un semitono arriba", "sube " + who + " 1 semitono"}, {"Un semitono abajo", "baja " + who + " 1 semitono"}, {"Un tono arriba", "sube " + who + " 2 semitonos"}, {"Un tono abajo", "baja " + who + " 2 semitonos"}}), true;
    }
    if (n && noun && n->num >= 50 && n->num <= 220 && !n->sign && !c.any({"db", "dbs", "decibelios", "tempo", "bpm"}) && c.has("a") && std::all_of(found.begin(), found.end(), [](const Hit& h) { return h.all || h.noun == "beat"; })) {   // "el beat está a 90"
        if (!needProject()) return true;
        c.any({"esta", "va"});
        step("project.set_tempo", number(n->num), "Tempo a " + number(n->num) + " BPM");
        act(Act::Kind::Tempo, {}, n->num);
        return true;
    }
    if (const bool twice = c.verb({Do::Double}) || c.any({"el doble"}), half = c.any({"la mitad", "mitad"}); (twice || half) && c.has("tempo")) {
        if (!needProject()) return true;
        const double v = std::clamp(std::round(twice ? ctx_.bpm * 2 : ctx_.bpm / 2), 40.0, 300.0);
        step("project.set_tempo", number(v), "Tempo de " + number(ctx_.bpm) + " a " + number(v) + " BPM");
        act(Act::Kind::Tempo, {}, v);
        return true;
    }
    if (noun && !c.any({"tempo", "bpm"})) return false;
    const bool tempo = c.any({"tempo", "bpm", "velocidad", "pulsaciones", "bpms"});
    const bool alone = !c.first(Kind::Section) && !c.any({"db", "dbs", "decibelios", "minuto", "minutos", "segundo", "segundos", "compas", "compases"}) && c.size() <= 5 && (c.has("a") || c.size() == 1) && !c.verb({Do::Move, Do::Go, Do::Up, Do::Down, Do::Repeat});
    const auto beat = [&](const std::string& how, const std::string& text) {   // y la instrumental se rehace a su medida
        c.done();
        step("beat.create", how, text);
        act(Act::Kind::Music, {}, 0, "beat.create");
        return true;
    };
    if (n && n->num >= 40 && n->num <= 300 && !n->sign && (tempo || alone) && !c.question) {
        if (!needProject()) return true;
        if (ctx_.song) return song("Poner la canción a " + number(n->num) + " BPM");
        if (!ctx_.beat.empty()) return beat("a " + number(n->num) + " bpm", "Poner la instrumental a " + number(n->num) + " BPM");
        if (c.verb({Do::Up, Do::Down, Do::Faster, Do::Slower})) return speed(n->num);
        c.verb({Do::Change});
        step("project.set_tempo", number(n->num), "Tempo a " + number(n->num) + " BPM");
        act(Act::Kind::Tempo, {}, n->num);
        return true;
    }
    if (tempo && n && !c.question) return ask("El tempo va de 40 a 300 BPM. ¿A cuánto lo pongo?", {{"90", "pon el tempo a 90"}, {"120", "pon el tempo a 120"}, {"140", "pon el tempo a 140"}}), true;
    const bool slow = c.any({"lento", "lenta", "despacio", "despacito"}) || c.verb({Do::Slower}), fast = c.any({"rapido", "rapida", "deprisa", "rapidito", "rapidita"}) || c.verb({Do::Faster});
    if ((slow || fast) && c.any({"muy", "demasiado", "tan", "va"}) && !c.any({"mas", "menos"}) && !c.verb({Do::Want, Do::Add, Do::Make})) {   // "va muy lenta": más rápida
        if (!needProject()) return true;
        if (!ctx_.beat.empty() || ctx_.song) {
            step(ctx_.song ? "song.change" : "beat.create", slow ? "más rápida" : "más lenta", slow ? "Hacerla más rápida" : "Hacerla más lenta");
            act(Act::Kind::Music, {}, 0, ctx_.song ? "song.change" : "beat.create");
            return true;
        }
        return speed(ctx_.bpm + (slow ? 5 : -5));
    }
    if ((slow || fast) && (c.any({"mas", "menos"}) || c.verb({Do::Slower, Do::Faster}) || (tempo && c.verb({Do::Up, Do::Down})) || c.verb({Do::Add, Do::Make, Do::Want}))) {
        if (!ctx_.beat.empty() || ctx_.song) return false;   // lo cambia la instrumental o la canción
        if (!needProject()) return true;
        const Amount a = amount(c);
        return speed(ctx_.bpm + (slow ? -1 : 1) * (c.has("menos") ? -1 : 1) * (a.word ? (a.v <= 1 ? 3 : 10) : 5));
    }
    if (tempo && !c.question && c.verb({Do::Up, Do::Down})) {
        if (!needProject()) return true;
        return speed(ctx_.bpm + (c.verb({Do::Down}) ? -1 : 1) * (n ? std::fabs(n->num) : 5));
    }
    if (tempo && c.verb({Do::Change, Do::Add}) && !n) return ask("¿A cuánto pongo el tempo?", {{"90", "pon el tempo a 90"}, {"120", "pon el tempo a 120"}, {"140", "pon el tempo a 140"}}), true;
    std::string k;
    if (!c.question && !c.verb({Do::Tune}) && key(c, k)) {
        if (!needProject()) return true;
        c.any({"en", "tonalidad", "tono", "cancion"}), c.verb({Do::Share, Do::Change, Do::Convert, Do::Transpose});
        if (ctx_.song) return song("Pasar la canción a " + keyText(k));
        if (!ctx_.beat.empty() && ownVerb(c)) return beat("en " + keyText(k), "Pasar la instrumental a " + keyText(k));
        // Con música ya en otro tono, "pásala a re menor" es moverla; "está en re menor", decirlo.
        int from = 0, to = 0;
        pitch::Scale was = pitch::Scale::Major, now = was;
        const bool full = std::any_of(tracks_.begin(), tracks_.end(), [](const ProducerTrack& t) { return t.hasClips; });
        if (full && k != ctx_.key && c.verb({Do::Share, Do::Change, Do::Convert, Do::Transpose, Do::Up, Do::Down, Do::Add}) && pitch::parseKey(ctx_.key, from, was) && pitch::parseKey(k, to, now)) {
            const Option told{"Ya está en " + keyText(k), "la canción está en " + keyText(k)};
            if (was != now) return ask("Lo que ya está grabado no puede pasar de " + std::string(was == pitch::Scale::Major ? "mayor a menor" : "menor a mayor") + ". ¿O es que ya está en " + keyText(k) + "?", {told}), true;
            if (c.verb({Do::Add}) || c.has("tonalidad")) return ask("¿La muevo hasta " + keyText(k) + ", o es que ya está en ese tono?", {{"Moverla a " + keyText(k), "pasa la canción a " + keyText(k)}, told}), true;
            const int up = ((to - from) % 12 + 12) % 12, n = up > 6 ? up - 12 : up;
            step("project.transpose", number(n), "Pasar la canción a " + keyText(k) + ": " + (n > 0 ? "subir" : "bajar") + " todo " + number(std::abs(n)) + (std::abs(n) == 1 ? " semitono" : " semitonos") + ", sin cambiar la velocidad");
            act(Act::Kind::Other);
            return true;
        }
        step("project.set_key", k, "Tonalidad: " + keyText(k));
        act(Act::Kind::Other);
        return true;
    }
    if (c.any({"tonalidad"}) && !c.question && c.verb({Do::Change, Do::Add})) return ask("¿Qué tonalidad? Por ejemplo, «La menor» o «Do sostenido menor».", {{"La menor", "tonalidad la menor"}, {"Do mayor", "tonalidad do mayor"}, {"Mi menor", "tonalidad mi menor"}}), true;
    return false;
}

// ------------------------------------------------------------------------------------------------------------- Transporte

bool Reader::moment(const Clause& c, double& s) const {
    const bool minutes = c.any({"minuto", "minutos"}), seconds = c.any({"segundo", "segundos"});
    if (const Token* time = c.first(Kind::Time)) {
        int m = 0;
        float sec = 0;
        std::sscanf(time->w.c_str(), "%d:%f", &m, &sec);
        return s = m * 60 + double(sec), true;
    }
    if (!minutes && !seconds) return false;
    std::vector<double> n;
    for (size_t i = 0; i < c.size(); ++i)
        if (c.t[i].kind == Kind::Number) n.push_back(std::fabs(c.t[i].num)), c.see(i, i + 1);
    if (n.empty()) return false;
    return s = minutes ? n[0] * 60 + (n.size() > 1 && n[1] < 60 ? n[1] : 0) : n[0], true;
}

bool Reader::transport(Clause& c) {
    const auto go = [&](const std::string& command, const std::string& arg, const std::string& text) {
        step(command, arg, text);
        act(Act::Kind::Other);
        return true;
    };
    const bool play = c.any({"play", "al play"}) || c.verb({Do::Play});
    if (double s = 0; moment(c, s)) {
        if (!needProject()) return true;
        c.verb({Do::Go, Do::Add, Do::Play, Do::Hear});
        step("transport.seek", number(s), "Ir al " + clock(s));
        if (play || c.verb({Do::Hear})) step("transport.play", "", "Reproducir");
        act(Act::Kind::Other);
        return true;
    }
    if (c.any({"principio", "inicio", "comienzo"}) && (c.verb({Do::Add, Do::Back, Do::Go, Do::Play, Do::Hear, Do::Begin}) || c.any({"desde", "al"}))) {
        if (!needProject()) return true;
        c.any({"desde", "el", "al", "cancion"});
        step("transport.seek", "0", "Ir al principio");
        if (play || c.verb({Do::Add, Do::Hear}) || c.has("desde")) step("transport.play", "", "Reproducir");
        act(Act::Kind::Other);
        return true;
    }
    if (c.any({"metronomo", "claqueta", "el clic", "el click"})) return c.verb({Do::Add, Do::Remove, Do::On, Do::Off, Do::Want, Do::Record}), go("record.metronome", "", "Encender o apagar el metrónomo");
    if (c.t[0].verb == Do::Stop && c.verb({Do::Record})) return c.done(), go("transport.stop", "", "Dejar de grabar");
    if (c.verb({Do::Record}) || (c.verb({Do::Sing}) && c.any({"encima", "por encima", "sobre"}) && c.verb({Do::Want}))) {   // "quiero rapear encima de esto"
        startProject();
        Strs ids;
        const std::vector<Hit> found = hits(c);
        if (c.any({"otra voz", "una voz", "otra pista", "una pista"}) || (lead().empty() && std::all_of(found.begin(), found.end(), [](const Hit& h) { return h.all || h.missing(); }))) {
            step("track.create_vocal", "Voz", "Crear una pista de voz");
            step("record.arm", "", "Prepararla para grabar");
            step("record.toggle", "", "Empezar a grabar (otra vez, para parar)");
            act(Act::Kind::Other, {"@ultima"});
            return true;
        }
        if (!targets(c, ids, Aim::Voice, false)) return true;
        c.any({"otra toma", "toma", "otra vez", "de nuevo", "encima", "por encima"});
        select(ids[0]);
        step("record.arm", "", "Preparar " + name(ids[0]) + " para grabar");
        step("record.toggle", "", "Empezar a grabar (otra vez, para parar)");
        act(Act::Kind::Other, ids);
        return true;
    }
    if (c.verb({Do::Sing}) && c.verb({Do::Want}) && c.size() <= 3) return ask("¿Grabamos tu voz, o te hago antes una base?", {{"Grabar mi voz", "quiero grabar mi voz"}, {"Hacer una base", "hazme una instrumental"}}), true;   // "quiero rapear"
    if (c.any({"bucle", "loop"}) && c.size() <= 5) return c.verb({Do::Add, Do::Remove, Do::On, Do::Off}), go("transport.loop", "", "Encender o apagar el bucle");
    if (play || (c.size() <= 3 && (c.verb({Do::Hear}) || (c.verb({Do::Add}) && (c.first(Kind::All) || c.size() == 1 || c.has("musica"))))) || (c.verb({Do::Hear}) && c.first(Kind::All) && c.size() <= 4)) {
        const std::vector<Hit> found = hits(c);
        c.first(Kind::All);
        return found.empty() || found[0].all || !found[0].ids.empty() ? go("transport.play", "", "Reproducir") : false;
    }
    if ((c.verb({Do::Stop}) || (c.verb({Do::Cut}) && c.has("musica"))) && c.size() <= 4) return c.done(), go("transport.stop", "", "Parar");
    return false;
}

// ----------------------------------------------------------------------------------------------------------------- Pistas

bool Reader::tracks(Clause& c) {
    const bool pista = c.any({"pista", "pistas", "canal", "track", "tracks"});
    const std::vector<Hit> found = hits(c);
    // Crear
    if (pista && (c.verb({Do::Make, Do::Add, Do::Want}) || c.t[0].w == "otra" || c.any({"una pista nueva", "pista nueva"})) && !c.first(Kind::Style) && !c.first(Kind::Fx) && !c.first(Kind::Chain) && !c.verb({Do::Up, Do::Down})) {
        startProject();
        std::string title;
        if (const Token* t = c.first(Kind::Title)) title = t->val, c.any({"llamada", "llamado", "que se llame", "con el nombre", "de nombre"});
        const Token* n = c.first(Kind::Number);
        const int count = n ? std::clamp(int(n->num), 1, 8) : 1;
        TrackRole role = TrackRole::Other;
        for (const Token& x : c.t)
            if (x.kind == Kind::Track && role == TrackRole::Other) role = guessRoleFromName(x.w);
        if (c.verb({Do::Record}) && role == TrackRole::Other) role = TrackRole::LeadVocal;
        const bool voice = isVocalRole(role);
        static const std::map<TrackRole, const char*> called = {{TrackRole::LeadVocal, "Voz"}, {TrackRole::SecondVocal, "Segunda voz"}, {TrackRole::Doubles, "Dobles"}, {TrackRole::Harmonies, "Coros"}, {TrackRole::Adlibs, "Adlibs"}, {TrackRole::Instrumental, "Beat"}, {TrackRole::Drums, "Batería"}, {TrackRole::Bass, "Bajo"}, {TrackRole::Ambience, "Ambiente"}};
        if (title.empty() && called.count(role)) title = called.at(role);
        c.any({"otra", "nueva", "nuevas", "vacia", "de audio", "audio", "para", "proyecto"});
        for (int i = 0; i < count; ++i) {
            const std::string t = count > 1 && !title.empty() ? title + (i ? " " + std::to_string(i + 1) : "") : title;
            step(voice ? "track.create_vocal" : "track.create", t, (voice ? "Crear una pista de voz" : "Crear una pista de audio") + (t.empty() ? std::string() : ": " + inQuotes(t)));
        }
        sel_ = "@ultima";
        tracks_.push_back({"@ultima", title.empty() ? "Pista nueva" : title, role, false, false, false, false, 0.f, 0.f, {}});
        act(Act::Kind::Other, {"@ultima"});
        return true;
    }
    if (c.has("bus") && c.verb({Do::Make, Do::Add})) {
        if (!needProject()) return true;
        const std::string kind = c.first(Kind::Fx, "reverb") ? "reverb" : c.first(Kind::Fx, "delay") ? "delay" : "vacio";
        step("bus.create", kind, "Crear un bus" + (kind == "vacio" ? std::string() : " de " + fxName(kind)));
        act(Act::Kind::Other);
        return true;
    }
    // Llamarla de otra manera
    if ((c.verb({Do::Name}) || c.any({"el nombre", "de nombre", "nombre"})) && !found.empty() && !found[0].all && !c.verb({Do::Make})) {
        size_t from = c.size();
        std::string id;
        if (!found[0].ids.empty()) id = found[0].ids[0], from = found[0].to;
        if (const Token* t = c.first(Kind::Title); t && !id.empty()) {   // "ponle de nombre Final al beat"
            const std::string title = t->val;
            c.see(0, c.size());
            select(id);
            step("track.rename", title, name(id) + " pasa a llamarse " + inQuotes(title));
            act(Act::Kind::Other, {id});
            return true;
        }
        for (const char* p : {"se llama", "el nombre de", "como", "a"})
            if (const size_t k = c.find(p); k < c.size() && k >= from) {
                from = k + size_t(std::count(p, p + std::string(p).size(), ' ')) + 1;
                break;
            }
        if (id.empty()) return missing(c, found[0].noun);
        if (from >= c.size()) return ask("¿Cómo la llamo? Por ejemplo: «llama a " + track(id)->name + " Final»."), true;
        const std::string t = said(c.t[from].at, c.t.back().end);
        c.see(0, c.size());
        select(id);
        step("track.rename", t, name(id) + " pasa a llamarse " + inQuotes(t));
        act(Act::Kind::Other, {id});
        return true;
    }
    if (found.empty() || found[0].all) return false;
    if ((c.verb({Do::Duplicate}) || c.has("copia de")) && !c.first(Kind::Section) && !c.first(Kind::AnyFx)) {
        if (found[0].missing()) return missing(c, found[0].noun);
        c.any({"otra pista", "en otra pista", "otra"});
        for (const std::string& id : found[0].ids) select(id), step("track.duplicate", "", "Duplicar la pista " + name(id));
        ProducerTrack copy = *track(found[0].ids.back());   // lo que se diga ahora es de la copia, que queda elegida
        copy.id = sel_ = "@copia";
        tracks_.push_back(copy);
        act(Act::Kind::Other, {"@copia"});
        return true;
    }
    const bool erase = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Remove && (x.w.rfind("borr", 0) == 0 || x.w.rfind("elimin", 0) == 0 || x.w.rfind("suprim", 0) == 0); });
    if ((c.verb({Do::Remove}) && (erase || pista)) && !c.first(Kind::Tone) && !c.first(Kind::Fx) && !c.first(Kind::AnyFx) && !c.first(Kind::Section) && !c.any({"silencio", "silencios", "ruido", "mute", "solo", "respiraciones", "volumen"}) && !amount(c).has) {
        Strs gone;
        for (const Hit& h : found) {
            if (h.missing()) return missing(c, h.noun);
            for (const std::string& id : h.ids)
                if (std::find(gone.begin(), gone.end(), id) == gone.end()) gone.push_back(id);
        }
        if (c.any({"que no me gustan", "que no me gusta", "que sobran", "que sobra", "que no valen"})) {
            const std::string n = track(found[0].ids[0])->name;
            c.done();
            return ask("¿Borro la pista " + inQuotes(n) + " entera, o eliges tú los trozos en la línea de tiempo?", {{"Borrarla entera", "borra la pista " + n}, {"Solo silenciarla", "silencia " + n}}), true;
        }
        for (const std::string& id : gone) select(id), step("track.delete", "", "Borrar la pista " + name(id) + " (se puede deshacer)");
        act(Act::Kind::Other, gone);
        return true;
    }
    return false;
}

// ------------------------------------------------------------------------------------------------------------------ Clips

bool Reader::clips(Clause& c) {
    const bool clip = c.any({"clip", "clips", "trozo", "trozos", "audio", "audios", "esto", "este", "sample", "samples"}), hitsWord = c.any({"golpes", "golpe", "por golpes", "transitorios", "transitorio"});
    const std::vector<Hit> found = hits(c);
    const bool noun = std::any_of(found.begin(), found.end(), [](const Hit& h) { return !h.all; });
    if (c.first(Kind::Fx) || c.first(Kind::Section)) return false;
    std::string command, arg, text;
    const auto is = [&](const char* k, const std::string& a, const std::string& t) { command = k, arg = a, text = t; };
    const Token* n = c.first(Kind::Number);
    const bool tempo = c.any({"tempo", "al tempo", "bpm", "la cuadricula", "la rejilla", "el compas"});
    if (c.verb({Do::Quantize}) && i_ > 0 && !r_.plan.steps.empty() && r_.plan.steps.back().command == "edit.split_transients") {   // "divide el beat por golpes y cuantízalo"
        r_.plan.steps.back().arg = "cuantizar";
        r_.plan.steps.back().text += " y ponerlos a tiempo";
        return true;
    }
    if (c.verb({Do::Slice}) || (hitsWord && c.verb({Do::Cut, Do::Split})) || (c.verb({Do::Quantize}) && (noun || clip))) {
        const bool q = c.verb({Do::Quantize}) || c.any({"a tiempo", "a la rejilla"});
        is("edit.split_transients", q ? "cuantizar" : "", q ? "Cortar {} en cada golpe y ponerlos a tiempo" : "Cortar {} en cada golpe");
    } else if ((c.verb({Do::Reverse}) && (noun || clip)) || (c.any({"al reves", "del reves", "la vuelta"}) && (noun || clip || c.verb({Do::Add, Do::Make})))) {
        is("clip.reverse", "", "Poner {} al revés");
    } else if ((c.verb({Do::Align, Do::Stretch}) || c.verb({Do::Add})) && tempo && c.any({"tempo", "al tempo", "la cuadricula", "la rejilla"}) && (noun || clip) && !n) {
        const bool song = c.any({"la cancion al tempo", "el proyecto al tempo", "el tempo del", "al tempo del", "al tempo de la voz"});
        is(song ? "clip.adopt_tempo" : "clip.fit_tempo", "", song ? "Poner la canción al tempo de {}" : "Ajustar {} al tempo de la canción");
    } else if ((c.any({"al doble de velocidad", "el doble de rapido", "a la mitad de velocidad", "la mitad de rapido", "el doble de lento"}) || c.verb({Do::Stretch, Do::Faster, Do::Slower})) && (noun || clip)) {
        const bool slow = c.any({"a la mitad de velocidad", "la mitad de rapido", "el doble de lento", "mas largo", "mas lento"}) || c.verb({Do::Slower});
        const double pct = n ? (slow ? 100 - std::min(75.0, n->num) : 100 + n->num) : c.any({"doble", "mitad"}) ? (slow ? 50 : 200) : slow || c.verb({Do::Stretch}) ? 90 : 110;
        c.any({"%", "por ciento"});
        is("clip.stretch", number(pct), "Que {} vaya al " + number(pct) + " % de velocidad, sin cambiar el tono");
    } else if (c.verb({Do::Join}) && clip) {
        is("clip.consolidate", "", "Unir los clips de {} en uno");
    } else if (noun && ((c.any({"hasta el final", "hasta el fin"}) && c.verb({Do::Repeat, Do::Lengthen, Do::Stretch, Do::Add, Do::Go, Do::Other, Do::Finish})) || (c.verb({Do::Lengthen}) && !n) || c.any({"acaba antes", "termina antes", "no llega al final"}))) {   // "el beat se acaba antes que la voz"
        if (found[0].missing()) return missing(c, found[0].noun);
        const std::string id = found[0].ids[0];
        c.any({"antes que", "antes de", "se"}), c.verb({Do::Finish});
        if (found[0].ids.size() > 1 && !ctx_.beat.empty()) {   // la instrumental de SURGE no se copia: se hace más larga
            step("beat.create", "más larga", "Hacer la instrumental más larga");
            act(Act::Kind::Music, {}, 0, "beat.create");
            return true;
        }
        select(id);
        step("track.fill", "", "Repetir " + name(id) + " hasta el final de la canción");
        act(Act::Kind::Other, {id});
        return true;
    } else if ((c.verb({Do::Repeat, Do::Duplicate}) && clip) || (c.verb({Do::Repeat}) && noun) || (c.has("veces") && c.verb({Do::Repeat, Do::Add}))) {
        const bool plays = !c.verb({Do::Repeat});   // "pon el beat 4 veces": que suene cuatro en total
        const int times = n ? std::clamp(int(n->num) - plays, 1, 64) : 1;
        c.any({"veces", "vez", "otra vez"});
        is("clip.repeat", std::to_string(times), "Repetir {}" + (times > 1 ? " " + std::to_string(times) + " veces" : std::string()));
    } else if (c.has("normaliza") || c.has("normalizar") || c.has("normalizalo")) {
        is("clip.normalize", "", "Subir {} hasta que su pico quede a -1 dB");
    } else if (double at = -1; c.verb({Do::Cut, Do::Slice}) && (c.any({"aqui", "en el cursor", "donde esta el cursor"}) || moment(c, at))) {
        if (!needProject()) return true;
        if (at >= 0) step("transport.seek", number(at), "Ir al " + clock(at));
        for (const Hit& h : found)
            if (!h.all && !h.missing()) select(h.ids[0]), step("track.select_clips", "", "Elegir sus clips");
        step("clip.split", "", at >= 0 ? "Cortar ahí" : "Cortar en el cursor");
        act(Act::Kind::Other);
        return true;
    } else if (noun && c.any({"otro tempo", "distinto tempo", "tempo distinto", "otra velocidad"})) {
        const std::string who = found[0].missing() ? "" : track(found[0].ids[0])->name;
        if (who.empty()) return missing(c, found[0].noun);
        c.done();
        return ask("¿Quién se ajusta a quién?", {{inQuotes(who) + " a la canción", "ajusta " + who + " al tempo"}, {"La canción a " + inQuotes(who), "pon la canción al tempo de " + who}}), true;
    } else if (double to = -1; noun && c.any({"en el segundo", "en el minuto", "en el", "al segundo", "al minuto", "al", "en", "a los"}) && c.verb({Do::Move, Do::Go, Do::Add, Do::Begin, Do::Leave}) && moment(c, to)) {   // "mueve los coros al segundo 40"
        c.any({"que", "pista"});
        is("clip.move", "a " + number(to) + " s", "Que {} empiece en " + clock(to));
    } else if (noun && n && n->num >= 1 && c.any({"al compas", "en el compas"}) && c.verb({Do::Move, Do::Go, Do::Add, Do::Begin, Do::Leave})) {
        c.any({"que", "pista"});
        is("clip.move", "a " + number(n->num - 1) + " compases", "Que {} empiece en el compás " + number(n->num));
    } else if ((noun || clip) && (c.verb({Do::Move, Do::Go}) || ((c.any({"mas tarde", "mas pronto"}) || (c.has("antes") && !c.any({"antes de", "antes del", "antes que"}))) && (c.verb({Do::Begin, Do::Sound, Do::Want, Do::Add}) || c.has("entre")))) && !c.any({"izquierda", "derecha", "centro", "lados"})) {   // "retrasa los coros 20 ms"
        const bool later = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.w.rfind("retras", 0) == 0 || x.w.rfind("atras", 0) == 0; }) || c.any({"mas tarde", "adelante", "despues"});
        const bool sooner = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.w.rfind("adelant", 0) == 0 && x.w != "adelante"; }) || c.any({"antes", "atras", "mas pronto"});
        const char* unit = c.any({"ms", "milisegundo", "milisegundos"}) ? "ms" : c.any({"compas", "compases"}) ? "compases" : c.any({"tiempo", "tiempos", "golpe", "golpes"}) ? "tiempos" : c.any({"segundo", "segundos"}) ? "s" : "";
        if (!later && !sooner && !*unit) return false;
        const double much = n ? std::fabs(n->num) : *unit == 'c' || *unit == 't' ? 1 : *unit == 's' ? (c.has("medio") ? 0.5 : 1) : 30;
        c.any({"un", "una", "medio", "un poco", "poco", "mas"});
        const std::string u = *unit ? unit : "ms", shown = spoken(much) + " " + (u == "s" ? "segundos" : much == 1 && u == "compases" ? "compás" : much == 1 && u == "tiempos" ? "tiempo" : u);
        is("clip.move", number(sooner ? -much : much) + " " + u, std::string(sooner ? "Adelantar" : "Retrasar") + " {} " + shown);
    } else if (c.has("analiza") && clip && !noun) {
        step("audio.analyze", "", "Medir el clip elegido: volumen y picos");
        act(Act::Kind::Other);
        return true;
    } else {
        return false;
    }
    if (!needProject()) return true;
    Strs ids;
    const auto fill = [&](const std::string& who) { return std::string(text).replace(text.find("{}"), 2, who); };
    if (noun || (ctx_.clip.empty() && !about_.empty())) {
        if (!targets(c, ids, Aim::Any, false)) return true;
        if (ids.size() > 1 && (command == "clip.repeat" || command == "clip.move")) {   // todas a la vez, sin que pierdan su sitio entre ellas
            std::string all, names;
            for (const std::string& id : ids) all += (all.empty() ? "" : "|") + id, names += (names.empty() ? "" : ", ") + name(id);
            step("track.select_clips", all, "Elegir sus clips");
            step(command, arg, fill(ids.size() > 3 ? "la música (" + std::to_string(ids.size()) + " pistas)" : names));
            act(Act::Kind::Other, ids);
            return true;
        }
        for (const std::string& id : ids) {
            select(id);
            if (command != "edit.split_transients") step("track.select_clips", "", "Elegir sus clips");
            step(command, arg, fill(name(id)));
        }
        act(Act::Kind::Other, ids);
        return true;
    }
    if (ctx_.clip.empty() && command == "edit.split_transients" && track(ctx_.selectedTrack)) ids = {ctx_.selectedTrack}, select(ids[0]);
    else if (ctx_.clip.empty()) return ask("¿De qué pista? O elige antes el clip en la línea de tiempo.", which(c, {})), true;
    step(command, arg, fill(ids.empty() ? "el clip " + inQuotes(ctx_.clip) : name(ids[0])));
    act(Act::Kind::Other, ids);
    return true;
}

// ------------------------------------------------------------------------------------------- Guardar, exportar, abrir y separar

bool Reader::files(Clause& c) {
    const Token* x = c.first(Kind::Format);
    const auto simple = [&](const char* command, const std::string& arg, const std::string& text) {
        step(command, arg, text);
        act(Act::Kind::Other);
        return true;
    };
    // Plantillas y proyectos
    const bool fresh = c.any({"nuevo", "nueva"}) || c.verb({Do::Begin, Do::Make}), project = c.any({"proyecto", "sesion"});
    if (c.has("plantilla") || (project && fresh && !c.any({"pista", "pistas", "copia"}))) {
        const char* kind = c.first(Kind::Platform, "podcast") ? "podcast" : c.any({"stems", "pistas separadas"}) ? "stems" : c.any({"desde cero", "componer", "hacer un beat", "producir"}) ? "beat" : c.any({"voz", "cantar", "grabar", "rap", "beat", "voces"}) ? "voz" : c.first(Kind::Track, "beat") ? "beat" : "";
        c.done();
        static const std::map<std::string, const char*> text = {{"podcast", "Empezar un podcast o una locución"}, {"stems", "Empezar una mezcla de pistas separadas"}, {"beat", "Empezar un beat desde cero"}, {"voz", "Empezar a grabar voz sobre un beat"}};
        if (*kind) return simple("project.template", kind, text.at(kind));
        if (!c.has("plantilla")) return simple("project.new", "", "Canción nueva");
        return ask("¿Qué plantilla?", {{"Voz sobre un beat", "plantilla de voz"}, {"Beat desde cero", "plantilla de beat desde cero"}, {"Mezclar pistas", "plantilla de stems"}, {"Podcast", "plantilla de podcast"}}), true;
    }
    if (c.any({"de 0", "desde 0", "otra cancion", "cancion nueva"}) || (c.verb({Do::Remove}) && c.any({"todo", "la cancion", "el proyecto", "el tema"}) && !c.first(Kind::Fx) && !c.first(Kind::AnyFx) && c.size() <= 3)) {
        c.done();
        return ask("¿Empezamos otra canción? La de ahora se queda guardada si la guardas antes.", {{"Canción nueva", "proyecto nuevo"}, {"Guardar esta", "guarda la canción"}}), true;
    }
    if (c.verb({Do::Open}) && c.any({"ultimo", "ultima", "lo ultimo"}) && !c.any({"pista"})) return c.first(Kind::All), simple("project.open", "ultimo", "Abrir la última canción");
    if (project && c.verb({Do::Open})) return simple("project.open", "", "Abrir una canción");
    if (c.verb({Do::Save}) && c.any({"con otro nombre", "con un nombre nuevo"})) return c.done(), ask("¿Con qué nombre? Por ejemplo: «guárdala como Verano»."), true;
    if (const size_t as = c.find("como"); as + 1 < c.size() && c.verb({Do::Save}) && !c.any({"como esta", "como estaba", "como quedo", "como quede"})) {
        if (!needProject()) return true;
        const std::string title = said(c.t[as + 1].at, c.t.back().end);
        c.see(0, c.size());
        return simple("project.save_as", title, "Guardarla con otro nombre: " + inQuotes(title));
    }
    if (c.verb({Do::Close}) && c.size() == 1) return ask("¿Cierro la canción?", {{"Sí, ciérrala", "cierra el proyecto"}, {"No", "no"}}), true;
    if (project && c.verb({Do::Close})) return simple("project.close", "", "Cerrar la canción");
    if (x && x->val == "midi") {
        if (!needProject()) return true;
        return c.verb({Do::Export, Do::Save, Do::Take}) ? simple("midi.export", "", "Guardar las notas en un archivo MIDI") : simple("midi.import", "", "Traer un archivo MIDI (te pedirá cuál)");
    }
    // Traer audio, separar lo que viene junto
    if (c.verb({Do::Import}) || (c.verb({Do::Add, Do::Open}) && c.any({"un audio", "un archivo", "archivos", "un mp3", "un wav", "un sample"}))) {
        startProject();
        c.done();
        return simple("clip.import", "", "Traer audio (te pedirá los archivos)");
    }
    if (((c.verb({Do::Split}) && !c.any({"izquierda", "derecha", "a los lados", "lados"})) || (c.any({"acapella", "a capella"}) && c.verb({Do::Take, Do::Make, Do::Want, Do::Remove})) || (c.verb({Do::Take, Do::Remove}) && (group("voz").empty() || c.first(Kind::Track, "beat")) && c.any({"la voz del beat", "la voz de la cancion", "la voz a la cancion", "la voz al beat"}))) && !c.has("clip")) {
        c.done();
        if (ctx_.web) return say("Separar una canción en pistas solo se puede en el programa de Windows."), true;
        return simple("view.stems", "", "Abrir «Separar pistas»: voz, batería, bajo y lo demás");
    }
    if (c.any({"de youtube", "de tiktok", "de instagram", "de soundcloud", "de un video", "del video"}) && c.verb({Do::Export, Do::Down, Do::Take, Do::Add, Do::Want})) {   // "descárgame una canción de YouTube"
        c.done();
        if (ctx_.web) return say("Bajar audio de otras webs solo se puede en el programa de Windows: el navegador no deja."), true;
        return simple("media.links", "", "Abrir «Audio desde enlaces»: pega ahí el enlace");
    }
    // Publicar y mandar: no se conecta a ningún sitio
    const Token* p = c.first(Kind::Platform);
    const bool publish = c.verb({Do::Publish}) || (p && c.verb({Do::Up}) && std::none_of(c.t.begin(), c.t.end(), [](const Token& t) { return t.noun(); }) && !c.verb({Do::Master})), share = c.verb({Do::Share}) && (c.any({"movil", "whatsapp", "correo", "telefono", "amigo", "gente"}) || p) && !x;
    const bool file = c.any({"el archivo", "un archivo"}) && c.verb({Do::Want, Do::Add, Do::Make, Do::Take});   // "quiero el archivo para subirlo a DistroKid"
    if (publish || share || (file && p)) {
        if (!needProject()) return true;
        c.done();
        say("SURGE no se conecta a ninguna plataforma: te dejo el archivo listo y lo subes o lo mandas tú.");
        if (publish || file) goal(ctx_.masteringActive ? "master.auto" : "producer.auto", p ? p->val : "streaming");
        const bool best = publish || file || ctx_.web;
        step("render.export", best ? "wav" : "mp3", std::string("Exportar en ") + (best ? "WAV" : "MP3"));
        step("render.run", "", "Guardar el archivo y comprobarlo");
        act(Act::Kind::Other);
        return true;
    }
    const bool nouns = std::any_of(c.t.begin(), c.t.end(), [](const Token& t) { return t.noun(); });
    // "quiero bajarme la canción": ¿el archivo, o el volumen?
    if (c.verb({Do::Down}) && c.first(Kind::All) && !x && !nouns && !amount(c).has && std::any_of(c.t.begin(), c.t.end(), [](const Token& t) { return t.verb == Do::Down && (t.clitic == "me" || t.clitic == "mela" || t.clitic == "melo"); })) {
        c.done();
        return ask("¿Te guardo la canción en un archivo, o le bajo el volumen?", {{"Guardarla en MP3", ctx_.web ? "exporta en wav" : "exporta en mp3"}, {"Bajarle el volumen", "baja toda la mezcla 2 dB"}}), true;
    }
    const bool ex = c.verb({Do::Export}) || file || (c.has("stems") && c.verb({Do::Add, Do::Want, Do::Take, Do::Save, Do::Make})) || (x && x->val != "zip" && (c.verb({Do::Take, Do::Down, Do::Save, Do::Want, Do::Add, Do::Make, Do::Share, Do::Convert}) || !ownVerb(c)));
    const bool each = ex && c.any({"cada pista", "las pistas", "por separado", "stems", "pistas separadas", "pistas sueltas"});
    std::string part;
    if (ex && !each && c.first(Kind::Section)) {   // "exporta solo el estribillo"
        if (!needProject()) return true;
        if (part = sectionOf(c); part.empty()) return true;
        part = part.substr(0, part.find('|'));
        c.any({"solo", "solamente"});
        step("section.loop", part, "Marcar " + part);
    }
    Strs alone, hushed;
    const bool noVoice = c.any({"sin voz", "sin la voz", "sin voces", "sin las voces", "sin mi voz"}), single = c.any({"solo", "sola", "solos", "solas", "solamente"});
    if (ex && !each && nouns && (noVoice || (single && c.first(Kind::Track, "beat")))) {   // "expórtala sin voz", "solo la instrumental": callan las voces mientras se guarda
        for (const std::string& id : group("voces"))
            if (!track(id)->mute) hushed.push_back(id), select(id), step("track.mute", "on", "Silenciar " + name(id));
        hits(c);
    } else if (ex && !each && nouns && single) {   // "exporta solo la voz"
        if (!targets(c, alone, Aim::Any, false)) return true;
        for (const std::string& id : alone) select(id), step("track.solo", "on", "Que suene solo " + name(id));
    }
    if (ex && (!nouns || x || each || noVoice || single)) {
        if (!needProject()) return true;
        std::string f = x ? x->val : ctx_.web ? "wav" : "wav";
        static const std::map<std::string, const char*> text = {{"wav", "WAV"}, {"wav16", "WAV de 16 bits"}, {"wav32", "WAV de 32 bits"}, {"flac", "FLAC"}, {"flac16", "FLAC de 16 bits"}, {"mp3", "MP3"}, {"mp3192", "MP3 de 192 kb/s"}};
        for (const Token& t : c.t)
            if (t.kind == Kind::Number) {
                if ((f == "wav" || f == "flac") && t.num == 16) f += "16", c.any({"16", "bits"});
                else if (f == "wav" && t.num == 32) f = "wav32", c.any({"32", "bits"});
                else if (f == "mp3" && t.num == 192) f = "mp3192", c.any({"192"});
                else c.any({"24", "320", "bits"});
            }
        c.any({"calidad", "alta calidad", "buena calidad", "kbps"});
        if (f.rfind("mp3", 0) == 0 && ctx_.web) return ask("En la web no se puede guardar en MP3: solo en el programa de Windows.", {{"Exportar en WAV", "exporta en wav"}, {"Exportar en FLAC", "exporta en flac"}}), true;
        step("render.export", f + (each ? " pistas" : part.empty() ? "" : " bucle"), std::string(each ? "Exportar cada pista en " : "Exportar en ") + (text.count(f) ? text.at(f) : f));
        step("render.run", "", each ? "Guardar los archivos y comprobarlos" : "Guardar el archivo y comprobarlo");
        for (const std::string& id : alone) select(id), step("track.solo", "off", "Volver a oír las demás");
        for (const std::string& id : hushed) select(id), step("track.mute", "off", "Volver a oír " + name(id));
        act(Act::Kind::Other);
        return true;
    }
    if (c.verb({Do::Save}) || (c.any({"copia", "revision", "version"}) && c.verb({Do::Make, Do::Save, Do::Add}) && !nouns)) {
        if (!needProject()) return true;
        c.any({"todo", "proyecto", "por si acaso", "cambios"}), c.first(Kind::All);
        if (x && x->val == "zip") return simple("project.download", "", "Guardar la canción con sus audios en un ZIP");
        if (c.any({"copia", "revision", "version", "por si acaso", "copia de seguridad"})) return simple("project.create_snapshot", "", "Guardar una copia de cómo está ahora");
        return simple("project.save", "", "Guardar");
    }
    return false;
}

// "abre el mezclador", "enséñame las letras", "¿dónde está el piano roll?"
bool Reader::windows(Clause& c) {
    const bool open = c.verb({Do::Open, Do::See}) || c.has("ventana") || c.has("donde") || (c.verb({Do::Go, Do::Want, Do::Add}) && c.size() <= 6) || c.size() <= 3;
    if (!open || c.verb({Do::Up, Do::Down, Do::Remove, Do::Close})) return false;
    if (c.any({"a la izquierda", "a la derecha", "a los lados"}) || (c.first(Kind::Fx) && !c.any({"surge tune", "afinador"}))) return false;
    size_t best = 0;
    const Window* w = nullptr;
    const char* called = "";
    for (const Window& x : windowList())
        for (const char* p : x.words)
            if (const size_t n = std::string(p).size(); n > best && c.find(p) < c.size()) best = n, w = &x, called = p;
    if (!w) return false;
    c.has(called);
    const bool explicitly = c.verb({Do::Open, Do::See}) || c.any({"ventana", "donde"});
    const std::string cmd = w->command;
    if (!explicitly && (cmd == "render.export" || cmd == "beat.create" || cmd == "view.master" || cmd == "view.fx_editor" || cmd == "view.stems")) return false;
    if (ctx_.web && (cmd == "view.stems" || cmd == "media.links")) return say("Eso solo está en el programa de Windows."), true;
    c.done();
    if (cmd == "view.fx_editor")
        for (const Hit& h : hits(c))
            if (!h.all && !h.missing()) select(h.ids[0]);
    step(w->command, "", std::string("Abrir ") + w->name);
    act(Act::Kind::Other);
    return true;
}

// --------------------------------------------------------------------------------------------------------------- Objetivos

void Reader::goal(const std::string& command, const std::string& preset) {
    step(command, preset, goalText(command, preset));
    act(Act::Kind::Master, {}, 0, command, preset);
}

// "déjala lista para Spotify", "que suene profesional", "mezcla la canción": de la canción entera.
bool Reader::goals(Clause& c) {
    const Token* p = c.first(Kind::Platform);
    std::string preset = p ? p->val : c.any({"la radio", "un disco", "a disco"}) ? "streaming" : "";
    std::vector<Hit> found = hits(c);
    const size_t named = size_t(std::count_if(found.begin(), found.end(), [](const Hit& h) { return !h.all; }));
    const auto run = [&](const std::string& command, const std::string& to) {
        if (!needProject()) return true;
        if (std::none_of(tracks_.begin(), tracks_.end(), [](const ProducerTrack& t) { return t.hasClips; }) && !tracks_.empty()) return ask("Todavía no hay nada grabado que mezclar.", {{"Importar audio", "importa un audio"}, {"Hacer una instrumental", "hazme una instrumental"}}), true;
        if (tracks_.empty()) return ask("La canción está vacía. ¿Por dónde empezamos?", starts()), true;
        c.done();
        if (!acts_.empty() && acts_.back().kind == Act::Kind::Master) {   // ya va en la misma petición: "...y que suene fuerte"
            if (!preset.empty()) {
                for (ProducerStep& s : r_.plan.steps)
                    if (s.command == acts_.back().what) s.arg = to, s.text = goalText(s.command, to);
                acts_.back().how = to;
            }
            return true;
        }
        goal(command, to);
        return true;
    };
    const bool loud = c.any({"duro", "cana", "maximo", "a tope", "fuerte", "alto"}) || c.first(Kind::Loud);
    if ((c.verb({Do::Master}) && !c.verb({Do::Mix, Do::Produce})) || (c.has("mastering") && !c.verb({Do::Remove, Do::Off, Do::Mix, Do::Produce})) || (c.any({"un master", "el master"}) && c.verb({Do::Make, Do::Change}))) {
        if (c.verb({Do::Remove})) return false;
        return run("master.auto", !preset.empty() ? preset : loud ? "loud" : c.first(Kind::Quiet) || c.any({"suave", "menos"}) ? "apple" : "streaming");
    }
    if (c.any({"mastering", "master"}) && c.verb({Do::Remove, Do::Off})) {
        if (!ctx_.masteringActive) return say("No hay ningún mastering que quitar."), true;
        step("master.remove", "", "Quitar el mastering");
        act(Act::Kind::Other);
        return true;
    }
    if (c.verb({Do::Mix, Do::Produce}) || (c.has("la mezcla") && c.verb({Do::Make, Do::Fix}))) {
        if (named == 1 && !c.verb({Do::Produce}) && !c.first(Kind::All)) return false;
        const bool only = c.any({"sin master", "sin mastering", "solo mezcla", "solo la mezcla"});
        return run("producer.auto", only ? "none" : !preset.empty() ? preset : c.any({"duro", "cana"}) ? "loud" : "streaming");
    }
    if (c.verb({Do::Clear, Do::Mask, Do::Clash}) || c.first(Kind::Compose) || c.first(Kind::Section)) return false;
    const bool together = named >= 2 && c.verb({Do::Hit, Do::Join}) && !c.any({"mas"});   // "haz que la voz y el beat peguen"
    if (named && !together) return false;
    const bool punch = c.verb({Do::Hit, Do::Boom}), hard = c.any({"duro", "dura"}) && (punch || !preset.empty() || c.verb({Do::Sound}));
    const bool tone = !hard && preset.empty() && !c.has("esto") && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Tone && x.val != "pegada="; });
    const bool louder = c.any({"mas fuerte", "mas alto", "mas alta", "mas volumen", "mas potente"}), weak = c.first(Kind::Quiet) && !c.has("mas") && !c.verb({Do::Want, Do::Add}) && (about_.empty() || c.first(Kind::All));
    const bool same = c.any({"demas canciones", "otras canciones", "las demas", "igual de fuerte", "mismo volumen", "las canciones de", "al nivel", "nivel de"});
    if (tone && !same) return false;
    if (c.verb({Do::Up, Do::Down})) {
        if (!c.any({"sin que distorsione", "sin que sature", "sin que se rompa", "sin distorsion"})) return false;   // "sube todo": el volumen de la mezcla
        return run("master.auto", "loud");
    }
    if (together) return run("producer.auto", "streaming");
    if (punch || hard || preset == "loud" || (loud && c.has("cana"))) return preset = "loud", run("producer.auto", "loud");
    if (louder || weak || same) {
        if (!(c.verb({Do::Sound, Do::Make, Do::Want, Do::Add}) || c.first(Kind::All) || same || weak)) return false;
        return run("producer.auto", preset.empty() ? "streaming" : preset);
    }
    const bool ready = c.any({"lista", "listo", "preparada", "preparado", "terminada", "terminado", "acabada", "acabado"}) || c.verb({Do::Ready, Do::Finish});
    const bool nice = c.first(Kind::Nice) || c.any({"estudio", "de estudio", "fina", "fino", "de escandalo", "cara", "mejor", "bien", "limpia", "limpio", "como dios manda", "la polla", "de verdad", "industria", "moderna", "moderno", "que suene como", "suene como"});
    const bool poor = c.first(Kind::Poor) || c.any({"de casa", "sin vida", "vacia"});
    const bool self = c.any({"hazlo todo", "tu todo", "hazlo tu", "encargate", "tu magia", "magia", "un repaso", "repaso", "retoque", "una pasada", "una vuelta", "lo que quieras", "lo que veas", "sorprendeme"}), dislike = c.verb({Do::Like}) && c.has("no");
    const bool wants = c.verb({Do::Make, Do::Want, Do::Add, Do::Leave, Do::Sound, Do::Fix, Do::Finish, Do::Ready, Do::Convert}) || c.has("que") || p;
    if ((ready || !preset.empty() || nice || c.verb({Do::Fix}) || self || poor || dislike) && (wants || self || poor || dislike)) {
        if (c.verb({Do::Fix}) && c.any({"letra", "tempo", "tono"})) return false;
        return run("producer.auto", preset.empty() ? "streaming" : preset);
    }
    return false;
}

// -------------------------------------------------------------------------------------------------------------- Preguntas

// Lo que se sabe sin escuchar: tempo, tono, pistas, partes, lo que se ha hecho, y qué es cada cosa.
bool Reader::silent(Clause& c) {
    const bool micro = c.any({"microfono", "micro"});
    if (!c.has("no") || (c.has("me") && !micro && !c.has("funciona")) || !(micro || c.any({"nada", "no suena", "no funciona", "no me funciona", "no hay sonido"})) || c.first(Kind::Track) || c.first(Kind::Fx) || !(c.verb({Do::Hear, Do::Sound}) || c.any({"funciona", "va", "sonido"}))) return false;
    c.done();
    if (!micro && ctx_.hasProject) {
        for (const ProducerTrack& t : tracks_)
            if (t.solo) return ask("Solo suena " + name(t.id) + ", porque está en solo.", {{"Que suene todo", "quita el solo de " + t.name}}), true;
        if (!tracks_.empty() && std::all_of(tracks_.begin(), tracks_.end(), [](const ProducerTrack& t) { return t.mute; })) return ask("Todas las pistas están en silencio.", {{"Que suene todo", "vuelve a activar todo"}}), true;
        if (ctx_.masterVolumeDb < -25) return ask("El volumen general está casi a cero (" + decibels(ctx_.masterVolumeDb) + ").", {{"Subirlo", "pon el volumen de la mezcla a 0"}}), true;
    }
    step("audio.devices", "", micro ? "Abrir «Audio y dispositivos» para elegir el micrófono" : "Abrir «Audio y dispositivos» para ver por dónde sale el sonido");
    act(Act::Kind::Other);
    return true;
}

bool Reader::facts(Clause& c) {
    const bool how = c.any({"que es", "que son", "para que sirve", "para que vale", "que hace", "que significa", "como funciona"});
    if (how)
        for (const Fact& f : factList())
            if (std::any_of(f.words.begin(), f.words.end(), [&](const char* w) { return c.has(w); })) {
                c.done();
                if (f.act.label.empty()) say(f.text);
                else say(f.text), r_.ask = Question{"", {f.act}};
                return true;
            }
    const auto says = [&](const std::string& t) {
        c.done();
        say(t);
        return true;
    };
    if (c.any({"has hecho", "has cambiado", "hiciste", "has tocado", "le has puesto", "has puesto"}) && (c.question || c.has("que"))) {
        std::string id, list;
        for (const Hit& h : hits(c))
            if (!h.all && !h.ids.empty()) id = h.ids[0];
        int n = 0;
        for (auto it = talk_.story_.rbegin(); it != talk_.story_.rend() && n < 6; ++it)
            if (id.empty() || it->first == id) list = "\n· " + it->second + list, ++n;
        return says(list.empty() ? "Todavía no he tocado nada" + (id.empty() ? std::string() : " en " + name(id)) + "." : "Esto es lo último que he hecho" + (id.empty() ? std::string() : " en " + name(id)) + ":" + list);
    }
    if (!(c.question || c.any({"que", "cual", "cuanto", "cuanta", "cuantas", "cuantos", "a cuanto", "a cuantos", "dime", "en que"}))) return false;
    if (!ctx_.hasProject) return false;
    const std::vector<Hit> found = hits(c);
    if (c.any({"cuantas partes", "que partes"}) && !ctx_.sections.empty()) {
        std::string list;
        for (const ProducerSection& s : ctx_.sections) list += (list.empty() ? "" : ", ") + s.name;
        return says("Tiene " + std::to_string(ctx_.sections.size()) + " partes: " + list + ".");
    }
    if (c.any({"cuantas voces", "que voces hay"})) {
        std::string list;
        const Strs all = group("voces");
        for (const std::string& id : all) list += (list.empty() ? "" : ", ") + track(id)->name;
        return says(all.empty() ? "Todavía no hay ninguna pista de voz." : std::to_string(all.size()) + (all.size() == 1 ? " pista de voz: " : " pistas de voz: ") + list + ".");
    }
    if (c.any({"cuantas pistas", "que pistas", "las pistas que hay"})) {
        std::string list;
        for (const ProducerTrack& t : tracks_) list += (list.empty() ? "" : ", ") + t.name;
        return says(tracks_.empty() ? "La canción no tiene pistas todavía." : "Hay " + std::to_string(tracks_.size()) + (tracks_.size() == 1 ? " pista: " : " pistas: ") + list + ".");
    }
    if ((c.any({"cuanto dura", "que dura", "cuanto dura la cancion", "duracion"})) && !c.first(Kind::Section) && ctx_.seconds > 0) return says("Dura " + clock(ctx_.seconds) + ".");
    if (c.any({"que efectos", "que tiene puesto", "que lleva"}) && !found.empty() && !found[0].all && !found[0].ids.empty()) {
        const ProducerTrack* t = track(found[0].ids[0]);
        if (!t->fx) return false;
        std::string list;
        for (const std::string& f : *t->fx) list += (list.empty() ? "" : ", ") + fxName(f);
        return says(list.empty() ? name(t->id) + " no tiene ningún efecto." : name(t->id) + " lleva: " + list + ".");
    }
    if (c.any({"a que volumen", "que volumen tiene", "a cuanto esta"}) && !found.empty() && !found[0].all && !found[0].ids.empty()) return says(name(found[0].ids[0]) + " está a " + decibels(double(track(found[0].ids[0])->volumeDb)) + ".");
    return false;
}

// "¿qué le falta?", "¿se entiende la voz?", "¿en qué tono está?": se contestan escuchando, no adivinando.
bool Reader::listen(Clause& c) {
    const std::string first = c.t[0].w, second = c.size() > 1 ? c.t[1].w : "";
    const std::vector<Hit> found = hits(c);
    if ((c.question || c.any({"dime si", "crees que"})) && (c.verb({Do::Detune, Do::Tune}) || c.any({"desafinado", "desafinada", "afinado", "afinada"})) && !c.t[0].order && !lead().empty()) {   // "¿estoy desafinado?"
        c.done();
        select(lead());
        step("vocal.analyze", "", "Escuchar " + name(lead()) + " y decirte cómo está: nivel, ruido, eses y tono");
        act(Act::Kind::Other, {lead()});
        return true;
    }
    if (c.first(Kind::Fx, "tune") && c.any({"suena", "se oye", "se escucha", "queda"}) && c.any({"raro", "mal", "fatal", "horrible", "feo"}) && !lead().empty()) {   // puede que vaya en otro tono
        c.done();
        select(lead());
        step("producer.listen", "pista", "Escuchar " + name(lead()) + " y decirte qué le pasa");
        act(Act::Kind::Other, {lead()});
        return true;
    }
    std::string topic = "todo", id;
    for (const Hit& h : found)
        if (!h.all && !h.ids.empty()) id = h.ids[0];
    const bool small = c.any({"en el movil", "en el telefono", "en el altavoz", "en los altavoces", "en mono", "en la tele", "en el portatil", "en el celular"});
    if (small && (c.any({"mal", "fatal", "raro", "horrible", "se pierde", "no"}) || c.question) && !c.verb({Do::Share, Do::Export})) {
        topic = "movil";
    } else {
        const bool what = first == "que" && (second == "tal" || second == "le" || second == "tono" || second == "tonalidad" || second == "tempo" || second == "bpm" || second == "volumen" || second == "opinas" || second == "harias" || second == "cambiarias" || second == "me" || second == "falla" || second == "problema" || second == "piensas" || second == "te" || second == "mejorarias" || (c.size() > 1 && (c.t[1].verb == Do::Lack || c.t[1].verb == Do::Tell || c.t[1].verb == Do::Make || c.t[1].verb == Do::Change || c.t[1].verb == Do::Fix)));
        const bool ask = what || c.any({"por que", "porque suena", "dime que", "dime si", "dime como", "dime en que", "a cuantos", "a cuanto", "a que bpm", "a que tempo", "a que velocidad", "que bpm", "que tempo", "cuantos bpm", "en que tono", "en que tonalidad", "en que nota", "como ves", "como lo ves", "como la ves", "como suena", "que te parece", "donde esta el fallo", "donde falla", "tu opinion", "como va", "como esta la", "como esta el", "como estan", "como ha quedado", "que tal", "crees que", "piensas que", "te parece", "cuantas partes", "esta bien asi", "esta bien el", "esta bien la", "estan bien", "o que", "cuanto le falta", "que me aconsejas", "que me recomiendas"});
        const bool faults = c.verb({Do::Search}) && c.any({"fallo", "fallos", "error", "errores", "problema", "problemas"}), breaks = c.question && c.verb({Do::Saturate});
        const bool check = faults || breaks || (c.verb({Do::Check}) && (c.first(Kind::All) || c.has("mezcla"))), hear = c.verb({Do::Hear}) && !c.any({"se oye", "se escucha", "se oiga", "se escuche", "que se", "no"}) && (c.first(Kind::All) || c.size() <= 2) && !c.any({"quiero", "desde", "sola", "solo"});
        if (!ask && !c.question && !check && !hear) return false;
        if (c.verb({Do::Up, Do::Down, Do::Add, Do::Remove, Do::Export, Do::Go, Do::Open, Do::Mute, Do::Align}) && !ask && !c.any({"se oye", "esta"})) return false;   // "¿me subes la voz?"
        if (c.verb({Do::Can}) && ownVerb(c) && !what) return false;
        if (ownVerb(c) && !ask && !check && !hear && !c.any({"esta", "estan", "suena", "tiene", "hay", "se"})) return false;
    }
    if (!needProject()) return true;
    if (topic == "todo") {
        if (c.any({"tono", "tonalidad", "clave", "nota", "escala"})) topic = "tono";
        else if (c.any({"bpm", "tempo", "velocidad"})) topic = "tempo";
        else if (c.verb({Do::Saturate}) || c.any({"distorsiona", "satura", "clipea", "saturando", "rota", "roto"})) topic = "recortes";
        else if (id.empty() && (c.any({"lufs", "volumen"}) || c.first(Kind::Quiet) || c.first(Kind::Loud))) topic = "volumen";
        else if (!id.empty()) topic = "pista";
    }
    c.done();
    if (!id.empty()) select(id);
    static const std::map<std::string, const char*> text = {{"todo", "Escuchar la canción entera y decirte cómo está"}, {"tono", "Escuchar en qué tono está"}, {"tempo", "Escuchar a qué tempo va"}, {"recortes", "Mirar si algo satura"}, {"volumen", "Medir lo fuerte que suena"}, {"movil", "Escuchar cómo sonaría en un altavoz pequeño"}};
    step("producer.listen", topic, topic == "pista" ? "Escuchar " + name(id) + " y decirte cómo está" : text.at(topic));
    act(Act::Kind::Other);
    return true;
}

// ---------------------------------------------------------------------------------------------- Lo que no hace, y la charla

bool Reader::cannot(Clause& c) {
    const auto no = [&](const std::string& text, std::vector<Option> o = {}) {
        c.done();
        ask(text, std::move(o));
        return true;
    };
    if (const Token* x = c.first(Kind::NoFx); x && !c.any({"que es", "que hace", "para que sirve"})) {
        if (x->val == "vocoder") return no("No tengo vocoder. Lo más parecido es el autotune a tope.", {{"Voz de robot", "ponle voz de robot a la voz"}});
        return no("No tengo " + x->w + ". Para que suene más ancho puedo hacer dobles o darle algo de reverb.", {{"Dobles a los lados", "ponle dobles a la voz"}, {"Un poco de reverb", "ponle un poco de reverb"}});
    }
    if (c.first(Kind::Compose, "chords") && ctx_.beat.empty() && (c.question || c.t[0].w == "que" || c.t[0].w == "cuales" || c.verb({Do::Tell, Do::Take, Do::Mark})) && !c.verb({Do::Make, Do::Add, Do::Want, Do::Change}))
        return no("Los acordes de un audio todavía no sé sacarlos. El tono y el tempo, sí.", {{"¿En qué tono está?", "en qué tono está"}, {"¿A qué tempo va?", "a qué tempo va"}});
    if (c.verb({Do::Write}) && (c.first(Kind::Track, "voz") || c.verb({Do::Sing}) || c.any({"lo que digo", "lo que dice"})))
        return no("Todavía no sé pasar a texto lo que cantas. La letra la puedes escribir tú, y la canción la sigue mientras suena.", {{"Abrir las letras", "abre las letras"}});
    if (c.verb({Do::Compare}) || c.any({"antes y despues", "el antes y el despues"}))
        return no("Para oír cómo estaba antes, deshaz y vuelve a rehacer: así comparas.", {{"Deshacer", "deshaz"}, {"Rehacer", "rehaz"}});
    if (c.any({"video", "videos", "videoclip", "portada", "foto", "imagen", "caratula", "logo", "subtitulos"}) && c.verb({Do::Make, Do::Add, Do::Want, Do::Fix, Do::Take, Do::Change}))
        return no("Solo trabajo con el sonido: ni vídeos ni portadas. La canción sí te la dejo lista.", {{"Mezclar y masterizar", "deja la canción lista"}});
    if ((c.verb({Do::Search}) && !c.any({"fallo", "fallos", "error", "errores", "problema", "problemas", "ruido", "mejor"})) || (c.any({"internet", "google"}) && c.verb({Do::Export, Do::Take, Do::Add, Do::Down, Do::Want, Do::Import})))
        return no("No busco nada en internet. Si tienes el enlace, pégamelo y lo abro en «Audio desde enlaces». Y si quieres una base, te la hago yo.", {{"Hazme una instrumental", "hazme una instrumental"}});
    if (c.any({"detector", "detecten", "detecte", "que es ia", "hecha con ia", "hecho con ia", "la ia"}) && c.any({"no", "sin que", "quita", "ocultar", "esconder", "que no"}))
        return no("Eso no lo hago. Al publicar una canción con una voz hecha por ordenador hay que decirlo: las plataformas lo preguntan.");
    if (c.any({"vinilo", "vinilos"}) && !c.verb({Do::Remove}) && !c.has("pista")) return no("El ruido de vinilo se toca en una pista, como un instrumento. O puedo darle un color antiguo a todo.", {{"Una pista de vinilo", "crea una pista de ruido de vinilo"}, {"Como una radio antigua", "que suene como una radio antigua"}, {"Más cálido", "más cuerpo en la mezcla"}});
    if (c.any({"automatiza", "automatizar", "automatizame", "automatizacion"})) {
        std::string who = "la voz";
        for (const Hit& h : hits(c))
            if (!h.all && !h.missing()) who = track(h.ids[0])->name;
        return no("Esa curva se dibuja a mano: el botón A de la pista. Por partes lo hago yo.", {{"Subirla en el estribillo", "sube " + who + " en el estribillo"}, {"Bajarla en la estrofa", "baja " + who + " en la estrofa"}});
    }
    if (c.any({"filtro", "filtros"}) && !c.verb({Do::Remove}) && !c.first(Kind::Tone) && !c.first(Kind::Section)) {
        std::string who = "la voz";
        for (const Hit& h : hits(c))
            if (!h.all && !h.missing()) who = track(h.ids[0])->name;
        return no("¿Qué filtro?", {{"Como por teléfono", "ponle efecto de teléfono a " + who}, {"Como debajo del agua", "ponle efecto submarino a " + who}});
    }
    // El eco del cuarto donde se grabó
    if (const Token* room = c.first(Kind::Place, "chico"); room && !c.verb({Do::Want, Do::Add, Do::Make, Do::Record}) && !c.first(Kind::Section) && (c.verb({Do::Hear, Do::Remove, Do::Sound}) || c.any({"tiene", "hay", "mucho", "mucha"})) && !c.any({"en un", "en una", "como en"}))
        return no("Ese eco está grabado con la voz y no se puede quitar del todo. Puedo callarlo entre frase y frase. Si la grabas otra vez, ponte más cerca del micro y con mantas o cortinas alrededor.", {{"Callarlo entre frases", "ponle una puerta de ruido a la voz"}});
    if (c.any({"colaboracion", "colabo", "feat", "featuring"}) && c.has("con")) return no("Una voz solo se puede usar con permiso de su dueño. Con la tuya, o con la de alguien que te lo dé por escrito, sí.", {{"Entrenar mi voz", "entrena mi voz"}, {"Mis voces", "abre mis voces"}});
    // La voz de otra persona: "ponme la voz de Shakira", "cambia mi voz por la de otro"
    if (const size_t k = std::min({c.find("la voz de"), c.find("voz de"), c.find("la de")}); k < c.size() && !c.first(Kind::Chain) && c.first(Kind::Track, "voz")) {
        size_t who = k + (c.t[k].w == "la" && c.t[k + 1].w == "voz" ? 3 : 2);
        while (who < c.size() && (c.t[who].w == "un" || c.t[who].w == "una" || c.t[who].w == "el" || c.t[who].w == "la")) ++who;
        const bool person = who < c.size() && c.t[who].verb == Do::None && (c.t[who].kind == Kind::None || c.t[who].w == "otra" || c.t[who].w == "otro" || c.t[who].w == "alguien");
        if (person && (c.verb({Do::Add, Do::Make, Do::Want, Do::Convert, Do::Change, Do::Duplicate, Do::Sing, Do::Train})))
            return no("Una voz solo se puede usar con permiso de su dueño. Con la tuya, o con la de alguien que te lo dé por escrito, sí.", {{"Entrenar mi voz", "entrena mi voz"}, {"Mis voces", "abre mis voces"}});
    }
    return false;
}

bool Reader::smallTalk(Clause& c) {
    const auto says = [&](const std::string& t) {
        c.done();
        if (r_.plan.reply.empty()) say(t);
        return true;
    };
    if ((c.verb({Do::Help}) && c.size() <= 2) || c.any({"ayuda", "que puedes hacer", "que sabes hacer", "que haces", "como funcionas", "que te puedo pedir", "que cosas haces"})) {
        says(producerHelp());
        r_.ask = Question{"", {{"Mezcla la canción", "mezcla la canción"}, {"Hazme una instrumental", "hazme una instrumental"}, {"Canción desde mi letra", "abre canción desde la letra"}}};
        return true;
    }
    if (c.any({"por donde empiezo", "como empiezo", "por donde empezamos", "no se que hacer", "no se por donde"})) {
        c.done();
        return ask("Depende de lo que tengas:", {{"Tengo una letra", "abre canción desde la letra"}, {"Quiero una base", "hazme una instrumental"}, {"Tengo un beat o una voz", "importa un audio"}, {"Ya está grabada", "mezcla la canción"}}), true;
    }
    if (c.any({"quien eres", "como te llamas", "eres una ia", "eres un robot"})) return says("Soy SURGE PRODUCER, el asistente de este programa. Entiendo lo que me pides y lo hago con sus propias herramientas, aquí en tu ordenador.");
    static const Set hello = {"hola", "buenas", "hey", "ey", "buenos", "dias", "tardes", "noches", "que", "tal", "como", "estas", "bro", "tio"}, thanks = {"gracias", "muchas", "mil", "crack", "maquina", "grande", "eres", "un", "una", "el", "mejor", "genio", "muy", "bien", "te", "quiero"};
    const auto all = [&](const Set& s) { return std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) { return s.count(x.w) > 0; }); };
    if (cl_.size() == 1 && all(hello) && c.any({"hola", "buenas", "hey", "ey", "buenos dias", "buenos"})) return says("¡Hola! Dime qué hacemos con la canción.");
    if (c.size() <= 6 && c.any({"gracias", "crack", "maquina", "genio", "eres el mejor", "te quiero"}) && all(thanks)) return cl_.size() == 1 ? says("A ti. ¿Qué más hacemos?") : (c.done(), true);
    if (c.any({"no entiendes", "no me entiendes", "no te enteras", "eres malo", "eres muy malo", "eres tonto", "inutil", "no sirves", "no vales", "no tienes ni idea"})) return says("Perdona. Dime la pista y qué le pasa, con tus palabras, y lo intento otra vez.");
    if (c.size() == 1 && c.t[0].verb == Do::Mute && c.t[0].clitic == "te") return says("Vale.");
    if (c.any({"derechos", "copyright", "autoria", "vender", "venderla", "monetizar", "monetizarla", "ganar dinero"}) || (c.any({"puedo", "podria"}) && (c.verb({Do::Publish}) || c.has("publicarla"))))
        return says("La música que hago no lleva grabaciones ni melodías de nadie: puedes publicarla. Un beat que traigas de fuera o la voz de otra persona necesitan su permiso. Y si canta una voz hecha por ordenador, al publicarla hay que decirlo.");
    if (cl_.size() == 1 && c.any({"cuanto cuesta", "es gratis", "que precio", "el precio", "chiste", "que tiempo hace", "que hora es", "futbol", "receta", "el tiempo", "politica"})) return says("De eso no sé: lo mío es tu canción.");
    return false;
}

std::vector<std::string> examples(const ProducerContext& c) {
    const bool full = std::any_of(c.tracks.begin(), c.tracks.end(), [](const ProducerTrack& t) { return t.hasClips; });
    const bool voice = std::any_of(c.tracks.begin(), c.tracks.end(), [](const ProducerTrack& t) { return t.hasClips && !t.instrument && isVocalRole(t.role); });
    std::vector<std::string> v;
    if (c.song) v = {"Cántala", "Otra toma del estribillo", "Más lenta y con piano", "Otra melodía para el estribillo", "La música más bajita"};
    else if (!c.beat.empty()) v = {"Más triste y sin piano", "Cambia solo la melodía", "Hazla más larga", "Crea una pista para grabar mi voz", "Déjala lista para Spotify"};
    else if (voice) v = {"Mezcla la canción", "Sube un poco la voz", "El beat tapa la voz", "Ponle eco a la voz", "Quita las respiraciones", "¿Qué tal suena?"};
    else if (full) v = {"¿En qué tono está?", "Crea una pista para grabar mi voz", "Más graves", "Déjala lista para Spotify"};
    else v = {"Hazme un trap triste a 140 con guitarra", "Quiero una canción con mi letra", "Quiero grabar mi voz", "Importa un audio", "Entrena mi voz"};
    if (full) v.push_back(c.web ? "Expórtala en WAV" : "Expórtala en MP3");
    v.push_back("¿Qué puedes hacer?");
    return v;
}

}  // namespace surge::lang

namespace surge {

std::string producerHelp() {
    return "Pídemelo como te salga, con faltas y todo:\n"
           "· Mezcla: «sube un poco la voz», «el beat tapa la voz», «ponle eco a los coros», «suena apagada».\n"
           "· Entero: «mezcla la canción», «déjala lista para Spotify», «expórtala en mp3».\n"
           "· Voz: «quita las respiraciones», «afina la voz», «cadena de voz de trap», «hazme unos coros».\n"
           "· Música: «hazme un trap triste a 140 con guitarra», «hazme una canción con esta letra: …», «más lenta».\n"
           "· Partes: «sube el estribillo», «repite la estrofa en bucle».\n"
           "Y puedes seguir: «un poco más», «lo mismo en los coros», «deshaz».";
}

}  // namespace surge
