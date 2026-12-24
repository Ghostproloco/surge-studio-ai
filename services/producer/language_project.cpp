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

// Verbos que cuentan cómo está, aunque su forma sirva también para mandar: "suena", "parece".
bool tellsOnly(Do d) { return d == Do::Sound || d == Do::Hear || d == Do::Other || d == Do::Life || d == Do::Begin || d == Do::Can || d == Do::Boom || d == Do::Harsh || d == Do::Annoy || d == Do::Sing || d == Do::Clear; }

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
        {{"compresor", "compresion", "comprimir"}, "El compresor baja lo que suena más fuerte, así la voz se oye igual de cerca todo el rato.", {"Ponérselo a la voz", "ponle compresor a la voz"}},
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
        {{"stems", "stem"}, "Los stems son las piezas de una canción por separado: voz, batería, bajo y lo demás.", {"Separar la canción", "abre separar pistas"}},
        {{"midi"}, "MIDI son las notas, no el sonido: puedes cambiar el instrumento y mover cada nota.", {"Crear una pista de piano", "crea una pista de piano"}},
        {{"808", "ochocientos ocho"}, "El 808 es el bajo del trap: grave, largo y con golpe. Se llama así por la caja de ritmos de la que salió.", {"Más 808", "más bajos"}},
        {{"limitador", "limiter"}, "El limitador pone un techo: nada pasa de ahí, y así la canción puede sonar fuerte sin romperse.", {"Masterizar", "masteriza la canción"}},
        {{"mezclar", "mezcla", "mix"}, "Mezclar es colocar cada pista: cuánto suena, de qué lado y con qué efectos, para que todo se oiga y nada se pise.", {"Mezclarla", "mezcla la canción"}},
        {{"adlibs", "adlib"}, "Los ad-libs son los gritos y palabras sueltas que se meten en los huecos: «yeah», «prr».", {"Crear su pista", "crea una pista de voz para los adlibs"}},
        {{"graves", "subgraves"}, "Los graves son lo que se siente en el pecho: el bombo y el 808. Con demasiados, la voz se tapa.", {"Más graves", "más graves"}},
        {{"agudos"}, "Los agudos son lo que brilla: platillos, eses y aire de la voz. Con demasiados, cansa.", {"Más brillo a la voz", "más brillo a la voz"}},
        {{"medios"}, "Los medios es donde está la voz y casi todo lo que se entiende de una canción.", {}},
        {{"puente"}, "El puente es la parte distinta que va antes del último estribillo, para que vuelva con más ganas.", {}},
        {{"drop"}, "El drop es el momento en que entra todo de golpe, después de una subida.", {}},
        {{"estribillo", "hook", "coro"}, "El estribillo es la parte que se repite y se queda. En América también se le llama coro.", {}},
        {{"bucle", "loop"}, "Un bucle es un trozo que se repite sin parar.", {"Repetir el estribillo en bucle", "pon el estribillo en bucle"}},
        {{"clip", "clips"}, "Un clip es cada bloque de sonido de la línea de tiempo. Se mueve, se corta y se copia.", {}},
        {{"automatizacion"}, "La automatización mueve un mando solo mientras suena la canción: sube la voz en el estribillo y la vuelve a bajar.", {"Subir la voz en el estribillo", "sube la voz en el estribillo"}},
        {{"latencia"}, "La latencia es lo que tarda tu voz en volver a los cascos cuando grabas.", {"Ajustes de audio", "abre los ajustes de audio"}},
        {{"wav"}, "WAV es el audio entero, sin comprimir: el que piden las distribuidoras.", {"Sacarla en WAV", "exporta en wav"}},
        {{"mp3"}, "MP3 pesa poco y suena casi igual: va bien para mandarla o llevarla en el móvil.", {"Sacarla en MP3", "exporta en mp3"}},
        {{"metronomo", "claqueta"}, "El metrónomo marca el tempo con un clic mientras grabas. No sale en la canción.", {"Encenderlo", "pon el metrónomo"}},
        {{"acorde", "acordes", "progresion"}, "Los acordes son varias notas a la vez: la base sobre la que se canta.", {"Hacer unos acordes", "hazme unos acordes"}},
        {{"plugin", "plugins", "vst", "vst3"}, "Un plugin es un efecto o un instrumento hecho por otros que se carga dentro del programa.", {}},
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
        if (c.any({"mas grande", "mas grandes", "grande", "grandes", "agranda", "agrandar", "agrandame", "se ve muy pequena", "se ve muy pequeno", "se ven muy pequenas", "se ve pequena", "se ven pequenas", "se ve enana", "no leo bien", "no se lee bien"})) return set("view.size", "+", "Hacer más grandes las letras y los botones");
        if (c.any({"mas pequena", "mas pequeno", "mas pequenas", "mas pequenos", "mas chica", "mas chicas", "mas chico", "mas chicos", "achica"})) return set("view.size", "-", "Hacer más pequeñas las letras y los botones");
    }
    return false;
}

// "mentira, sí me gustaba", "no, vuelve a ponerlo", "ponlo otra vez": lo último fue deshacer
bool Reader::regret(Clause& c) {
    // "quita el puente" "no, espera, ponlo otra vez"
    static const Set gone = {"section.delete", "section.halve", "song.cut", "time.cut", "time.erase", "edit.strip_silence", "song.trim_end", "song.trim_start", "clip.delete", "track.delete", "fx.remove", "take.delete"};
    const std::vector<ProducerStep>& just = pending_ ? talk_.steps_ : talk_.did_;
    if (!c.question && c.size() <= 6 && !just.empty() && gone.count(just.back().command) && hits(c).empty() && !c.first(Kind::Fx) && !c.first(Kind::Section) && !c.first(Kind::Number) && ((c.any({"otra vez", "de nuevo"}) && c.verb({Do::Add, Do::Back, Do::Leave})) || (c.verb({Do::Back}) && (c.verb({Do::Add}) || c.size() <= 2)) || c.any({"mejor dejalo", "mejor dejala", "mejor ponlo", "mejor ponla"}))) return c.done(), undoLast("Volver a poner lo que se acaba de quitar"), true;
    const bool back = talk_.undone_ && !pending_, no = !pending_ && !shelved_.empty();   // lo último fue deshacer, o decir que no a lo propuesto
    if ((!back && !no) || c.question || c.size() > 8 || !hits(c).empty() || c.first(Kind::Fx) || c.first(Kind::Tone) || c.first(Kind::Section) || c.first(Kind::Number)) return false;
    static const Set liked = {"si", "me", "gustaba", "gusta", "gusto", "mentira", "era", "es", "broma", "no", "mejor", "antes", "estaba", "bien", "ya", "que", "asi", "lo", "la", "arrepiento", "arrepenti", "pues", "pero", "mas", "con", "eso", "esto", "sonaba", "quedaba"};
    const bool likes = c.verb({Do::Like}) || c.any({"mentira", "me arrepiento", "me arrepenti", "mejor antes", "estaba mejor", "sonaba mejor", "mejor si"});
    const bool backs = !c.any({"mas", "menos"}) && ((c.any({"otra vez", "de nuevo", "como estaba", "como lo tenias", "como la tenias"}) && (c.verb({Do::Add, Do::Make, Do::Leave, Do::Back}) || c.size() <= 3)) || (c.verb({Do::Back}) && c.verb({Do::Add, Do::Make})) || (c.size() <= 3 && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.order && !x.clitic.empty() && (x.verb == Do::Add || x.verb == Do::Make || x.verb == Do::Back || x.verb == Do::Leave); })));
    // "bueno, sí, hazlo", "va, dale", después de haber dicho que no
    static const Set yes = {"bueno", "si", "va", "vale", "venga", "dale", "hazlo", "hazla", "hacelo", "ponlo", "ponla", "ponselo", "mejor", "pues", "ok", "okey", "al", "final", "anda", "que", "ya", "adelante", "claro"};
    const bool agrees = no && !acts_.size() && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return yes.count(x.w) > 0; }) && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.w == "si" || x.w == "dale" || x.w == "hazlo" || x.w == "hazla" || x.w == "hacelo" || x.w == "adelante" || x.w == "ponlo" || x.w == "ponla" || x.w == "va" || x.w == "venga"; });
    if (!agrees && !backs && !(likes && std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) { return liked.count(x.w) > 0 || x.kind == Kind::Filler; }))) return false;
    if (likes && !backs && next()) return c.see(0, c.size()), true;   // la siguiente dice qué hacer
    c.see(0, c.size());
    if (no && !shelvedSteps_.empty()) {   // otra vez lo mismo que se había propuesto
        r_.plan.steps = shelvedSteps_, acts_ = shelved_, closed_ = r_.plan.steps.size();
        return true;
    }
    if (!back) return false;
    step("history.redo", "", "Volver a poner lo que se acaba de quitar");
    return act(Act::Kind::Other), true;
}

bool Reader::history(Clause& c) {
    if (!c.question && c.size() <= 6 && !c.first(Kind::Number)) {
        const bool last = c.verb({Do::Remove, Do::Undo, Do::Back}) && c.any({"lo ultimo", "eso ultimo", "esto ultimo", "el ultimo cambio", "lo ultimo que hiciste", "lo ultimo que has hecho"}) && !c.any({"grabe", "grabado"});
        if (c.any({"era broma", "es broma", "era una broma", "de broma", "olvidalo", "me arrepiento", "me arrepenti"}) && c.size() <= 4 && hits(c).empty() && !lately().empty()) return c.done(), undoLast("Deshacer lo último"), true;
        const bool had = c.any({"como la tenia", "como lo tenia", "como la teniamos", "como lo teniamos", "como las tenia", "como los tenia", "asi no", "asi no me gusta"}) && !c.verb({Do::Make, Do::Up, Do::Down});
        size_t at = 0;   // "uy no no, devuélvete"
        while (at + 1 < c.size() && (c.t[at].w == "no" || c.t[at].w == "ay" || c.t[at].w == "uy")) ++at;
        if (at > 0 && at + 1 == c.size() && c.t[at].verb == Do::Back && c.t[at].order) return needProject() ? (c.done(), undoLast("Volver a como estaba"), true) : true;
        const bool goes = (c.size() <= 2 && c.t[0].verb == Do::Back && c.t[0].order && c.t[0].w.rfind("volv", 0) != 0 && c.t[0].w.rfind("vuelv", 0) != 0 && hits(c).empty()) || (c.size() == 1 && c.t[0].w.rfind("vuelve", 0) == 0);   // "regresa", "devuélvelo"
        if (last || had || goes) {
            if (!needProject()) return true;
            return c.done(), undoLast(last ? "Deshacer lo último" : "Volver a como estaba"), true;
        }
        // "quita lo de la voz": lo que se le hizo a ella. Si lo último fue a otra, ¿qué?
        if (c.verb({Do::Remove}) && c.any({"lo de", "lo del"}))
            if (const std::vector<Hit> f = hits(c); f.size() == 1 && !f[0].all && !f[0].missing() && !c.first(Kind::Fx) && !c.first(Kind::Tone)) {
                const std::string n = track(f[0].ids[0])->name;
                c.done();
                if (!lately().empty() && std::find(lately().back().ids.begin(), lately().back().ids.end(), f[0].ids[0]) != lately().back().ids.end()) return undoLast("Quitar lo último que le hice a " + inQuotes(n)), true;
                return ask("¿Qué quito de " + inQuotes(n) + "?", {{"Los efectos", "quita los efectos de " + n}, {"Que no suene", "silencia " + n}, {"Lo último que se ha hecho", "deshaz"}}), true;
            }
    }
    const bool twice = c.any({"veces", "vez"}) && c.first(Kind::Number);
    // "los coros están muy al frente, mándalos para atrás": más lejos, no deshacer
    if (const Token& x = c.t[0]; c.size() <= 4 && c.any({"para atras", "hacia atras", "atras"}) && x.order && (x.verb == Do::Share || x.verb == Do::Add || x.verb == Do::Go || x.verb == Do::Move || x.verb == Do::Leave) && (x.clitic == "los" || x.clitic == "las" || ((x.clitic == "la" || x.clitic == "lo") && (i_ > 0 || !about_.empty()))) && (!about_.empty() || (i_ > 0 && !acts_.empty() && acts_.back().kind == Act::Kind::Volume) || (!lately().empty() && !lately().back().ids.empty()))) {
        Strs ids = !about_.empty() ? about_ : !acts_.empty() ? acts_.back().ids : lately().back().ids;
        const bool did = i_ > 0 && !acts_.empty() && acts_.back().kind == Act::Kind::Volume && acts_.back().value < 0;   // ya se ha bajado por la queja de delante
        c.done();
        return did || ids.empty() || ids[0][0] == '@' ? true : (volume(ids, -2, false), true);
    }
    const bool back = c.any({"vuelve atras", "volver atras", "atras", "paso atras"}) && !c.first(Kind::Track) && (c.verb({Do::Back}) || c.size() <= 3 || (c.t[0].verb == Do::Add && c.size() <= 6 && (twice || c.has("para atras")) && c.t[0].clitic.empty()));
    if (c.any({"lo ultimo", "el ultimo cambio", "eso ultimo"}) && c.verb({Do::Like}) && c.has("no") && c.size() <= 6) return needProject() ? (c.done(), undoLast("Deshacer lo último"), true) : true;   // "lo último no me gusta"
    if (c.any({"recupera", "recuperar", "recuperame", "rescata"}) && c.any({"lo que borre", "lo que quite", "lo que perdi", "lo borrado", "lo que he borrado", "lo que tenia", "lo de antes"})) return c.done(), ask("Lo último se deshace de una vez, y en el historial eliges a qué momento volver.", {{"Deshacer lo último", "deshaz"}, {"Elegirlo en el historial", "abre el historial"}}), true;
    // "me gustaba más el primer beat que me hiciste", "tira para atrás dos veces"
    if (c.verb({Do::Like}) && c.has("mas") && c.any({"el primer", "el primero", "la primera", "el otro", "la otra", "el que hiciste", "el de antes", "la de antes"}) && !c.has("no")) {
        c.done();
        return ask("¿Vuelvo a como estaba antes? Lo último se deshace de una vez, y en el historial eliges a qué momento volver.", {{"Volver a lo de antes", "deshaz"}, {"Elegirlo en el historial", "abre el historial"}}), true;
    }
    if (std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.order && x.verb != Do::Back && x.verb != Do::Undo && x.verb != Do::Remove && x.verb != Do::Leave && x.verb != Do::Other; }) && hits(c).empty() && c.any({"equivocado", "equivoque", "equivoco", "confundido", "la he liado", "la cague", "la he cagado"})) return c.done(), next() || (undoLast("Deshacer lo último"), true);   // "me he equivocado, vuelve atrás"
    const bool mine = c.any({"lo que hiciste", "lo que has hecho", "lo ultimo que hiciste"}) && c.verb({Do::Back, Do::Remove, Do::Other});   // "regresa lo que hiciste"
    const bool earlier = c.any({"la de antes", "el de antes", "la anterior", "el anterior"}) && (c.verb({Do::Back, Do::Leave, Do::Want, Do::Add}) || c.has("mejor")) && hits(c).empty();   // "vuelve a la de antes"
    if (back) c.any({"la has liado", "lo has liado", "la liaste", "has liado", "liado", "la he liado"});   // "vuelve para atrás, que la has liado"
    if (c.verb({Do::Undo}) || back || mine || earlier) {
        const Token* n = c.first(Kind::Number);
        c.any({"eso", "lo ultimo", "ultimo", "ultima", "ultimos", "ultimas", "cambio", "cambios", "cosas", "todo", "lo de antes"});
        const int times = n ? std::clamp(int(n->num), 1, 10) : 1;
        if (!n && c.has("todo")) note("Deshago lo último. Para ir más atrás, repítelo o usa el historial.");
        if (pending_) return undoLast({}), true;   // lo propuesto aún no está hecho: basta con dejarlo
        for (int i = 0; i < times; ++i) step("history.undo", "", times > 1 ? "Deshacer (" + std::to_string(i + 1) + " de " + std::to_string(times) + ")" : "Deshacer lo último");
        act(Act::Kind::Other);
        return true;
    }
    if (!c.verb({Do::Redo}) || c.any({"melodia", "bateria", "mezcla"})) return false;
    step("history.redo", "", "Rehacer");
    act(Act::Kind::Other);
    return true;
}

// "no entiendo", "no lo pillo", "explícame", "¿qué significa eso?", "¿y eso qué es?": va de lo que se acaba de decir, no de la voz. Con lo que se nombró se
// explica; si había una pregunta, se repite de otra manera; y si no se ha hablado de nada, ejemplos.
bool Reader::explain(Clause& c) {
    if (cl_.size() > 2 || c.size() > 9) return false;
    static const Set idle = {"no", "nada", "eso", "esto", "que", "y", "es", "quiere", "decir", "quieres", "dices", "dijiste", "significa", "bien", "mejor", "otra", "vez", "facil", "sencillo", "palabras", "cristiano", "espanol", "de", "a", "en", "por", "como", "mas", "muy", "pero", "aun", "todavia", "refieres", "dicho", "has", "ultimo", "ultima", "asi", "porque", "haces", "lo", "la", "me", "te", "se", "yo", "tu", "ni", "papa", "jota", "perdon", "oye"};
    const auto own = [&](std::initializer_list<const char*> w) { return std::any_of(c.t.begin(), c.t.end(), [&](const Token& x) { return std::any_of(w.begin(), w.end(), [&](const char* k) { return x.w == k; }); }); };
    const bool lost = own({"no", "ni"}) && own({"entiendo", "entendi", "entendido", "pillo", "pille", "pillado", "capto", "capte", "cogi", "enterado", "entero"}), tell = c.t[0].verb == Do::Tell && c.t[0].w.rfind("explic", 0) == 0;
    const bool what = c.any({"que significa", "que quiere decir", "que quieres decir", "a que te refieres", "eso que es", "que es eso", "que es esto", "esto que es", "como asi", "que dices", "que has dicho", "que dijiste"}) || (c.size() == 1 && c.question && own({"que", "como", "eh"}));
    const bool why = own({"porque"}) || c.any({"por que"}) || (c.size() <= 4 && c.any({"para que"}) && c.t.back().w == "que");
    if (!lost && !tell && !what && !(why && c.size() <= 4)) return false;
    if (!std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) { return idle.count(x.w) > 0 || x.verb == Do::Tell || (lost && (x.verb == Do::Clear || x.w == "entendi" || x.w == "entero" || x.w == "pillo" || x.w == "pille" || x.w == "pillado" || x.w == "capto" || x.w == "capte" || x.w == "cogi" || x.w == "enterado")) || (x.kind == Kind::Filler && x.verb == Do::None); })) return false;
    const std::vector<Talk::Deed> did = talk_.deeds(ctx_);
    if (talk_.said_.empty() && did.empty() && (own({"nada", "esto"}) || !ctx_.hasProject)) return false;   // "no entiendo nada de esto": por dónde empezar
    c.done();
    // Lo último que se nombró y se sabe explicar.
    std::string said;
    for (const char k : producerNormalize(talk_.said_)) said += std::isalnum(static_cast<unsigned char>(k)) ? k : ' ';
    said = " " + said + " ";
    const Fact* fact = nullptr;
    size_t best = std::string::npos;
    for (const Fact& f : factList())
        for (const char* w : f.words)
            if (const size_t at = said.find(" " + std::string(w) + " "); at < best) best = at, fact = &f;
    if (talk_.question_ && !talk_.offered_.empty()) {
        std::string again = talk_.said_.substr(talk_.said_.rfind('\n') == std::string::npos ? 0 : talk_.said_.rfind('\n') + 1);
        if (fact && !lost) say(fact->text);
        topic_ = talk_.topic_, blank_ = talk_.blank_;
        return ask("Te preguntaba esto: " + again + " Toca uno de los botones, o dímelo con tus palabras.", talk_.offered_), true;
    }
    if (pending_) {   // con algo propuesto delante: qué es, y que aún no se ha hecho
        std::string list;
        for (const ProducerStep& t : talk_.steps_)
            if (t.command != "track.select" && t.command != "track.select_clips") list += "\n· " + t.text;
        return say("Lo que haría es esto:" + list + (fact ? "\n" + std::string(fact->text) : std::string()) + "\nDime «sí» y lo hago. Con un «no», no toco nada."), true;
    }
    if (fact) {
        say(fact->text);
        if (!fact->act.label.empty()) r_.ask = Question{"", {fact->act}};
        return true;
    }
    if (!did.empty()) {
        say("Lo último que he hecho en la canción es esto: " + did.back().text + ". Si no te gusta, se quita con «deshaz».");
        r_.ask = Question{"", {{"Deshacerlo", "deshaz"}, {"Escuchar cómo está", "escucha la canción"}}};
        return true;
    }
    std::vector<Option> o;
    for (const std::string& x : examples(ctx_))
        if (o.size() < 4) o.push_back({x, x});
    return ask("Dímelo como se lo dirías a alguien que está contigo en el estudio: qué quieres que cambie y de qué. Por ejemplo:", o), true;
}

// "déjala como al principio", "quita todo lo que has hecho", "quiero la versión original": todos los cambios del asistente. "Reinicia la mezcla", "empieza de
// cero la mezcla": fuera efectos y volúmenes. Nunca es ir al segundo 0.
bool Reader::undoAll(Clause& c) {
    if (c.question || (c.first(Kind::Number) && c.first(Kind::Number)->num != 0) || c.first(Kind::Time) || c.verb({Do::Play, Do::Hear, Do::Save, Do::Export, Do::Compare})) return false;
    const std::vector<Hit> found = hits(c);
    const bool noun = std::any_of(found.begin(), found.end(), [](const Hit& h) { return !h.all; });
    const bool mix = c.any({"la mezcla", "mezcla", "el mix"}), zero = c.any({"de cero", "desde cero", "de 0", "desde 0", "de nuevo", "otra vez"});
    if (!noun && (c.verb({Do::Reset}) || (mix && zero && c.verb({Do::Begin, Do::Make, Do::Back, Do::Undo, Do::Leave, Do::Add, Do::Want})) || (mix && c.verb({Do::Begin}) && c.verb({Do::Back})) || (mix && c.verb({Do::Remove}) && c.any({"toda", "entera", "la mezcla"}) && c.size() <= 4))) {
        if (!needProject()) return true;
        if (tracks_.empty()) return ask("La canción está vacía. ¿Por dónde empezamos?", starts()), true;
        c.done();
        step("mixer.reset", "", "Dejar la mezcla de cero: sin efectos ni mastering, y los volúmenes a 0 dB. Lo grabado no se toca");
        return act(Act::Kind::Other), unsure(), true;
    }
    const bool start = c.any({"como al principio", "como estaba al principio", "como estaban al principio", "como era al principio", "como estaba al inicio", "como al inicio", "como estaba antes de empezar", "como la traje", "como la grabe", "al estado original", "la original", "el original", "version original", "como la original"}) && !c.first(Kind::Section);
    const bool all = (c.verb({Do::Remove, Do::Undo, Do::Back}) || c.any({"fuera"})) && (c.any({"todo lo que has hecho", "todo lo que hiciste", "todo lo que has cambiado", "todo lo que has puesto", "todo lo que has tocado", "todo lo hecho", "todos los cambios", "todos tus cambios", "todos esos cambios", "los cambios que has hecho", "los cambios que hiciste", "tus cambios", "deshazlo todo", "deshaz todo", "todo lo tuyo"}) || (c.t[0].verb == Do::Undo && c.has("todo")));
    const bool plain = c.size() <= 5 && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::None; });   // "como estaba al principio"
    if (ctx_.mine <= 0 && !start && c.t[0].verb == Do::Undo && c.size() <= 2) return false;   // "deshaz todo", y no he hecho nada: lo último
    if (noun || !(start || all) || (start && !all && !plain && !c.verb({Do::Back, Do::Leave, Do::Want, Do::Add, Do::Make, Do::Undo, Do::Remove}))) return false;
    if (!needProject()) return true;
    c.done();
    if (ctx_.mine <= 0 && pending_) return undoLast({}), true;
    if (ctx_.mine <= 0) return ask("Yo no he cambiado nada en esta canción, así que no tengo nada que deshacer. ¿Deshago lo último que has hecho tú?", {{"Sí, deshazlo", "deshaz"}, {"Elegirlo en el historial", "abre el historial"}, {"No, déjalo así", "déjalo así"}}), true;
    step("producer.undo_all", "", ctx_.mine == 1 ? "Deshacer el único cambio que he hecho" : "Deshacer los " + std::to_string(ctx_.mine) + " cambios que he hecho, desde el primero");
    return act(Act::Kind::Other), unsure(), true;
}

// Las canciones: abrir una por su nombre o la lista, cambiarle el nombre a esta, y cerrar el programa.
bool Reader::songs(Clause& c) {
    const auto simple = [&](const char* command, const std::string& arg, const std::string& text) {
        c.done();
        step(command, arg, text);
        return act(Act::Kind::Other), true;
    };
    const bool leaves = (c.size() == 1 && (c.t[0].w == "sal" || c.t[0].w == "salir" || c.t[0].w == "salte")) || (c.size() <= 5 && c.any({"quiero salir", "salir del programa", "salir de la app", "salir de la aplicacion", "sal del programa", "sal de la app", "cierra el programa", "cierra la app", "cierra la aplicacion", "cierra surge", "cierra todo", "cerrar el programa", "cerrar la app", "cerrar la aplicacion", "cerrar surge"}));
    if (leaves && !c.question && cl_.size() <= 2) {
        c.see(0, c.size());
        if (ctx_.web) return c.done(), say("Esto se cierra con la pestaña del navegador. Guarda antes la canción."), r_.ask = Question{"", {{"Guardarla", "guarda la canción"}}}, true;
        return simple("app.quit", "", "Cerrar el programa. Si hay algo sin guardar, te pregunta antes"), unsure(), true;
    }
    const std::vector<Hit> found = hits(c);
    const bool noun = std::any_of(found.begin(), found.end(), [](const Hit& h) { return !h.all; });
    // "cámbiale el nombre a la canción", "cámbiale el nombre por Verano"
    if (!noun && !c.question && c.any({"el nombre", "el titulo", "un nombre", "un titulo", "otro nombre", "ponle nombre"}) && c.verb({Do::Change, Do::Add, Do::Want, Do::Make, Do::Name}) && !c.verb({Do::Save}) && !c.first(Kind::Title) && !c.first(Kind::Section, "partes") && !c.any({"de nombre", "se me ocurre"})) {
        if (!needProject()) return true;
        size_t from = c.size();
        for (const char* k : {"el nombre a", "el nombre por", "el titulo a", "el titulo por", "nombre de"})
            if (const size_t at = c.find(k); at < c.size() && from == c.size()) from = at + size_t(std::count(k, k + std::string(k).size(), ' ')) + 1;
        if (const size_t by = c.find("por"); by > from && by + 1 < c.size() && from < c.size()) from = by + 1;   // "el nombre a la canción por Verano"
        const bool this_ = from < c.size() && (c.t[from].w == "la" || c.t[from].w == "el" || c.t[from].w == "esta" || c.t[from].w == "este" || c.t[from].w == "mi" || c.t[from].w == "esto") && (from + 1 >= c.size() || c.t[from + 1].kind == Kind::All || c.t[from + 1].w == "proyecto");
        if (from < c.size() && !this_) {
            const std::string title = said(c.t[from].at, c.t.back().end);
            c.see(0, c.size());
            return simple("project.rename", title, "Cambiarle el nombre: ahora se llama " + inQuotes(title));
        }
        c.done();
        if (!r_.ask) topic_ = "nombre";
        return ask("El título lo pones tú, que sabes de qué va. Escríbelo aquí y se lo cambio."), true;
    }
    // ---- Abrir otra
    size_t v = 0;
    while (v < c.size() && !(c.t[v].verb == Do::Open || c.t[v].verb == Do::Import || c.t[v].verb == Do::Back || c.t[v].verb == Do::Change)) ++v;
    const bool list = !c.question && c.size() <= 4 && c.any({"mis canciones", "mis temas", "mis proyectos", "lista de canciones", "las canciones guardadas"}) && !c.verb({Do::Remove, Do::Export, Do::Save});
    if (list && c.t[0].w != "donde") return simple("project.open", "", "Abrir la lista de tus canciones");
    if (v == c.size() || c.question || c.t[v].w == "ensename" || c.t[v].w == "muestrame") return false;
    const Do does = c.t[v].verb;
    static const Set songish = {"cancion", "canciones", "tema", "temas", "proyecto", "proyectos", "rola", "temita", "temazo", "temazos", "sesion"};
    const bool thing = std::any_of(c.t.begin() + long(v), c.t.end(), [](const Token& x) { return songish.count(x.w) > 0; }), other = c.any({"otra", "otro"});
    if (does == Do::Change && !(c.any({"de cancion", "de tema", "de proyecto"}) && c.size() <= 4)) return false;
    if (does == Do::Back && !(thing && c.any({"a la otra", "al otro", "a la cancion", "al tema", "a la anterior", "a mi otra"}))) return false;
    if (c.any({"nueva", "nuevo", "desde la letra", "con letra"}) || c.first(Kind::Format) || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.w == "archivo" || x.w == "audio" || x.w == "enlace" || x.w == "enlaces"; })) return false;
    if (does == Do::Back) return simple("project.open", "ultimo", "Volver a la canción de antes");
    // Por su nombre: el de una de las últimas, entero o en parte.
    static const Set small = {"la", "el", "mi", "de", "del", "que", "se", "llama", "llamada", "una", "un", "esa", "ese", "cancion", "tema", "proyecto", "temazo", "rola", "por", "favor", "porfa", "otra", "otro", "ultima", "ultimo", "y", "a", "los", "las", "mis", "guardada", "guardado", "tengo", "ya", "ahora", "me", "ayer", "eso", "esto", "lo"};
    const std::string asked = said(c.t[v].end, c.t.back().end), plain = producerNormalize(asked);
    Strs words = splitWords(plain), match;
    std::string whole;
    std::erase_if(words, [&](const std::string& x) { return small.count(x) > 0; });
    for (const std::string& r : ctx_.recent) {
        const Strs its = splitWords(producerNormalize(r));
        if ((" " + plain + " ").find(" " + producerNormalize(r) + " ") != std::string::npos) {   // la que más coincide: «Verano triste» antes que «Verano»
            if (whole.empty() || r.size() > whole.size()) whole = r;
            continue;
        }
        if (!words.empty() && std::all_of(words.begin(), words.end(), [&](const std::string& x) { return std::find(its.begin(), its.end(), x) != its.end(); })) match.push_back(r);
    }
    if (!whole.empty()) match = {whole};
    if (c.verb({Do::Share, Do::Down, Do::Close}) || (match.empty() && c.verb({Do::Up}) && !thing)) return false;
    if (match.size() == 1) return simple("project.open_recent", match[0], "Abrir " + inQuotes(match[0]));
    if (match.size() > 1) {
        std::vector<Option> o;
        for (const std::string& r : match)
            if (o.size() < 6) o.push_back({r, "abre la canción " + r});
        return c.done(), ask("¿Cuál de estas?", o), true;
    }
    if (does == Do::Change || (does == Do::Import && thing && !c.any({"una cancion", "un tema"}))) return simple("project.open", "", "Abrir la lista de tus canciones");
    if (does != Do::Open || c.any({"ultimo", "ultima", "ayer", "anoche", "lo que"})) return false;
    for (const Window& x : windowList())
        for (const char* p : x.words)
            if (c.find(p) < c.size()) return false;
    if (std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun() || x.kind == Kind::Fx || x.kind == Kind::AnyFx || x.kind == Kind::Section || x.kind == Kind::Tone || x.w == "pista" || x.w == "carpeta" || x.w == "ventana" || x.w == "ajustes" || x.w == "filtro" || x.w == "puerta"; }) || c.any({"a los lados", "un poco", "mas"})) return false;
    const bool named = !words.empty() && !(other && words.size() == 1 && words[0] == "vez");
    if (!thing && !other && !(named && c.t[v].order)) return false;
    if (named && !thing && !other && !c.any({"la de", "el de"}) && words.size() > 4) return false;
    if (named && (foreign(c) && !thing)) return false;   // "abre la nevera"
    if (named) say("No veo ninguna que se llame " + inQuotes(asked) + " entre las últimas. Te abro la lista.");
    return simple("project.open", "", "Abrir la lista de tus canciones");
}

// El metrónomo y el bucle, encendidos o apagados: lo que se pide, y no al revés de como esté.
bool Reader::switches(Clause& c) {
    if (c.question || c.first(Kind::Number) || c.size() > 9) return false;
    const bool off = c.verb({Do::Remove, Do::Off, Do::Mute, Do::Stop}) || c.any({"sin"}) || (c.has("no") && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.wish && (x.verb == Do::Sound || x.verb == Do::Hear || x.verb == Do::Repeat); })) || c.any({"deja de repetir", "dejes de repetir", "para de repetir"});
    const bool on = !off && (c.verb({Do::Add, Do::On, Do::Want, Do::Record}) || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.wish && x.verb == Do::Sound; }));
    const auto put = [&](const char* command, const std::string& text) {
        if (!needProject()) return true;
        c.done();
        step(command, off ? "off" : on ? "on" : "", (off ? "Apagar " : on ? "Encender " : "Encender o apagar ") + text);
        return act(Act::Kind::Other), true;
    };
    const std::vector<Hit> found = hits(c);
    const bool noun = std::any_of(found.begin(), found.end(), [](const Hit& h) { return !h.all; });
    const bool beep = c.any({"pitido", "pitidito", "pitido ese", "clic", "click", "bip", "golpecito", "golpecitos", "sonidito", "ruidito", "tictac", "conteo"}), pace = c.any({"perder el ritmo", "perder el tiempo", "perder el compas", "seguir el ritmo", "seguir el compas", "ir a tiempo", "llevar el ritmo", "llevar el tiempo", "no perderme", "irme de tiempo", "marque el ritmo", "marque el tiempo", "marca el ritmo", "marque el compas", "marque el tempo"});
    const bool busy = c.any({"mientras grabo", "cuando grabo", "al grabar", "mientras canto", "cuando canto"});
    if ((beep && pace && !off) || (off && busy && c.any({"pitido", "pitidito", "clic", "click", "bip", "golpecito", "golpecitos", "sonidito", "tictac"}))) return put("record.metronome", "el metrónomo");   // "pon el pitido ese para no perder el ritmo"
    if (c.any({"metronomo", "claqueta"}) || (c.any({"el clic", "el click"}) && !noun && (on || c.has("no") || ctx_.metronome))) {
        if (!off && !on && c.size() > 2) return false;
        return put("record.metronome", "el metrónomo");
    }
    if (on && c.size() <= 4 && !noun && !c.first(Kind::Section) && c.any({"en bucle", "en loop"}) && c.t[0].verb == Do::Add && !c.t[0].clitic.empty()) return put("transport.loop", "el bucle");   // "ponlo en bucle"
    const bool repeats = c.any({"deja de repetir", "dejes de repetir", "para de repetir", "que no se repita mas"});
    if (repeats || (c.any({"el bucle", "el loop", "bucle", "loop", "la repeticion"}) && !noun && !c.first(Kind::Section) && c.size() <= 5 && !c.any({"un bucle", "un loop", "en bucle", "en loop"}) && (off || c.verb({Do::On}) || c.any({"el bucle", "el loop"})))) return put("transport.loop", "el bucle");
    return false;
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

// Subir o bajar el tono de unas pistas, o de toda la canción. El de un clip se cuenta desde el original; el de la canción, desde donde está.
void Reader::pitch(const Strs& ids, double v, const std::string& command) {
    v = std::round(std::clamp(v, -24.0, 24.0));
    const std::string way = v > 0 ? "Subir " : "Bajar ", much = number(std::fabs(v)) + (std::fabs(v) == 1 ? " semitono" : " semitonos");
    if (command == "clip.pitch") {
        for (const std::string& id : ids) select(id), step("track.select_clips", "", "Elegir sus clips"), step("clip.pitch", number(v), way + name(id) + " " + much + " de tono, sin cambiar la velocidad");
    } else if (command == "song.change") {
        step(command, std::string(v > 0 ? "sube " : "baja ") + much, way + "la canción " + much);
    } else {
        step("project.transpose", number(v), way + "toda la canción " + much + " de tono, sin cambiar la velocidad");
    }
    act(Act::Kind::Pitch, ids, v, command);
}

// La tonalidad sigue a la música que se ha movido.
void Reader::shiftKey(int by) {
    static const char* const names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    int k = 0;
    pitch::Scale scale = pitch::Scale::Major;
    if (!pitch::parseKey(ctx_.key, k, scale)) return;
    const std::string now = std::string(names[((k + by) % 12 + 12) % 12]) + (scale == pitch::Scale::Major ? "" : "m");
    step("project.set_key", now, "Tonalidad nueva: " + keyText(now));
    closed_ = r_.plan.steps.size();
}

bool Reader::project(Clause& c) {
    // Más rápida o más lenta: también los audios, sin cambiar el tono.
    const auto speed = [&](double to) {
        to = std::round(std::clamp(to, 40.0, 300.0));
        step("project.speed", number(to), std::string("Que la canción vaya más ") + (to >= ctx_.bpm ? "rápida" : "lenta") + ": de " + number(ctx_.bpm) + " a " + number(to) + " BPM");
        act(Act::Kind::Tempo, {}, to), acts_.back().how = number(ctx_.bpm);
        return true;
    };
    // subida o bajada de velocidad con su tono, como en las redes: "acelérala estilo TikTok, con la voz de ardilla"
    if (const bool up = c.has("spedup") || (c.verb({Do::Faster}) && (c.first(Kind::Tone, "ardilla") || c.first(Kind::Platform, "streaming"))); up || c.has("slowed")) {
        c.any({"estilo", "voz"}), c.first(Kind::Platform);
        if (!needProject()) return true;
        c.any({"version", "una version"}), c.first(Kind::Fx, "reverb");
        const double to = std::round(std::clamp(ctx_.bpm * (up ? 1.2 : 0.85), 40.0, 300.0));
        step("project.transpose", up ? "3" : "-3", up ? "Subir toda la canción 3 semitonos" : "Bajar toda la canción 3 semitonos");
        speed(to);
        if (!up && c.first(Kind::Fx, "reverb") && !lead().empty()) send({lead()}, -10);
        return true;
    }
    if (c.first(Kind::Compose) || c.first(Kind::Fx) || c.has("clip")) return false;
    const bool deeper = c.verb({Do::Down, Do::Transpose}) && c.first(Kind::Number);   // "bájame la pista medio tono, que no llego a los agudos": ya dice cuánto
    if (c.any({"no llego al estribillo", "no llego en el estribillo", "no alcanzo el estribillo", "no llego al coro", "no llego a la nota", "no alcanzo la nota", "no llego a esa nota", "no llego a los agudos", "no llego a las notas agudas", "no llego a las agudas", "no llego arriba", "no llego tan arriba", "no llego a las altas", "no llego a las notas altas", "no llego tan alto", "no llego a esas notas", "alta para mi voz", "alto para mi voz", "alta para mi", "alto para mi", "agudo para mi", "aguda para mi", "me queda alta", "me queda alto", "me queda muy alta", "me queda muy alto", "tono mas comodo", "tono comodo"}) && !deeper) {   // "no llego a los agudos, bájame la música un tono y medio"
        c.done();
        if (next() && next()->verb({Do::Down, Do::Transpose})) return true;
        if (ctx_.song) return ask("Entonces le bajo el tono a la canción entera, y se vuelve a cantar. ¿Cuánto?", {{"Medio tono", "bájala medio tono"}, {"Un tono", "bájala un tono"}, {"Dos tonos", "bájala dos tonos"}}), true;
        return ask("Entonces conviene bajar el tono y volver a grabar la voz. ¿Cuánto bajo la música?", {{"Medio tono", "baja la música 1 semitono"}, {"Un tono", "baja la música 2 semitonos"}, {"Tono y medio", "baja la música 3 semitonos"}}), true;
    }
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
    const bool lower = c.any({"mas abajo", "mas bajo", "mas baja", "mas grave", "por debajo"}), higher = c.any({"mas arriba", "mas alto", "mas alta", "mas agudo", "mas aguda", "por encima"});   // "la voz un tono más abajo"
    if (c.any({"semitono", "semitonos", "tono", "tonos", "octava", "octavas"}) && (c.verb({Do::Up, Do::Down, Do::Transpose, Do::Change}) || lower || higher) && (n || c.any({"medio tono", "una octava", "un tono", "un semitono"}))) {
        double v = 0;
        for (size_t i = 0; i < c.size() && v == 0; ++i) {
            const std::string& w = c.t[i].w;
            const double k = i && c.t[i - 1].kind == Kind::Number ? std::fabs(c.t[i - 1].num) : 1;
            const bool counted = i && (c.t[i - 1].kind == Kind::Number || c.t[i - 1].w == "un" || c.t[i - 1].w == "una");   // "baja el tono de la canción un semitono"
            if (w.rfind("semitono", 0) == 0) v = k;
            else if (w.rfind("tono", 0) == 0 && counted) v = 2 * k;
            else if (w.rfind("octava", 0) == 0) v = 12 * k;
        }
        const bool spared = c.first(Kind::All) && c.any({"menos la voz", "menos mi voz", "menos las voces", "menos la mia", "excepto la voz", "excepto mi voz", "salvo la voz", "pero no la voz", "sin tocar la voz", "sin mover la voz"});   // "sube todo un tono menos la voz"
        const bool down = c.verb({Do::Down}) || (lower && !c.verb({Do::Up})), music = spared || (((c.any({"la musica", "la base", "la instrumental", "el instrumental", "el beat", "el ritmo", "la pista", "las bases"}) && noun && std::all_of(found.begin(), found.end(), [](const Hit& h) { return h.all || h.noun == "beat"; })) || (!noun && about_.empty() && c.any({"la pista"}) && !lead().empty())) && (!noun || !vocal(found[0].ids.empty() ? std::string() : found[0].ids[0]))), copy = !noun && !about_.empty() && about_[0][0] == '@' && about_[0] != "@master";
        v = std::round(v) * (down ? -1 : 1);
        c.done();
        const std::string much = number(std::fabs(v)) + (std::fabs(v) == 1 ? " semitono" : " semitonos");
        if (!needProject()) return true;
        if (v == 0 || std::fabs(v) > 12) return ask("Puedo mover el tono hasta 12 semitonos. ¿Cuánto?", {{"Un tono arriba", "sube la canción un tono"}, {"Un tono abajo", "baja la canción un tono"}}), true;
        if (music && std::fabs(v) <= 12) {   // "bájame la música tono y medio": toda la que no es voz ni batería, y la tonalidad con ella
            if (spared) c.see(0, c.size());
            if (!ctx_.beat.empty() && !ctx_.song) {   // una instrumental hecha aquí se mueve entera, con su receta, y quien la mueve pregunta por la voz
                const Saved was = save();
                if (askMusic((v > 0 ? "súbela " : "bájala ") + much)) return true;
                load(was);
            }
            Strs all;
            for (const ProducerTrack& t : tracks_)
                if (!isVocalRole(t.role) && t.role != TrackRole::Drums) all.push_back(t.id);
            pitch(all, v, "clip.pitch");
            acts_.back().how = "key";
            shiftKey(int(v));
            return note(spared ? "La voz la dejo en su tono." : "La voz se queda en su tono: vuelve a grabarla encima."), true;
        }
        if (noun || copy) {   // "duplica la voz y bájala una octava": la copia
            Strs ids;
            if (copy) ids = about_;
            else if (!targets(c, ids, Aim::Any, false)) return true;
            return pitch(ids, v, "clip.pitch"), true;
        }
        if (ctx_.song && c.any({"sin cambiar", "sin tocar", "sin que cambie", "sin mover", "pero no", "sin acelerar"})) {   // "sube toda la canción dos semitonos sin cambiar la velocidad"
            c.see(0, c.size());
            step("song.change", (v > 0 ? "súbela " : "bájala ") + much, (v > 0 ? "Subir la canción " : "Bajar la canción ") + much);
            return act(Act::Kind::Pitch, {}, v, "song.change"), true;
        }
        if (ctx_.song) return song((v > 0 ? "Subir la canción " : "Bajar la canción ") + much), acts_.back().kind = Act::Kind::Pitch, acts_.back().value = v, true;
        return pitch({}, v, "project.transpose"), true;
    }
    if (std::string k; !n && c.any({"el tono", "de tono"}) && c.verb({Do::Up, Do::Down, Do::Transpose, Do::Change}) && !c.question && !key(c, k)) {
        if (!needProject()) return true;
        Strs ids;
        if (noun && !targets(c, ids, Aim::Any, false)) return true;
        const std::string who = ids.empty() ? "la canción" : track(ids[0])->name;
        c.done();
        if (!r_.ask) topic_ = "tono";
        return ask("¿Cuánto le cambio el tono" + (ids.empty() ? std::string() : " a " + inQuotes(who)) + "?", {{"Un semitono arriba", "sube " + who + " 1 semitono"}, {"Un semitono abajo", "baja " + who + " 1 semitono"}, {"Un tono arriba", "sube " + who + " 2 semitonos"}, {"Un tono abajo", "baja " + who + " 2 semitonos"}}), true;
    }
    if (n && noun && n->num >= 50 && n->num <= 220 && !n->sign && !c.any({"db", "dbs", "decibelios", "tempo", "bpm"}) && c.has("a") && std::all_of(found.begin(), found.end(), [](const Hit& h) { return h.all || h.noun == "beat"; })) {   // "el beat está a 90"
        if (!needProject()) return true;
        c.any({"esta", "va"});
        step("project.set_tempo", number(n->num), "Tempo a " + number(n->num) + " BPM");
        act(Act::Kind::Tempo, {}, n->num);
        return true;
    }
    if (const bool twice = c.verb({Do::Double}) || c.any({"el doble"}), half = c.any({"la mitad", "mitad"}); (twice || half) && c.any({"tempo", "velocidad"})) {
        if (!needProject()) return true;
        const double v = std::clamp(std::round(twice ? ctx_.bpm * 2 : ctx_.bpm / 2), 40.0, 300.0);
        step("project.set_tempo", number(v), "Tempo de " + number(ctx_.bpm) + " a " + number(v) + " BPM");
        act(Act::Kind::Tempo, {}, v);
        return true;
    }
    const bool band = std::all_of(found.begin(), found.end(), [](const Hit& h) { return h.all || h.noun == "beat"; });
    if (noun && !c.any({"tempo", "bpm"}) && !(band && c.any({"muy lento", "muy lenta", "muy rapido", "muy rapida", "demasiado lento", "demasiado rapido", "va lento", "va rapido"}))) return false;   // "el beat va muy lento" habla del tempo
    const bool tempo = c.any({"tempo", "bpm", "velocidad", "pulsaciones", "bpms"});
    const bool alone = !c.first(Kind::Section) && !c.any({"db", "dbs", "decibelios", "minuto", "minutos", "segundo", "segundos", "compas", "compases"}) && c.size() <= 5 && (c.has("a") || c.size() == 1 || (n && !n->sign && n->num >= 60 && c.has("en"))) && !c.verb({Do::Move, Do::Go, Do::Up, Do::Down, Do::Repeat});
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
        // "ponla a 100", "pásamela a 98": que suene así de verdad. "Pon el tempo a 100" y "el beat va a 100" dicen a cuánto va
        const bool sounds = std::any_of(tracks_.begin(), tracks_.end(), [](const ProducerTrack& t) { return t.hasClips; });
        if (!tempo && sounds && std::fabs(n->num - ctx_.bpm) > 0.5 && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.order && !tellsOnly(x.verb) && (x.clitic.ends_with("la") || x.clitic.ends_with("lo")); })) return c.done(), speed(n->num);
        c.verb({Do::Change});
        step("project.set_tempo", number(n->num), "Tempo a " + number(n->num) + " BPM" + (sounds ? ". Lo grabado sigue a su velocidad" : ""));
        act(Act::Kind::Tempo, {}, n->num);
        if (c.any({"metronomo", "claqueta", "clic"})) step("record.metronome", "on", "Encender el metrónomo"), closed_ = r_.plan.steps.size();   // "pon un metrónomo a 90"
        return true;
    }
    if (tempo && n && !c.question) return ask("El tempo va de 40 a 300 BPM. ¿A cuánto lo pongo?", {{"90", "pon el tempo a 90"}, {"120", "pon el tempo a 120"}, {"140", "pon el tempo a 140"}}), true;
    const bool slow = c.any({"lento", "lenta", "despacio", "despacito"}) || c.verb({Do::Slower}), fast = c.any({"rapido", "rapida", "deprisa", "rapidito", "rapidita"}) || c.verb({Do::Faster});
    // "va muy lento, dale vidilla": lo primero se queja, aunque después pida algo. "Ponlo muy lento", no
    const bool drags = [&] {
        for (size_t i = 0; i < c.size(); ++i)
            if (const std::string& x = c.t[i].w; x == "lento" || x == "lenta" || x == "rapido" || x == "rapida" || x == "despacio" || x == "deprisa") {
                bool grade = false, state = false;
                for (size_t k = i; k-- > 0;) {
                    if (c.t[k].order && !tellsOnly(c.t[k].verb)) return false;
                    grade = grade || c.t[k].w == "muy" || c.t[k].w == "demasiado" || c.t[k].w == "tan" || c.t[k].w == "super";
                    state = state || c.t[k].w == "va" || c.t[k].w == "van" || c.t[k].w == "esta" || c.t[k].w == "es" || c.t[k].w == "quedo" || c.t[k].verb == Do::Sound;
                    if (c.t[k].w == "mas" || c.t[k].w == "menos") return false;
                }
                return grade || state;
            }
        return false;
    }();
    if (c.any({"maqueta rapida", "mezcla rapida", "pasada rapida", "repaso rapido", "arreglo rapido", "vistazo rapido"})) return false;   // lo rápido es hacerlo
    if ((slow || fast) && (drags || ((c.any({"muy", "demasiado", "tan", "va"}) || c.any({"no me da tiempo", "no llego"})) && !c.any({"mas", "menos"}) && !c.verb({Do::Want, Do::Add, Do::Make})))) {   // "va muy lenta": más rápida. "Va muy rápido, no me da tiempo": más lenta
        c.any({"no me da tiempo", "no llego", "respirar", "no tan"}), c.verb({Do::Breathe});
        while (next() && next()->size() <= 5 && hits(*next()).empty() && next()->verb({Do::Add, Do::Make, Do::Fix, Do::Faster, Do::Slower, Do::Up, Do::Down}) && !next()->first(Kind::Number) && !next()->first(Kind::Fx) && (next()->first(Kind::Tone) || next()->any({"ritmo", "sabor", "flow", "velocidad", "tempo", "gas", "rapido", "rapida", "lento", "lenta"}) || (next()->size() == 1 && !next()->t[0].clitic.empty()))) ++i_, cl_[i_].done();   // "..., dale vidilla", "..., súbele la velocidad"
        c.done();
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
        if (!ctx_.beat.empty() && (ownVerb(c) || c.verb({Do::Want}) || c.t[0].w == "en")) return beat("en " + keyText(k), "Pasar la instrumental a " + keyText(k));
        // Con música ya en otro tono, "pásala a re menor" es moverla; "está en re menor", decirlo.
        int from = 0, to = 0;
        pitch::Scale was = pitch::Scale::Major, now = was;
        const bool full = std::any_of(tracks_.begin(), tracks_.end(), [](const ProducerTrack& t) { return t.hasClips; });
        if (full && k != ctx_.key && (c.verb({Do::Share, Do::Change, Do::Convert, Do::Transpose, Do::Up, Do::Down, Do::Add, Do::Want, Do::Leave, Do::Make}) || c.t[0].w == "en") && pitch::parseKey(ctx_.key, from, was) && pitch::parseKey(k, to, now)) {
            const Option told{"Ya está en " + keyText(k), "la canción está en " + keyText(k)};
            if (was != now) return ask("Lo que ya está grabado no puede pasar de " + std::string(was == pitch::Scale::Major ? "mayor a menor" : "menor a mayor") + ". ¿O es que ya está en " + keyText(k) + "?", {told}), true;
            if (c.verb({Do::Add, Do::Want, Do::Leave, Do::Make}) || c.has("tonalidad") || c.t[0].w == "en") return ask("¿La muevo hasta " + keyText(k) + ", o es que ya está en ese tono?", {{"Moverla a " + keyText(k), "pasa la canción a " + keyText(k)}, told}), true;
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

bool toldTake(const Clause& c) {
    static const Set aux = {"he", "has", "ha", "hemos", "han", "habia", "habiamos", "haber"};
    for (size_t i = 1; i < c.size(); ++i)
        if (c.t[i].verb == Do::Record && c.t[i].w.find("grabad") != std::string::npos && aux.count(c.t[i - 1].w)) return true;
    return false;
}

bool Reader::record(Clause& c) {
    if (toldTake(c) && !c.question && !c.any({"no he", "no hemos"})) {
        if (std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb != Do::None && x.verb != Do::Record; }) || c.size() > 7 || c.first(Kind::Tone) || c.first(Kind::Poor)) return false;   // "la voz que he grabado suena apagada"
        c.done();
        if (next()) return true;   // "he grabado la voz, ahora mézclala"
        return ask("¿Qué hago con lo que has grabado?", {{"Escucharlo y decirte qué falla", "escucha la canción"}, {"Mezclarlo", "mezcla la canción"}, {"Grabarlo otra vez", "quiero repetir la voz"}}), true;
    }
    if (c.any({"deja de grabar", "deja ya de grabar", "dejar de grabar", "para de grabar", "ya no grabes", "no grabes mas"}) && !c.question && c.size() <= 6) {
        if (!needProject()) return true;
        c.done();
        step("transport.stop", "", "Dejar de grabar");
        return act(Act::Kind::Other), true;
    }
    // "esa toma es una mierda, bórrala y otra vez", "borra la última toma"
    if (c.any({"toma"}) && !ctx_.song && c.verb({Do::Remove, Do::Undo})) {
        if (!needProject()) return true;
        const std::string id = vocal(ctx_.selectedTrack) ? ctx_.selectedTrack : lead();
        if (id.empty()) return false;
        const bool again = c.any({"otra vez", "de nuevo", "repito", "repetir"}) || (next() && next()->size() <= 4 && hits(*next()).empty() && (next()->any({"otra vez", "de nuevo", "otra", "repetimos", "repito", "vamos otra vez"}) || next()->verb({Do::Record, Do::Repeat})));
        if (again && next() && !c.any({"otra vez", "de nuevo"})) ++i_, cl_[i_].done();
        c.done();
        select(id);
        step("take.delete", "", "Borrar la última toma de " + name(id));
        if (again) step("record.arm", "", "Preparar " + name(id) + " para grabar"), step("record.toggle", "", "Empezar a grabar otra vez (otra vez, para parar)");
        act(Act::Kind::Other, {id});
        return true;
    }
    // "borra lo que acabo de grabar"
    if (!ctx_.song && c.verb({Do::Remove, Do::Undo}) && c.any({"lo que acabo de grabar", "eso que acabo de grabar", "eso ultimo que grabe", "eso que grabe", "esto que grabe", "lo ultimo que grabe", "lo que grabe", "la ultima grabacion", "lo ultimo grabado"})) {
        if (!needProject()) return true;
        const std::string id = vocal(ctx_.selectedTrack) ? ctx_.selectedTrack : lead();
        if (id.empty()) return false;
        c.done();
        select(id);
        step("take.delete", "", "Borrar la última toma de " + name(id));
        return act(Act::Kind::Other, {id}), true;
    }
    // "me grabo y sale saturado", "me grabo muy bajito", "hay retraso cuando grabo": lo cuenta, no pide grabar
    if (const bool tells_ = std::any_of(c.t.begin(), c.t.end(), [&](const Token& x) { return x.verb == Do::Record && (x.w == "grabo" || x.w == "grabando" || (x.w == "grabe" && c.has("me grabe"))); }) || c.has("al grabar"); tells_ && !c.question && !c.verb({Do::Want, Do::Up, Do::Down, Do::Add, Do::Mute})) {
        const bool tale = next() && next()->size() <= 7 && std::none_of(next()->t.begin(), next()->t.end(), [](const Token& x) { return x.order || x.wish; });
        const auto has = [&](std::initializer_list<const char*> l) { return c.any(l) || (tale && next()->any(l)); };
        const std::string id = lead(), n = id.empty() ? std::string() : track(id)->name;
        const bool hot = has({"saturado", "saturada", "satura", "distorsionado", "distorsionada", "distorsiona", "roto", "rota", "muy fuerte", "muy alto", "muy alta"}), low = has({"muy bajito", "muy bajita", "muy bajo", "muy baja", "bajito", "bajita", "flojo", "flojito", "no se oye", "casi no se oye", "poco"}), late = has({"retraso", "retardo", "delay", "doble", "latencia", "tarde", "atrasado", "atrasada", "desfasado"}), noisy = has({"ruido", "ruidos", "zumbido", "siseo", "soplido"});
        if (hot || low || late || noisy) {
            if (tale && next()->any({"saturado", "saturada", "satura", "distorsionado", "distorsionada", "distorsiona", "roto", "rota", "muy fuerte", "muy alto", "muy bajito", "muy bajita", "muy bajo", "bajito", "bajita", "flojo", "no se oye", "poco", "retraso", "doble", "latencia", "tarde", "ruido", "zumbido", "siseo", "sale"})) ++i_, cl_[i_].done();
            c.done();
            if (late) {
                say("Ese retraso se quita con un búfer más pequeño y midiendo la latencia, en esta ventana.");
                step("audio.devices", "", "Abrir «Audio y dispositivos»: ahí se mide y se corrige el retraso");
                return act(Act::Kind::Other), true;
            }
            std::vector<Option> o;
            if (!n.empty() && track(id)->hasClips) o.push_back(hot ? Option{"Bajar " + inQuotes(n), "baja " + n} : low ? Option{"Subir " + inQuotes(n), "sube " + n} : Option{"Quitar el ruido de " + inQuotes(n), "quita el ruido de " + n});
            o.push_back({"Abrir «Audio y dispositivos»", "abre los ajustes de audio"}), o.push_back({"Grabar otra toma", "otra toma"});
            return ask(hot ? "Es la entrada del micro, que va muy alta: bájala, o apártate un palmo, y grábalo otra vez." : low ? "Es la entrada del micro, que va muy baja: súbela, o acércate un poco. Lo que ya está grabado lo puedo subir yo." : "Lo mejor es grabar en un sitio callado y cerca del micro. Lo que ya está grabado lo puedo limpiar yo.", o), true;
        }
    }
    // "junta las tomas", "mezcla las tomas"
    if (!ctx_.song && c.any({"las tomas", "varias tomas", "las 2 tomas"}) && c.verb({Do::Join, Do::Mix, Do::Make}) && !c.verb({Do::Record})) {
        c.done();
        return say("De cada toma te quedas con el trozo que quieras: están debajo de la pista, una por fila. Arrastra por encima del trozo bueno de cada una y se juntan solas."), true;
    }
    // "elige la mejor toma", "quédate con la segunda toma": se elige oyéndolas
    if (!ctx_.song && c.any({"toma", "tomas"}) && (c.verb({Do::Select}) || c.any({"la mejor", "quedate con", "me quedo con", "la segunda toma", "la primera toma"})) && !c.verb({Do::Record, Do::Repeat, Do::Remove})) {
        c.done();
        return say("Cuál es la mejor lo decides tú, oyéndolas. Están debajo de la pista, una por fila: toca la que quieras, o arrastra por el trozo que te guste de cada una."), true;
    }
    // "ya estoy listo para grabar", "otra toma", "repite la toma"
    const bool ready = c.any({"para grabar"}) && c.any({"listo", "lista", "preparado", "preparada"}), take = !ctx_.song && c.size() <= 5 && c.any({"otra toma", "una toma mas", "repite esa toma", "repite esta toma", "repite la toma", "repetir la toma", "repetimos la toma", "nueva toma"});
    if (ready || take) {
        startProject();
        c.done();
        const std::string id = vocal(ctx_.selectedTrack) ? ctx_.selectedTrack : lead();
        if (id.empty()) step("track.create_vocal", "Voz", "Crear una pista de voz"), sel_ = "@ultima";
        else select(id);
        step("record.arm", "", id.empty() ? "Prepararla para grabar" : "Preparar " + name(id) + " para grabar");
        step("record.toggle", "", "Empezar a grabar (otra vez, para parar)");
        return act(Act::Kind::Other, {id.empty() ? "@ultima" : id}), true;
    }
    // "quiero repetir la voz", "repite la grabación", "vuelvo a grabar la voz": otra toma. "Repite la voz del 0:10 al 0:20" es para oírla
    if (!(ctx_.song && !c.any({"la grabacion", "grabacion", "lo que grabe"})) && !c.question && c.size() <= 6 && !c.first(Kind::Number) && !c.first(Kind::Time) && !c.first(Kind::Section) && !loops(c) &&
        ((c.verb({Do::Repeat}) && (c.any({"la grabacion", "grabacion", "lo que grabe"}) || (c.any({"quiero", "voy a", "tengo que", "hay que", "necesito"}) && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Track && (x.val == "voz" || x.val == "voces"); })))) || (c.verb({Do::Back}) && c.verb({Do::Record})))) {
        startProject();
        std::string id = vocal(ctx_.selectedTrack) ? ctx_.selectedTrack : lead();
        for (const Hit& h : hits(c))
            if (!h.all && !h.missing() && vocal(h.ids[0])) id = h.ids[0];
        c.done();
        if (id.empty()) step("track.create_vocal", "Voz", "Crear una pista de voz"), sel_ = "@ultima";
        else select(id);
        step("record.arm", "", id.empty() ? "Prepararla para grabar" : "Preparar " + name(id) + " para grabar");
        step("record.toggle", "", "Grabar otra toma (otra vez, para parar). La de antes se queda debajo");
        return act(Act::Kind::Other, {id.empty() ? "@ultima" : id}), true;
    }
    // "quiero repetir la voz del 0:45 al 1:05": a cantarlo otra vez
    const bool redo = !ctx_.song && c.verb({Do::Repeat}) && !loops(c) && c.any({"quiero", "voy a", "tengo que", "hay que", "necesito"}) && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Track && (x.val == "voz" || x.val == "voces"); });
    if (!(redo || c.verb({Do::Record})) || c.question || c.t[0].verb == Do::Stop) return false;
    if (i_ > 0 && r_.ask && r_.plan.steps.empty() && c.size() <= 4) return c.done(), true;   // "hazme un beat y luego grábame": primero, lo que se ha preguntado
    const bool from = c.first(Kind::Section) && c.any({"desde", "en", "el", "la"}), loop = c.any({"varias tomas", "muchas tomas", "tomas seguidas", "en bucle", "en loop", "una y otra vez", "varias veces"}) || (c.has("tomas") && !c.any({"las tomas"}));
    double at = 0;
    // "volver a grabar solo del 0:45 al 1:05": empieza un poco antes y para solo
    double a = 0, b = -1;
    std::string unit;
    const std::vector<char> was = c.seen();
    const bool span = !from && !loop && range(c, a, b, unit) && unit == "s" && b > a;
    if (!span) c.restore(was);
    const bool moment_ = !from && !span && moment(c, at);
    if (!from && !loop && !moment_ && !span) return false;
    startProject();
    Strs ids;
    std::string fresh;   // "graba los adlibs", y no hay pista de adlibs
    for (const Hit& h : hits(c))
        if (!h.all && !h.missing() && h.noun != "beat") ids = h.ids;
        else if (h.missing() && (h.noun == "adlibs" || h.noun == "coros" || h.noun == "dobles")) fresh = h.noun == "adlibs" ? "Adlibs" : h.noun == "coros" ? "Coros" : "Dobles";
    if (ids.empty() && fresh.empty() && !lead().empty()) ids = {vocal(ctx_.selectedTrack) ? ctx_.selectedTrack : lead()};
    if (from) {   // "grábame desde el segundo coro"
        const std::string where = sectionOf(c);
        if (where.empty()) return true;
        const std::string one = where.substr(0, where.find('|'));
        if (loop) step("section.loop", one, "Repetir " + one + " en bucle: cada vuelta es una toma");
        else step("section.go", one, "Ir a " + one);
    } else if (loop) {
        ctx_.seconds > 0 ? step("time.loop", "0 fin", "Repetir la canción en bucle: cada vuelta es una toma") : step("time.loop", "0 16 compases", "Repetir 16 compases en bucle: cada vuelta es una toma");
    } else if (!span) {
        step("transport.seek", number(at), "Ir al " + clock(at));
    }
    if (loop) {
        while (next() && next()->size() <= 5 && next()->any({"la mejor", "la que mas", "la buena"})) ++i_, cl_[i_].done();
        say("Cada vuelta es una toma. Al parar se abren debajo de la pista, una por fila: toca la que más te guste, o arrastra por el trozo que quieras de cada una.");
    }
    c.done();
    if (ids.empty()) step("track.create_vocal", fresh.empty() ? "Voz" : fresh, "Crear una pista de voz" + (fresh.empty() ? std::string() : ": " + inQuotes(fresh))), sel_ = "@ultima", ids = {"@ultima"};
    else select(ids[0]);
    if (span) return step("record.span", number(a) + " " + number(b), "Grabar " + (ids[0] == "@ultima" ? std::string("la voz") : name(ids[0])) + " solo de " + clock(a) + " a " + clock(b) + ": empieza un poco antes y para solo. Lo de antes no se pierde"), act(Act::Kind::Other, ids), true;
    step("record.arm", "", ids[0] == "@ultima" ? "Prepararla para grabar" : "Preparar " + name(ids[0]) + " para grabar");
    step("record.toggle", "", "Empezar a grabar (otra vez, para parar)");
    act(Act::Kind::Other, ids);
    return true;
}

bool Reader::transport(Clause& c) {
    const auto go = [&](const std::string& command, const std::string& arg, const std::string& text) {
        step(command, arg, text);
        act(Act::Kind::Other);
        return true;
    };
    const bool play = c.any({"play", "al play"}) || c.verb({Do::Play});
    if (c.any({"calle", "la calle"}) && c.verb({Do::Hear, Do::Sound})) return false;
    if (const size_t k = c.find("compas"); k + 1 < c.size() && c.t[k + 1].kind == Kind::Number && c.t[k + 1].num >= 1 && (c.verb({Do::Go, Do::Play, Do::Hear, Do::Back, Do::Add, Do::Repeat}) || c.size() <= 3)) {   // "llévame al compás 9"
        if (!needProject()) return true;
        const std::string n = number(std::round(c.t[k + 1].num));
        c.see(k, k + 2), c.any({"otra vez", "de nuevo"});
        step("transport.bar", n, "Ir al compás " + n);
        if (play || c.verb({Do::Hear, Do::Repeat}) || c.has("desde")) step("transport.play", "", "Reproducir");
        return act(Act::Kind::Other), true;
    }
    if (c.verb({Do::Go}) && c.any({"a la mitad", "al medio", "al centro"}) && songOnly(c) && !c.first(Kind::Section) && ctx_.seconds > 1) {   // "ve a la mitad"
        const double half = std::round(ctx_.seconds / 2);
        c.done();
        step("transport.seek", number(half), "Ir a la mitad, al " + clock(half));
        if (play || c.verb({Do::Hear})) step("transport.play", "", "Reproducir");
        return act(Act::Kind::Other), true;
    }
    if (double s = 0; moment(c, s)) {
        if (!needProject()) return true;
        if (c.has("no") && c.verb({Do::Like})) {   // "no me gusta lo del minuto dos"
            c.done();
            step("transport.seek", number(s), "Ir al " + clock(s)), step("transport.play", "", "Reproducir"), act(Act::Kind::Other);
            return say("Dime de dónde a dónde y qué le hago: «baja la voz del " + clock(s) + " al " + clock(s + 10) + "»."), true;
        }
        if (const Token* const x = c.verb({Do::Add, Do::Make, Do::Want}) && !c.verb({Do::Go, Do::Play, Do::Hear}) ? stranger(c) : nullptr; x) {   // "mete un zascandil en el 1:10"
            const std::string what = said(x->at, x->end);
            c.done();
            return ask("No sé qué es " + inQuotes(what) + ". Si es un sonido, impórtalo y va en su propia pista, donde quieras.", {{"Importar un sonido", "importa un audio"}, {"Ir a " + clock(s), "ve al " + clock(s)}}), true;
        }
        c.verb({Do::Go, Do::Add, Do::Play, Do::Hear}), c.any({"otra vez", "de nuevo", "una vez mas"});
        step("transport.seek", number(s), "Ir al " + clock(s));
        if (play || c.verb({Do::Hear, Do::Repeat}) || (c.has("desde") && c.verb({Do::Add}))) step("transport.play", "", "Reproducir");   // "ponla desde el 1:28"
        act(Act::Kind::Other);
        return true;
    }
    if (c.any({"principio", "inicio", "comienzo"}) && (c.verb({Do::Add, Do::Back, Do::Go, Do::Play, Do::Hear, Do::Begin}) || c.any({"desde", "al"}))) {
        if (!needProject()) return true;
        c.any({"desde", "el", "al", "cancion"});
        c.any({"otra vez", "de nuevo"});
        step("transport.seek", "0", "Ir al principio");
        if (play || c.verb({Do::Add, Do::Hear}) || c.has("desde")) step("transport.play", "", "Reproducir");
        act(Act::Kind::Other);
        return true;
    }
    if (cl_.size() == 1 && c.size() == 1 && (c.t[0].w == "sigue" || c.t[0].w == "continua" || c.t[0].w == "seguimos")) return needProject() ? c.see(0, 1), go("transport.play", "", "Reproducir") : true;
    if ((c.t[0].verb == Do::Stop || c.any({"deja de grabar", "dejar de grabar", "deja ya de grabar"})) && c.verb({Do::Record})) return c.done(), go("transport.stop", "", "Dejar de grabar");
    if (!c.question && !c.has("no") && c.any({"tengo", "tenia", "tenemos"}) && c.any({"grabada", "grabado", "grabadas", "grabados"})) {   // "ya la tengo grabada": hay que traerla
        startProject();
        c.done();
        step("clip.import", "", "Traer tu grabación (te pedirá el archivo)");
        return act(Act::Kind::Other), true;
    }
    if ((c.verb({Do::Record}) && !toldTake(c)) || (c.verb({Do::Sing}) && c.any({"encima", "por encima", "sobre"}) && c.verb({Do::Want}))) {   // "quiero rapear encima de esto"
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
        c.any({"listo", "lista", "preparado", "preparada"});   // "ya estoy listo, dale a grabar"
        step("record.arm", "", "Preparar " + name(ids[0]) + " para grabar");
        step("record.toggle", "", "Empezar a grabar (otra vez, para parar)");
        act(Act::Kind::Other, ids);
        return true;
    }
    if (c.verb({Do::Sing}) && c.verb({Do::Want}) && c.size() <= 3 && !ctx_.song) return ask("¿Grabamos tu voz, o te hago antes una base?", {{"Grabar mi voz", "quiero grabar mi voz"}, {"Hacer una base", "hazme una instrumental"}}), true;   // "quiero rapear"
    if (c.any({"bucle", "loop"}) && c.size() <= 5) return c.verb({Do::Add, Do::Remove, Do::On, Do::Off}), go("transport.loop", c.any({"en bucle", "en loop"}) ? "on" : "", c.any({"en bucle", "en loop"}) ? "Repetir la canción en bucle" : "Encender o apagar el bucle");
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
    const bool pista = c.any({"pista", "pistas", "canal", "track", "tracks"}) && !c.any({"sin voz", "sin la voz", "sin mi voz", "sin voces", "sin las voces"});
    const std::vector<Hit> found = hits(c);
    // Crear
    const bool into = c.any({"en la pista", "en la mezcla"}) || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Add && (x.clitic == "la" || x.clitic == "lo" || x.clitic == "las" || x.clitic == "los"); });   // "métela más en la pista"
    const bool apart = c.any({"sueltas", "separadas", "por separado", "cada pista", "todas las pistas"});                                            // "dame todas las pistas sueltas": exportarlas
    const bool opens = c.verb({Do::Open}) && c.any({"otra pista", "una pista", "nueva pista", "pista nueva"});
    if (pista && c.any({"pista para cantar", "pista para rapear", "pista para cantarlo", "pista para cantarla", "pista para cantarle"}) && !group("beat").empty() && c.verb({Do::Make, Do::Add, Do::Want})) {   // ya hay música: ¿otra base, o dónde grabarse?
        c.done();
        return ask("¿Una base nueva para cantar encima, o una pista para grabarte?", {{"Una pista para grabarme", "crea una pista de voz"}, {"Una base nueva", "hazme una instrumental"}}), true;
    }
    const bool backing = c.any({"pista para rapear", "pista para cantar", "pistas para rapear", "pista para mi letra"}) && group("beat").empty();   // una base: la hace newMusic()
    if (pista && !into && !apart && !backing && (c.verb({Do::Make, Do::Add, Do::Want}) || opens || c.t[0].w == "otra" || c.any({"una pista nueva", "pista nueva"})) && !c.first(Kind::Style) && !c.first(Kind::Fx) && !c.first(Kind::Chain) && !c.verb({Do::Up, Do::Down})) {
        startProject();
        std::string title;
        if (const Token* t = c.first(Kind::Title)) title = t->val, c.any({"llamada", "llamado", "que se llame", "con el nombre", "de nombre"});
        const Token* n = c.first(Kind::Number);
        const int count = n ? std::clamp(int(n->num), 1, 8) : 1;
        TrackRole role = TrackRole::Other;
        for (const Token& x : c.t)
            if (x.kind == Kind::Track && (role == TrackRole::Other || (role == TrackRole::LeadVocal && isVocalRole(guessRoleFromName(x.w))))) role = guessRoleFromName(x.w);   // "una pista de voz para los adlibs"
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
    if ((c.verb({Do::Name}) || (c.any({"el nombre", "de nombre", "nombre"}) && !c.any({"mi nombre", "tu nombre", "su nombre"}))) && !found.empty() && !found[0].all && !c.verb({Do::Make})) {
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
        // "a la pista beat llámala instrumental final"
        const size_t calls = size_t(std::find_if(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Name && !x.clitic.empty(); }) - c.t.begin());
        if (calls + 1 < c.size() && calls >= from) from = calls + 1;
        else for (const char* p : {"se llama", "el nombre de", "como", "a"})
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
    // "¿cómo borro una pista?": ¿cuál?
    if (c.verb({Do::Remove}) && c.any({"una pista", "alguna pista", "unas pistas"}) && c.size() <= 4 && std::none_of(found.begin(), found.end(), [](const Hit& h) { return !h.all && !h.missing() && h.noun != "pista"; }) && !tracks_.empty()) {
        std::vector<Option> o;
        for (const ProducerTrack& t : tracks_)
            if (o.size() < 12) o.push_back({t.name, "borra la pista " + t.name});
        c.done();
        blank_ = "borra la pista \x01";
        return ask("¿Cuál borro? Se puede deshacer.", o), true;
    }
    if (found.empty() || found[0].all) return false;
    if ((c.verb({Do::Duplicate}) || c.has("copia de")) && !c.first(Kind::Section) && !c.first(Kind::AnyFx) && !c.any({"el sonido", "los ajustes", "la cadena", "lo que lleva", "lo que tiene"})) {
        if (found[0].missing()) return missing(c, found[0].noun);
        c.any({"otra pista", "en otra pista", "otra"});
        for (const std::string& id : found[0].ids) select(id), step("track.duplicate", "", "Duplicar la pista " + name(id));
        ProducerTrack copy = *track(found[0].ids.back());   // lo que se diga ahora es de la copia, que queda elegida
        copy.id = sel_ = "@copia";
        tracks_.push_back(copy);
        act(Act::Kind::Other, {"@copia"});
        if (c.has("octava")) return c.any({"abajo", "debajo"}), pitch({"@copia"}, c.any({"arriba", "mas alta", "mas aguda", "por encima"}) ? 12 : -12, "clip.pitch"), true;   // "una copia de la voz una octava abajo"
        return true;
    }
    if (double a = 0, b = 0; true) {   // "borra la voz desde el segundo 45": solo ese trozo
        std::string unit;
        if (range(c, a, b, unit)) return false;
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
        c.any({"porciento"});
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
        loops(c);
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
    } else if ((noun || clip) && (c.verb({Do::Move, Do::Go}) || ((c.any({"mas tarde", "mas pronto"}) || (c.has("antes") && !c.any({"antes de", "antes del", "antes que"}))) && (c.verb({Do::Begin, Do::Sound, Do::Want, Do::Add}) || c.has("entre")))) && !c.any({"izquierda", "derecha", "centro", "lados"}) && !ahead(c)) {   // "retrasa los coros 20 ms"
        const bool later = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.w.rfind("retras", 0) == 0 || x.w.rfind("atras", 0) == 0; }) || c.any({"mas tarde", "adelante", "despues"});
        const bool sooner = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.w.rfind("adelant", 0) == 0 && x.w != "adelante"; }) || c.any({"antes", "atras", "mas pronto"});
        const char* unit = c.any({"ms", "milisegundo", "milisegundos"}) ? "ms" : c.any({"compas", "compases"}) ? "compases" : c.any({"tiempo", "tiempos", "golpe", "golpes"}) && !c.any({"en el tiempo", "a tiempo"}) ? "tiempos" : c.any({"segundo", "segundos"}) ? "s" : "";
        if (c.any({"se repita", "se repitan", "se repite", "se repiten"}) && c.first(Kind::Track) && !c.first(Kind::Section) && !c.first(Kind::Number) && !c.any({"veces", "clip"})) return false;   // "que se repita la voz": un eco
        if (c.any({"me adelanto", "me adelante", "me atraso", "me retraso", "me atrase", "me retrase"})) return false;   // "me adelanto al beat": se queja de cómo canta
        const bool there = c.verb({Do::Move}) && (c.any({"para adelante", "hacia adelante", "para atras", "hacia atras", "adelante", "alante", "hacia delante", "para delante"}));
        if (!later && !sooner && !*unit && !there) return false;
        double beats = 0;
        std::string called;
        const bool note = !*unit && noteValue(c, beats, called);   // "adelanta la voz una semicorchea"
        const double much = note ? beats : n ? std::fabs(n->num) : *unit ? (c.has("medio") ? 0.5 : 1) : 30;
        c.any({"un", "una", "medio", "un poco", "poco", "mas"});
        const std::string u = note ? "tiempos" : *unit ? unit : "ms", by = note ? exactly(much) : number(much), shown = note ? called : *unit && !n && much == 0.5 ? std::string("medio ") + (u == "s" ? "segundo" : u == "compases" ? "compás" : "tiempo") : spoken(much) + " " + (u == "s" ? "segundos" : much == 1 && u == "compases" ? "compás" : much == 1 && u == "tiempos" ? "tiempo" : u);
        is("clip.move", (sooner ? "-" : "") + by + " " + u, std::string(sooner ? "Adelantar" : "Retrasar") + " {} " + shown);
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
    if ((c.any({"de 0", "desde 0", "otra cancion", "cancion nueva"}) && !c.any({"la mezcla", "mezcla", "el mix"})) || (c.verb({Do::Remove}) && c.any({"todo", "la cancion", "el proyecto", "el tema", "esta cancion", "este proyecto", "este tema", "esta rola"}) && !c.first(Kind::Fx) && !c.first(Kind::AnyFx) && c.size() <= 4)) {
        const bool erase = c.verb({Do::Remove});
        c.done();
        std::vector<Option> o = {{"Canción nueva", "proyecto nuevo"}, {"Guardar esta", "guarda la canción"}};
        if (erase && ctx_.mine > 0) o.push_back({"Deshacer lo que has hecho tú", "deshaz todo lo que has hecho"});
        if (erase && !ctx_.web) o.push_back({"Abrir su carpeta", "abre la carpeta"});
        return ask(std::string(!erase ? "" : ctx_.web ? "Las canciones guardadas no las borro yo: se borran en «Mis canciones», con la papelera de cada una. " : "Las canciones guardadas no las borro yo: cada una es una carpeta, y se borra desde ahí. ") + "¿Empezamos otra canción? La de ahora se queda guardada si la guardas antes.", o), true;
    }
    if (c.any({"empieza de nuevo", "empezar de nuevo", "empezamos de nuevo", "empieza otra vez", "vuelve a empezar", "volver a empezar"}) && hits(c).empty() && c.size() <= 5) {
        c.done();
        return ask("¿Cómo que de nuevo?", {{"Oírla desde el principio", "ponla desde el principio"}, {"Quitar toda la mezcla", "reinicia la mezcla"}, {"Una canción nueva", "proyecto nuevo"}}), true;
    }
    if (c.any({"carpeta", "la carpeta"}) && (c.verb({Do::Open, Do::See, Do::Tell}) || c.has("donde"))) {   // "abre la carpeta donde está"
        if (!needProject()) return true;
        c.done();
        if (ctx_.web) return say("En el navegador no hay carpeta: la canción se guarda aquí dentro. Para tenerla fuera, te la bajo."), r_.ask = Question{"", {{"En un ZIP, con sus audios", "guárdala en un zip"}, {"En MP3", "exporta en mp3"}}}, true;
        return simple("project.folder", "", "Abrir la carpeta de la canción");
    }
    if (c.verb({Do::Open}) && c.any({"ultimo", "ultima", "lo ultimo"}) && !c.any({"pista"})) return c.first(Kind::All), simple("project.open", "ultimo", "Abrir la última canción");
    if (project && c.verb({Do::Open})) return simple("project.open", "", "Abrir una canción");
    // "guárdala con otro nombre: noches sin ti"
    for (const char* k : {"con otro nombre", "con el nombre", "con un nombre nuevo", "con nombre"})
        if (const size_t at = c.find(k); at < c.size() && c.verb({Do::Save, Do::Name})) {
            const size_t from = at + size_t(std::count(k, k + std::string(k).size(), ' ')) + 1;
            std::string title = from < c.size() ? said(c.t[from].at, c.t.back().end) : "";
            if (title.empty() && next() && !ownVerb(*next()) && next()->join == ",") title = said(next()->t.front().at, next()->t.back().end), ++i_, cl_[i_].done();
            if (title.empty()) break;
            if (!needProject()) return true;
            c.see(0, c.size());
            return simple("project.save_as", title, "Guardarla con otro nombre: " + inQuotes(title));
        }
    // "guárdame una copia que se llame Verano": la de ahora se queda como está
    if (const Token* const t = c.first(Kind::Title); t && (c.verb({Do::Save, Do::Duplicate}) || c.any({"copia", "una copia"})) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun(); })) {
        if (!needProject()) return true;
        const std::string title = t->val;
        c.see(0, c.size());
        return simple("project.save_as", title, "Guardarla con otro nombre: " + inQuotes(title) + ". La de ahora se queda como está");
    }
    // "ponle de nombre noche fría", "que se llame noche fría"
    const std::vector<Hit> about = hits(c);
    if (std::all_of(about.begin(), about.end(), [](const Hit& h) { return h.all; }) && !c.question && c.t[0].w != "como") {
        size_t from = c.size();
        if (const Token* const t = c.first(Kind::Title); t && !about.empty() && c.any({"de nombre", "de titulo", "nombre"})) return needProject() ? simple("project.rename", t->val, "Cambiarle el nombre: ahora se llama " + inQuotes(t->val)) : true;   // "ponle de nombre Verano a la canción"
        if (!about.empty()) from = 0;
        for (const char* k : {"de nombre", "de titulo", "por nombre", "que se llame", "se va a llamar", "llamala", "llamalo", "llamale", "ponle nombre", "se llama"})
            if (const size_t at = c.find(k); at < c.size() && (from == c.size() || (from == 0 && c.first(Kind::Title) && std::string(k) == "se llama"))) from = at + size_t(std::count(k, k + std::string(k).size(), ' ')) + 1;
        if (from > 0 && from < c.size() && c.size() - from <= 6 && !c.any({"ninguno", "un nombre", "algun nombre", "otro nombre", "a la cancion", "al tema"})) {
            if (!needProject()) return true;
            if (c.t[from].w == "ponle" && from + 1 < c.size()) ++from;   // "de nombre ponle..."
            const std::string title = said(c.t[from].at, c.t.back().end);
            c.see(0, c.size());
            return simple("project.rename", title, "Cambiarle el nombre: ahora se llama " + inQuotes(title));
        }
    }
    if (const std::vector<ProducerStep>& just = pending_ ? talk_.steps_ : talk_.did_; !just.empty() && just.back().command.rfind("project.save", 0) == 0 && cl_.size() == 1 && !ownVerb(c)) {
        if (const size_t as = c.find("como"); as <= 2 && as + 1 < c.size() && c.size() <= 7 && !c.any({"como antes", "como estaba"})) {
            const std::string title = said(c.t[as + 1].at, c.t.back().end);
            c.see(0, c.size());
            return simple("project.save_as", title, "Guardarla con otro nombre: " + inQuotes(title));
        }
        if (c.size() <= 4 && c.any({"con otro nombre", "otro nombre"})) return c.done(), ask("¿Con qué nombre? Dímelo así: «guárdala como Verano»."), true;
    }
    if (c.verb({Do::Save}) && c.any({"con otro nombre", "con un nombre nuevo"})) return c.done(), ask("¿Con qué nombre? Por ejemplo: «guárdala como Verano»."), true;
    if (const size_t as = c.find("como"); as + 1 < c.size() && c.verb({Do::Save}) && !c.any({"como esta", "como estaba", "como quedo", "como quede"})) {
        if (!needProject()) return true;
        const std::string title = said(c.t[as + 1].at, c.t.back().end);
        c.see(0, c.size());
        return simple("project.save_as", title, "Guardarla con otro nombre: " + inQuotes(title));
    }
    if (c.verb({Do::Close}) && c.size() == 1 && next() && next()->verb({Do::Open})) return c.done(), true;   // "ciérrala y abre Verano": al abrir la otra se cierra
    if (c.verb({Do::Close}) && c.size() == 1 && i_ > 0 && !r_.plan.steps.empty() && r_.plan.steps.back().command.rfind("project.save", 0) == 0) return simple("project.close", "", "Y cerrar la canción");   // "guarda y cierra"
    if (c.verb({Do::Close}) && (c.size() == 1 || (c.size() == 2 && c.has("esto")))) return ask("¿Cierro la canción?", {{"Sí, ciérrala", "cierra el proyecto"}, {"No", "no"}}), true;
    if ((project || c.any({"la cancion", "esta cancion", "el tema", "este tema", "la rola"})) && c.verb({Do::Close})) {
        while (next() && next()->size() <= 5 && next()->verb({Do::Open}) && (next()->any({"otra", "otro"}) || next()->first(Kind::All))) {   // "cierra la canción y abre otra": al abrir otra se cierra esta
            ++i_, cl_[i_].done(), c.done();
            return simple("project.open", "", "Abrir otra canción. Esta se cierra, y si tiene cambios te pregunta antes");
        }
        return simple("project.close", "", "Cerrar la canción");
    }
    if (x && x->val == "midi") {
        if (!needProject()) return true;
        return c.verb({Do::Export, Do::Save, Do::Take}) ? simple("midi.export", "", "Guardar las notas en un archivo MIDI") : simple("midi.import", "", "Traer un archivo MIDI (te pedirá cuál)");
    }
    if (c.verb({Do::Open}) && c.any({"ayer", "anoche", "lo que hice", "lo que estaba haciendo", "donde lo deje", "la de antes", "lo del otro dia"}) && !c.first(Kind::Track)) return c.done(), simple("project.open", "ultimo", "Abrir la última canción");   // "ábreme lo que hice ayer"
    // "tengo un mp3 en descargas, ábrelo", "¿cómo meto un beat que me pasaron?", "arrastro el archivo y no hace nada"
    const bool sends = std::any_of(c.t.begin(), c.t.end(), [](const Token& t) { return t.infinitive && (t.w.rfind("mand", 0) == 0 || t.w.rfind("envi", 0) == 0 || t.w.rfind("pasar", 0) == 0 || t.w.rfind("compart", 0) == 0 || t.w.rfind("llev", 0) == 0); });   // "...en mp3 para mandarla por whatsapp"
    const bool given = c.any({"me mando", "me lo mando", "me la mando", "me paso", "me lo paso", "me la paso", "me envio", "me lo envio", "me la envio", "me mandaron", "me lo mandaron", "me la mandaron", "me pasaron", "me lo pasaron", "me la pasaron", "me enviaron", "me compartio", "me compartieron", "me dio", "me lo dio", "me dieron", "me lo dieron", "me vendio", "me vendieron", "me regalo", "me han mandado", "me han pasado", "me ha mandado", "me ha pasado", "me hizo un colega"});   // "el productor me mandó el beat"
    const bool mine = !sends && (given || c.any({"que descargue", "que baje de", "que me baje", "que compre", "en descargas", "en el movil", "en mi movil", "del movil", "en el celular", "en mi celular", "del celular", "en el telefono", "en mi telefono", "del telefono", "en el ordenador", "por whatsapp", "en el whatsapp", "en whatsapp", "de whatsapp", "del whatsapp", "con el movil", "en la grabadora"}) || c.any({"tengo un", "tengo una"}));
    if ((mine && (x || c.any({"grabada", "grabado", "una grabacion", "audio", "archivo", "un beat", "una base", "una instrumental", "una pista", "una cancion"}) || ((given || (c.any({"tengo el", "tengo la", "tengo los", "tengo las"}) && c.any({"en el movil", "en mi movil", "en el celular", "en mi celular", "en el telefono", "en mi telefono", "en el ordenador", "en descargas", "en el whatsapp", "en whatsapp"}))) && c.any({"el beat", "la base", "la instrumental", "la pista", "el audio", "la voz", "las pistas", "los stems", "la cancion", "la musica", "el mp3", "el wav"}))) && !std::any_of(c.t.begin(), c.t.end(), [](const Token& t) { return (t.verb == Do::Export || t.verb == Do::Save || t.verb == Do::Share || t.verb == Do::Up || t.verb == Do::Down || t.verb == Do::Make || t.verb == Do::Sound) && (t.order || t.infinitive); }) && !(c.verb({Do::Add}) && c.first(Kind::Fx))) || (c.any({"archivo", "archivos"}) && (c.any({"arrastro", "arrastre", "suelto", "no se abre", "no me deja"}) || (c.has("no") && c.verb({Do::Import, Do::Open, Do::Add}))))) {
        const bool stuck = c.any({"arrastro", "arrastre", "suelto", "no se abre", "no me deja"});
        startProject();
        while (next() && next()->size() <= 5 && (next()->any({"no hace nada", "no pasa nada", "no va", "no funciona"}) || (next()->verb({Do::Open, Do::Import, Do::Add}) && hits(*next()).empty() && !next()->first(Kind::Fx)))) ++i_, cl_[i_].done();
        c.done();
        if (stuck) say("Te abro la ventana para elegirlo. Valen WAV, MP3, FLAC, OGG, M4A y también vídeos: se les saca el audio.");
        return simple("clip.import", "", "Traer audio (te pedirá los archivos)");
    }
    // Traer audio, separar lo que viene junto. "tráeme un café", no
    const bool sound = x || c.any({"audio", "audios", "archivo", "archivos", "musica", "sample", "samples", "beat", "base", "voz", "pista", "pistas", "grabacion", "wav", "stems", "video", "midi"}) || std::any_of(c.t.begin(), c.t.end(), [](const Token& t) { return t.noun() || t.kind == Kind::All || t.kind == Kind::Instrument; });
    bool strange = false;
    for (size_t i = 1; i < c.size(); ++i) strange = strange || ((c.t[i].kind == Kind::None || c.t[i].kind == Kind::Plain) && c.t[i].verb == Do::None && c.t[i - 1].kind == Kind::Filler);
    strange = strange || (c.any({"el movil", "el telefono", "el celular", "el ordenador"}) && !c.any({"en el", "del", "desde el", "de el"}));   // "cárgame el móvil"
    const bool named = std::any_of(c.t.begin(), c.t.end(), [&](const Token& x) { return x.w == "archivo" && said(x.at, x.end).find('.') != std::string::npos; });   // "abre voz_final.wav"
    if (c.has("no") && c.verb({Do::Import, Do::Open}) && c.size() <= 4 && !c.first(Kind::Track) && std::none_of(c.t.begin(), c.t.end(), [](const Token& t) { return t.wish; })) {   // "no carga", "no se abre"
        c.done();
        return ask("¿Qué es lo que no se abre?", {{"Una canción guardada", "abre un proyecto"}, {"Un audio o un vídeo", "importa un audio"}, {"No se oye nada", "no se oye nada"}}), true;
    }
    if (c.verb({Do::Import}) && c.any({"para adelante", "hacia adelante", "mas adelante", "adelante", "mas cerca", "al frente", "para atras", "mas atras", "mas para adelante"}) && c.first(Kind::Track)) return false;   // "tráeme la voz más para adelante"
    if ((c.verb({Do::Import}) && (sound || !strange)) || (named && c.verb({Do::Add, Do::Open, Do::Take})) || (c.verb({Do::Add, Do::Open}) && c.any({"un audio", "un archivo", "archivos", "un mp3", "un wav", "un sample"}))) {
        startProject();
        c.done();
        return simple("clip.import", "", "Traer audio (te pedirá los archivos)");
    }
    if (((c.verb({Do::Split}) && !c.any({"izquierda", "derecha", "a los lados", "lados"})) || (c.has("karaoke") && c.verb({Do::Make, Do::Want, Do::Take, Do::Remove}) && lead().empty()) || (c.any({"acapella", "a capella"}) && c.verb({Do::Take, Do::Make, Do::Want, Do::Remove}) && group("voces").empty()) || (c.verb({Do::Take, Do::Remove}) && (group("voz").empty() || c.first(Kind::Track, "beat")) && c.any({"la voz del beat", "la voz de la cancion", "la voz a la cancion", "la voz al beat"}))) && !c.has("clip")) {
        while (next() && next()->size() <= 3 && !ownVerb(*next()) && std::all_of(next()->t.begin(), next()->t.end(), [](const Token& y) { return y.kind == Kind::Filler || y.noun() || y.kind == Kind::Compose; })) ++i_, cl_[i_].done();   // "en batería, bajo y melodía"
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
    c.any({"sin nada debajo", "sin nada", "sin musica", "sin nada mas"});   // "la voz sola en un archivo, sin nada debajo"
    const Token* p = c.first(Kind::Platform);
    const bool sent = c.verb({Do::Share}) && !x && !c.first(Kind::Section) && std::none_of(c.t.begin(), c.t.end(), [](const Token& t) { return t.noun(); }) && !c.any({"izquierda", "derecha", "lado"}) &&
                      std::any_of(c.t.begin(), c.t.end(), [&](const Token& t) { return t.verb == Do::Share && ((t.order && t.w.rfind("pas", 0) != 0) || (t.infinitive && t.clitic.starts_with("se") && c.verb({Do::Want}))) && (!t.clitic.empty() || c.first(Kind::All)); });   // "mándasela al Jonathan"
    const bool publish = (c.verb({Do::Publish}) && !foreign(c)) || (c.verb({Do::Take, Do::Export}) && c.any({"lista para subir", "lista para subirla", "lista para publicar", "lista para publicarla", "listo para subir", "listo para publicar", "para subirla ya", "lista para lanzar"})) || (p && p->val != "loud" && c.verb({Do::Up}) && std::none_of(c.t.begin(), c.t.end(), [](const Token& t) { return t.noun(); }) && !c.verb({Do::Master})), share = sent || (c.verb({Do::Share}) && (c.any({"movil", "whatsapp", "correo", "telefono", "amigo", "gente"}) || (p && p->val != "loud")) && !x) || (c.verb({Do::Want}) && std::any_of(c.t.begin(), c.t.end(), [](const Token& t) { return t.verb == Do::Hear && t.infinitive; }) && c.any({"en el movil", "en mi movil", "en el celular", "en mi celular", "en el telefono", "en mi telefono", "en el carro", "en el coche"}) && !x);   // "quiero escucharla en el móvil"
    const bool file = c.any({"el archivo", "un archivo"}) && c.verb({Do::Want, Do::Add, Do::Make, Do::Take});   // "quiero el archivo para subirlo a DistroKid"
    if (publish || share || (file && p)) {
        if (!needProject()) return true;
        c.done();
        for (size_t i = 1; i < c.size(); ++i)   // "al Jonathan", "a mi productor": a quién se la manda la persona
            if (c.t[i - 1].w == "al" || c.t[i - 1].w == "a" || c.t[i - 1].w == "mi") c.see(i, i + 1);
        say("SURGE no se conecta a ninguna plataforma: te dejo el archivo listo y lo subes o lo mandas tú.");
        if (!publish && std::any_of(r_.plan.steps.begin(), r_.plan.steps.end(), [](const ProducerStep& s) { return s.command == "render.run"; })) return true;   // "expórtala en MP3 y mándamela": ya sale
        if (publish || file) goal(ctx_.masteringActive ? "master.auto" : "producer.auto", p ? p->val : "streaming");
        const bool best = publish || file;
        step("render.export", best ? "wav" : "mp3", std::string("Exportar en ") + (best ? "WAV" : "MP3"));
        step("render.run", "", "Guardar el archivo y comprobarlo");
        act(Act::Kind::Other);
        return true;
    }
    const bool nouns = std::any_of(c.t.begin(), c.t.end(), [](const Token& t) { return t.noun(); });
    // "quiero bajarme la canción": ¿el archivo, o el volumen?
    if (c.verb({Do::Down}) && c.first(Kind::All) && !x && !nouns && !amount(c).has && std::any_of(c.t.begin(), c.t.end(), [](const Token& t) { return t.verb == Do::Down && (t.clitic == "me" || t.clitic == "mela" || t.clitic == "melo"); })) {
        c.done();
        return ask("¿Te guardo la canción en un archivo, o le bajo el volumen?", {{"Guardarla en MP3", "exporta en mp3"}, {"Bajarle el volumen", "baja toda la mezcla 2 dB"}}), true;
    }
    // "sácamela sin voz", "sácame la instrumental", "dame las pistas por separado", "para hacer karaoke": el archivo
    const bool sides = c.any({"por un lado", "por una parte"}) && c.any({"por otro", "por el otro", "por otra", "por otro lado"}) && c.verb({Do::Take, Do::Export, Do::Want, Do::Share, Do::Save}) && !c.any({"izquierda", "derecha"});
    if (sides) say("Sale cada pista en su archivo: las voces en unos y la música en otros.");
    const bool gets = sides || (c.verb({Do::Take, Do::Add, Do::Want, Do::Share, Do::Export, Do::Save}) && c.any({"pistas sueltas", "pistas separadas", "pistas por separado", "cada pista", "cada cosa por separado", "todo por separado", "cada cosa suelta", "cada instrumento por separado", "cada instrumento suelto", "por separado"}) && (c.any({"ingeniero", "productor", "tecnico", "mezclar"}), true) && !c.any({"crea", "importa"}));
    const bool dumb = c.any({"sin voz", "sin la voz", "sin voces", "sin las voces", "sin mi voz"}), stage = c.any({"directo", "en vivo", "cantar encima", "ensayar", "practicar", "karaoke", "tarima", "escenario", "concierto", "show", "bolo", "para cantarla", "para cantar"});
    const bool bare = dumb && (std::any_of(c.t.begin(), c.t.end(), [](const Token& t) { return t.verb == Do::Take && t.order && (t.clitic == "mela" || t.clitic == "melo" || t.clitic == "la" || t.clitic == "lo"); }) ||
                               (c.any({"la base", "el beat", "la pista", "la instrumental", "la musica", "la cancion", "el tema"}) && (c.verb({Do::Take, Do::Export, Do::Share}) || c.any({"necesito", "dame", "pasame"}) || (stage && c.verb({Do::Want, Do::Add})))));   // "necesito la pista sin mi voz", "sácame la base sin mi voz para cantarla en directo"
    const bool music = c.verb({Do::Take}) && c.first(Kind::Track, "beat") && c.any({"la instrumental", "el instrumental", "la base", "solo la musica", "solo el beat"}) && !c.verb({Do::Mute}) && c.size() <= 5 && std::none_of(c.t.begin(), c.t.end(), [](const Token& t) { return t.verb == Do::Take && t.clitic.empty(); });
    if (c.any({"acapella", "a capella"}) && c.verb({Do::Take, Do::Make, Do::Want, Do::Export, Do::Share}) && !group("voces").empty()) {   // la voz ya está en su pista: se guarda sola
        if (!needProject()) return true;
        c.done();
        const Strs sung = group("voces");
        for (const std::string& id : sung) select(id), step("track.solo", "on", "Que suene solo " + name(id));
        step("render.export", x && x->val == "mp3" ? "mp3" : "wav", std::string("Exportar en ") + (x && x->val == "mp3" ? "MP3" : "WAV")), step("render.run", "", "Guardar el archivo y comprobarlo");
        for (const std::string& id : sung) select(id), step("track.solo", "off", "Volver a oír las demás");
        return act(Act::Kind::Other), true;
    }
    const bool only = c.verb({Do::Take}) && c.any({"solo la voz", "solo las voces", "solo los coros", "solo la guitarra", "solo el bajo", "solo el piano"});   // "sácame solo la voz"
    const bool ex = c.verb({Do::Export}) || only || file || gets || bare || music || (c.has("stems") && c.verb({Do::Add, Do::Want, Do::Take, Do::Save, Do::Make})) || (x && x->val != "zip" && (c.verb({Do::Take, Do::Down, Do::Save, Do::Want, Do::Add, Do::Make, Do::Share, Do::Convert}) || !ownVerb(c)));
    const bool each = ex && !music && !bare && (gets || c.any({"cada pista", "las pistas", "por separado", "stems", "pistas separadas", "pistas sueltas"}));
    std::string part;
    if (ex && !each && c.first(Kind::Section)) {   // "exporta solo el estribillo"
        if (!needProject()) return true;
        if (part = sectionOf(c); part.empty()) return true;
        part = part.substr(0, part.find('|'));
        c.any({"solo", "solamente"});
        step("section.loop", part, "Marcar " + part);
    }
    Strs alone, hushed;
    const bool noVoice = c.any({"sin voz", "sin la voz", "sin voces", "sin las voces", "sin mi voz"}), single = c.any({"solo", "sola", "solos", "solas", "solamente"}) || (c.verb({Do::Export}) && nouns && !noVoice && !c.first(Kind::All) && !c.any({"sin", "menos", "con", "todo"}));   // "exporta la voz"
    if (ex && !each && nouns && (noVoice || music || (single && c.first(Kind::Track, "beat")))) {   // "expórtala sin voz", "solo la instrumental": callan las voces mientras se guarda
        for (const std::string& id : group("voces"))
            if (!track(id)->mute) hushed.push_back(id), select(id), step("track.mute", "on", "Silenciar " + name(id));
        hits(c);
    } else if (ex && !each && nouns && single) {   // "exporta solo la voz"
        if (!targets(c, alone, Aim::Any, false)) return true;
        for (const std::string& id : alone) select(id), step("track.solo", "on", "Que suene solo " + name(id));
    }
    if (ex && (!nouns || x || each || noVoice || single || music)) {
        if (!needProject()) return true;
        if (tracks_.empty()) return c.done(), ask("La canción está vacía: todavía no hay nada que exportar. ¿Por dónde empezamos?", starts()), true;
        std::string f = x ? x->val : "wav";
        static const std::map<std::string, const char*> text = {{"wav", "WAV"}, {"wav16", "WAV de 16 bits"}, {"wav32", "WAV de 32 bits"}, {"flac", "FLAC"}, {"flac16", "FLAC de 16 bits"}, {"mp3", "MP3"}, {"mp3192", "MP3 de 192 kb/s"}};
        for (const Token& t : c.t)
            if (t.kind == Kind::Number) {
                if ((f == "wav" || f == "flac") && t.num == 16) f += "16", c.any({"16", "bits"});
                else if (f == "wav" && t.num == 32) f = "wav32", c.any({"32", "bits"});
                else if (f == "mp3" && t.num == 192) f = "mp3192", c.any({"192"});
                else c.any({"24", "320", "bits"});
            }
        c.any({"calidad", "alta calidad", "buena calidad", "kbps"});
        step("render.export", f + (each ? " pistas" : part.empty() ? "" : " bucle"), std::string(each ? "Exportar cada pista en " : "Exportar en ") + (text.count(f) ? text.at(f) : f));
        step("render.run", "", each ? "Guardar los archivos y comprobarlos" : "Guardar el archivo y comprobarlo");
        for (const std::string& id : alone) select(id), step("track.solo", "off", "Volver a oír las demás");
        for (const std::string& id : hushed) select(id), step("track.mute", "off", "Volver a oír " + name(id));
        act(Act::Kind::Other);
        return true;
    }
    if (c.verb({Do::Save}) || (c.any({"copia", "revision", "version"}) && c.verb({Do::Make, Do::Save, Do::Add}) && !nouns && !(c.any({"otra version"}) && (!ctx_.beat.empty() || ctx_.song)) && !c.any({"spedup", "slowed", "lenta", "lento", "rapida", "rapido", "corta", "larga", "triste", "alegre", "oscura"}))) {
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
    if (c.any({"que letra", "cual es la letra", "como es la letra"})) return needProject() ? c.done(), step("view.lyrics", "", "Abrir la letra"), act(Act::Kind::Other), true : true;
    if (const Token* const f = c.first(Kind::Fx); f && c.any({"donde esta la opcion", "donde esta el boton", "donde se pone", "donde pongo", "donde le pongo", "donde lo pongo", "donde esta lo", "donde esta el"}) && !c.verb({Do::Hear, Do::Sound})) {   // "¿dónde está la opción de eco?"
        if (!needProject()) return true;
        const std::string what = fxName(f->val), n = lead().empty() ? "la voz" : track(lead())->name;
        c.done();
        return ask("Te lo pongo yo, sin buscarlo. ¿A " + inQuotes(n) + "?", {{"Poner " + what + " a " + inQuotes(n), "ponle " + what + " a " + n}, {"Abrir los efectos", "abre los efectos"}}), true;
    }
    const bool open = c.verb({Do::Open, Do::See}) || c.has("ventana") || c.has("donde") || (c.verb({Do::Go, Do::Want, Do::Add}) && c.size() <= 6) || c.size() <= 3;
    if (!open || c.verb({Do::Up, Do::Down, Do::Remove, Do::Close})) return false;
    if (c.any({"letra", "letras"}) && c.verb({Do::Open, Do::See}) && c.any({"como va", "como queda", "como quedo"})) c.any({"como va", "como queda", "como quedo"});   // "enséñame cómo va la letra"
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
    // "ponlo a menos 9 lufs": el destino que lo deja ahí
    if (const Token* const n = c.first(Kind::Number); n && c.any({"lufs", "lufs integrados"}) && !c.question && (c.verb({Do::Master, Do::Add, Do::Leave, Do::Make, Do::Up, Do::Down, Do::Want, Do::Export}) || c.any({"master", "a"}))) {
        const double want = -std::fabs(n->num);
        const char* const to = want > -11.5 ? "loud" : want > -15 ? "streaming" : "apple";
        const double gives = want > -11.5 ? -9 : want > -15 ? -14 : -16;
        if (!needProject()) return true;
        c.done();
        if (gives != want) note("A " + spoken(want) + " LUFS justos no la puedo dejar: lo más cercano que tengo es " + spoken(gives) + ".");
        return goal("master.auto", to), true;
    }
    // "mezcla sin tocar la voz", "masteriza todo menos el bajo": con una pista fuera no se puede, y no se hace como si nada
    if (c.verb({Do::Mix, Do::Master, Do::Produce}) || (c.any({"la mezcla", "una mezcla", "el master", "un master"}) && c.verb({Do::Make}))) {
        const size_t out = std::min({c.find("sin tocar"), c.find("sin mover"), c.find("sin cambiar"), c.find("menos"), c.find("excepto"), c.find("salvo"), c.find("dejando"), c.find("pero no")});
        for (size_t i = out; i < c.size(); ++i)
            if (c.t[i].noun())
                if (const Strs ids = c.t[i].kind == Kind::Name ? Strs{c.t[i].val} : group(c.t[i].val); !ids.empty()) {
                    const bool master = c.verb({Do::Master}) && !c.verb({Do::Mix, Do::Produce});
                    c.done();
                    return keepOut(master ? "master.auto" : "producer.auto", ids[0]), true;
                }
    }
    // "que suene como Bad Bunny": ni su voz ni sus canciones se copian; su estilo, sí
    if (const size_t as = std::min({c.find("como"), c.find("tipo"), c.find("estilo"), c.find("al estilo de")}); as + 1 < c.size() && c.verb({Do::Sound}) && !c.question)
        if (const std::string who = artistIn(said(c, as + 1, c.size())); !who.empty()) {
            const std::vector<Hit> named = hits(c);
            if (std::all_of(named.begin(), named.end(), [](const Hit& h) { return h.all; })) {
                if (!needProject()) return true;
                c.done();
                std::vector<Option> o;
                if (!lead().empty()) o.push_back({"Mi voz, con ese aire", "hazme sonar como " + who});
                o.push_back({"Una base de ese estilo", "hazme una base tipo " + who}), o.push_back({"Mezclarla y masterizarla", "mezcla la canción"});
                return ask("A " + who + " no lo copio: ni su voz ni sus canciones. A su estilo sí me acerco. ¿Por dónde empiezo?", o), true;
            }
        }
    // "que suene a perreo", y la música es un audio: de estilo no cambia
    if (ctx_.beat.empty() && !ctx_.song && !c.question && c.first(Kind::Style) && c.any({"que suene", "que suene mas"}) && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Sound || x.kind == Kind::Style || x.kind == Kind::Filler || x.kind == Kind::Degree; })) {
        if (!needProject()) return true;
        const Token* const y = c.first(Kind::Style);
        const std::string style = said(c, size_t(y - c.t.data()), c.size());
        c.done();
        std::vector<Option> o = {{"Una base de " + style, "hazme una base de " + style}};
        if (!lead().empty()) o.push_back({"La voz con ese sonido", "cadena de voz de " + style});
        o.push_back({"Mezclarla y masterizarla", "mezcla la canción"});
        return ask("Lo que ya está grabado no cambia de estilo. ¿Qué hacemos?", o), true;
    }
    // "ya está lista": lo dice, no lo pide
    if (cl_.size() == 1 && c.size() <= 6 && !c.question && c.any({"lista", "listo", "terminada", "terminado", "acabada", "acabado", "hecha", "acabe", "termine"}) && c.any({"esta", "ya", "quedo", "tengo"})) {
        static const Set small = {"ya", "esta", "lista", "listo", "terminada", "terminado", "acabada", "acabado", "hecha", "acabe", "termine", "la", "cancion", "el", "tema", "tengo", "y", "pues", "creo", "que", "quedo", "yo", "bueno", "rola"};
        if (std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) { return small.count(x.w) > 0; })) {
            if (!needProject()) return true;
            c.done();
            say("¡Bien! ¿Qué hago con ella?");
            r_.ask = Question{"", {{"Escucharla antes, por si acaso", "escucha la canción"}, {"Sacarla en MP3", "exporta en mp3"}, {"Dejarla lista para Spotify", "déjala lista para spotify"}}};
            return true;
        }
    }
    const Token* p = c.first(Kind::Platform);
    if (p && p->val == "loud") {   // "el claxon de un carro" no es un sitio donde ponerla
        const size_t at = size_t(p - c.t.data());
        const std::string b = at > 0 ? c.t[at - 1].w : "", a = at > 1 ? c.t[at - 2].w : "";
        if (!(b == "para" || a == "para" || a == "en" || b == "en" || ((b == "a" || a == "a") && c.verb({Do::Sound})) || c.verb({Do::Hit, Do::Boom, Do::Master, Do::Mix, Do::Produce}))) p = nullptr;
    }
    if (foreign(c)) return false;   // "me explota el corazón", "mezcla la masa"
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
    const bool loud = c.any({"duro", "cana", "maximo", "a tope", "fuerte", "alto", "todo lo que da", "todo lo que de", "a full", "a muerte", "lo mas fuerte"}) || c.first(Kind::Loud);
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
    if (c.verb({Do::Mix, Do::Produce}) || (c.has("la mezcla") && c.verb({Do::Make, Do::Fix})) || (c.has("una mezcla") && c.verb({Do::Make, Do::Want, Do::Add}))) {
        if (named == 1 && !c.verb({Do::Produce}) && !c.first(Kind::All)) return false;
        const bool only = c.any({"sin master", "sin mastering", "solo mezcla", "solo la mezcla"});
        return run("producer.auto", only ? "none" : !preset.empty() ? preset : c.any({"duro", "cana"}) ? "loud" : "streaming");
    }
    // "quedó muy aplastado": un máster más suave
    if (c.any({"aplastado", "aplastada", "machacado", "machacada", "sin dinamica", "muy comprimido", "muy comprimida", "muy apretado", "muy apretada"}) && !named && !c.first(Kind::Fx)) {
        if (!needProject()) return true;
        while (next() && next()->size() <= 4 && hits(*next()).empty() && next()->any({"aire", "espacio", "dinamica", "respiro"})) ++i_, cl_[i_].done();   // "..., dale aire"
        c.done();
        return goal("master.auto", "apple"), true;
    }
    // Mezclar y masterizar lo cambia todo: solo si se habla de cómo suena la canción entera. Nada de esto lo pide.
    if (c.verb({Do::Clear, Do::Mask, Do::Clash, Do::Record, Do::Import, Do::Undo, Do::Write, Do::Detune, Do::Duplicate, Do::Repeat, Do::Life, Do::Breathe, Do::Join, Do::Train}) || c.first(Kind::Compose) || c.first(Kind::Section) || c.first(Kind::Time) || c.first(Kind::Format)) return false;
    if (c.any({"silencio", "hueco", "palabra", "palabras", "frase", "linea", "rima", "letra", "toma", "estoy listo", "estoy lista", "como estaba", "antes sonaba", "se acabe", "se acaba", "se termine", "referencia", "me oigo", "me escucho", "se me oye", "se me escucha"})) return false;
    if (i_ > 0 && !acts_.empty() && c.size() <= 4 && hits(c).empty() && (c.verb({Do::Hit, Do::Boom})) && !p && !c.any({"todo", "que suene"})) return c.done(), true;   // "..., y luego que reviente": sigue siendo de lo de antes
    if (named >= 2 && c.verb({Do::Hit}) && c.has("no") && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.wish || x.val == "beat"; })) {   // "la voz y la guitarra no pegan": ¿de volumen, de tono? Con la base, falta mezclar
        if (!needProject()) return true;
        std::string v;
        for (const Hit& h : found)
            if (v.empty() && !h.all && !h.missing() && vocal(h.ids[0])) v = track(h.ids[0])->name;
        c.done();
        std::vector<Option> o = {{"Mezclarlas", "mezcla la canción"}, {"Escuchar en qué tono está", "en qué tono está"}};
        if (!v.empty()) o.insert(o.begin() + 1, {"Afinar " + inQuotes(v), "afina " + v});
        return ask("¿No pegan porque una tapa a la otra, o porque van en distinto tono?", o), true;
    }
    const bool booms = c.verb({Do::Boom}) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Boom && x.wish; }) && !c.verb({Do::Want, Do::Make});   // "la mezcla retumba mucho": se queja
    if (booms) return false;
    const bool together = named >= 2 && c.verb({Do::Hit}) && !c.any({"mas", "palabras"});   // "haz que la voz y el beat peguen"
    if (named && !together) return false;
    const bool wanted = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return (x.verb == Do::Hit || x.verb == Do::Boom || x.verb == Do::Sound) && x.wish; }) || c.verb({Do::Want, Do::Make, Do::Leave, Do::Add});
    if (c.verb({Do::Hit}) && !wanted && !p && !named && !c.has("no")) return c.any({"audio", "clip", "archivo", "aqui"}) ? false : (c.done(), cl_.size() == 1 ? say("Vamos a ello. Dime qué hacemos con la canción.") : void(), true);   // "esto lo peta", "vamos a romperla": no pide nada
    const bool punch = c.verb({Do::Hit, Do::Boom}), hard = c.any({"duro", "dura", "bellaco", "bellaca", "bellakeo", "maleante", "bellaqueo"}) && (punch || !preset.empty() || c.verb({Do::Sound}));
    const bool tone = !hard && preset.empty() && !c.has("esto") && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Tone && x.val != "pegada="; });
    const bool louder = c.any({"mas fuerte", "mas alto", "mas alta", "mas volumen", "mas potente"}), weak = c.first(Kind::Quiet) && !c.has("mas") && !c.any({"he perdido", "ha perdido", "han perdido", "me he"}) && !c.verb({Do::Want, Do::Add}) && (about_.empty() || c.first(Kind::All));
    c.verb({Do::Compare});
    const bool same = (c.any({"comparada con", "comparado con", "al lado de"}) && p) || c.any({"demas canciones", "otras canciones", "las demas", "igual de fuerte", "mismo volumen", "las canciones de", "al nivel", "nivel de"});
    if (!named && c.any({"dura", "duro"}) && c.first(Kind::All) && c.any({"esta", "quedo", "queda"}) && !c.any({"muy", "demasiado", "mas"})) return c.done(), (cl_.size() == 1 ? say("Me alegro. ¿Qué más hacemos?") : void()), true;   // "esta canción está dura": le gusta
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
    const bool poor = (c.first(Kind::Poor) && !c.any({"mas", "menos"})) || c.any({"suena a casa", "suene a casa", "de casa", "sin vida", "vacia"});
    // "ahora suena mejor", "suena bien": es un elogio, no un encargo.
    const bool wish = c.verb({Do::Want, Do::Make, Do::Add, Do::Leave, Do::Fix, Do::Finish, Do::Ready, Do::Convert}) || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.wish; }) || p;
    if (nice && !wish && !poor && !ready && !c.has("no") && (c.verb({Do::Sound, Do::Hear}) || c.any({"quedo", "queda", "salio", "esta"})) && !c.first(Kind::Quiet)) return c.done(), (cl_.size() == 1 ? say("Me alegro. ¿Qué más hacemos?") : void()), true;
    const bool self = c.any({"hazlo todo", "tu todo", "hazlo tu", "dale tu", "encargate", "tu magia", "magia", "un repaso", "repaso", "retoque", "una pasada", "una vuelta", "lo que quieras", "lo que veas", "lo que tu veas", "lo que tu digas", "como veas", "como tu veas", "por mi", "tu mandas", "tu sabras", "lo que tengas que hacer", "lo que haga falta", "lo que haya que hacer", "sorprendeme"}), dislike = c.verb({Do::Like}) && c.has("no");
    // "no me gusta nada": ¿el qué?
    if (dislike && preset.empty() && c.size() <= 6 && !c.verb({Do::Sound, Do::Hear, Do::Make, Do::Leave}) && !c.any({"la mezcla", "como", "el master"})) {
        if (!needProject()) return true;
        c.done();
        if (!ctx_.beat.empty() && !ctx_.song) return ask("¿Qué no te gusta?", {{"La melodía", "otra melodía"}, {"La batería", "otra batería"}, {"Nada: otro beat", "otro beat"}, {"Cómo suena", "mezcla la canción"}}), true;
        return ask("¿Qué no te gusta?", {{"No sé: escúchala tú", "escucha la canción"}, {"Lo último que se ha hecho", "deshaz"}, {"Cómo suena", "mezcla la canción"}}), true;
    }
    if (poor && !wish && next() && next()->verb({Do::Lack}) && next()->size() <= 5) return c.done(), true;   // "está muy pelado, le falta sabor": lo de después dice qué
    const bool wants = c.verb({Do::Make, Do::Want, Do::Add, Do::Leave, Do::Sound, Do::Fix, Do::Finish, Do::Ready, Do::Convert}) || c.has("que") || p;
    if ((ready || !preset.empty() || nice || c.verb({Do::Fix}) || self || poor || dislike) && (wants || self || poor || dislike)) {
        if (c.verb({Do::Fix}) && c.any({"letra", "tempo", "tono"})) return false;
        if (c.size() == 1 && !c.t[0].clitic.empty()) unsure();   // "arréglalo", sin decir qué: se enseña antes
        return run("producer.auto", preset.empty() ? "streaming" : preset);
    }
    return false;
}

// -------------------------------------------------------------------------------------------------------------- Preguntas

// Lo que se sabe sin escuchar: tempo, tono, pistas, partes, lo que se ha hecho, y qué es cada cosa.
bool Reader::silent(Clause& c) {
    const bool micro = c.any({"microfono", "micro"});
    // "el micro no pilla nada", "me oigo con retraso en los cascos"
    if (micro && c.has("no") && c.any({"pilla", "coge", "capta", "agarra", "graba", "detecta", "recoge", "reconoce", "sale", "entra", "me oye", "me escucha"})) {
        c.done();
        step("audio.devices", "", "Abrir «Audio y dispositivos» para elegir el micrófono");
        return act(Act::Kind::Other), true;
    }
    // "no me oigo en los cascos cuando canto": oírse al grabar es un ajuste
    if (c.has("no") && c.any({"me oigo", "me escucho", "oirme", "escucharme", "me oigo yo"}) && (c.any({"cuando canto", "cuando grabo", "mientras canto", "mientras grabo", "al cantar", "al grabar", "cuando rapeo", "cantando", "grabando"}) || (c.any({"cascos", "auriculares", "audifonos", "monitores"}) && !c.any({"alto", "bajo", "poco", "bien", "mucho"})))) {
        c.done();
        say("Para oírte mientras grabas hay que activar «Monitorizar la entrada», en esta ventana (en el móvil se llama «Oírme mientras grabo»). Con cascos: con altavoces se acopla.");
        step("audio.devices", "", "Abrir «Audio y dispositivos» para oírte al grabar");
        return act(Act::Kind::Other), true;
    }
    if (c.any({"no me deja grabar", "no puedo grabar", "no graba", "no me graba", "no esta grabando", "no grabo nada"})) {
        c.done();
        say("Casi siempre es que no está elegido el micrófono, o que no tiene permiso. Se mira aquí.");
        step("audio.devices", "", "Abrir «Audio y dispositivos» para elegir el micrófono");
        return act(Act::Kind::Other), true;
    }
    if (c.any({"se corta", "se me corta", "se me corta el audio", "se corta el audio", "se corta el sonido", "se me corta el sonido"}) && c.size() <= 6 && hits(c).empty() && !c.any({"de golpe", "al final", "el final", "de repente", "en seco"})) {
        c.done();
        say("Cuando el sonido se corta es que el ordenador no llega. Se arregla con un búfer más grande y cerrando otros programas.");
        step("audio.devices", "", "Abrir «Audio y dispositivos» para subir el búfer");
        return act(Act::Kind::Other), true;
    }
    if (((c.any({"el programa", "la app", "la aplicacion", "el ordenador", "el pc", "la compu", "la computadora", "el portatil"}) && (c.any({"lento", "lenta", "pesado", "pesada", "despacio"}) || c.verb({Do::Slower}))) || c.any({"se traba", "se trabo", "va a tirones", "se entrecorta", "entrecortado", "entrecortada", "se atora", "se pega el audio", "va trabado", "va trabada"})) && !c.verb({Do::Sing, Do::Hit})) {
        c.done();
        say("Cuando suena a tirones es que el ordenador no llega. Se arregla con un búfer más grande y cerrando otros programas.");
        step("audio.devices", "", "Abrir «Audio y dispositivos» para subir el búfer");
        return act(Act::Kind::Other), true;
    }
    if (c.any({"latencia"}) || ((c.any({"retraso", "retardo", "desfase", "tarde"}) || c.first(Kind::Fx, "delay")) && c.any({"cuando grabo", "al grabar", "cuando canto", "mientras grabo"}) && c.verb({Do::Hear, Do::Sound})) || (c.any({"retraso", "retardo", "desfase", "tarde"}) && (c.any({"cascos", "auriculares", "audifonos", "monitores"}) || c.any({"me oigo", "me escucho"}))) || c.any({"me oigo doble", "me escucho doble", "me oigo 2 veces", "me oigo repetido", "me oigo repetida"})) {
        while (next() && next()->size() <= 3 && next()->verb({Do::Record, Do::Sing})) ++i_, cl_[i_].done();   // "...al grabar"
        c.done();
        say("Eso es la latencia: lo que tarda tu voz en entrar y volver a los cascos. Se acorta con un búfer más pequeño y con cascos de cable, no de Bluetooth.");
        step("audio.devices", "", "Abrir «Audio y dispositivos» para bajar el búfer");
        return act(Act::Kind::Other), true;
    }
    if (cl_.size() == 1 && c.size() <= 5 && c.has("nada") && c.has("no") && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.wish && x.verb == Do::Sound; })) {   // "que no suene nada"
        if (!needProject()) return true;
        c.done();
        step("transport.stop", "", "Parar");
        return act(Act::Kind::Other), true;
    }
    if (std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.w.rfind("disting", 0) == 0 || x.w.rfind("aprec", 0) == 0 || x.w.rfind("not", 0) == 0; })) return false;   // "no se distingue nada": se oye, pero mal
    if (const size_t k = c.find("no suena"); k + 2 < c.size()) {   // "no suena como los temas de verdad", "no suena bien": suena, pero no como quiere
        const Token& x = c.t[k + 2];
        if (x.w == "como" || x.w == "a" || x.w == "igual" || x.w == "bien" || x.w == "tan" || x.w == "muy" || x.w == "mejor" || x.kind == Kind::Nice || x.kind == Kind::Poor || x.kind == Kind::Tone || x.kind == Kind::Loud || x.kind == Kind::Quiet || x.kind == Kind::Degree || x.kind == Kind::Common) return false;
    }
    if (!c.has("no") || (c.has("me") && !micro && !c.has("funciona")) || !(micro || c.any({"nada", "no suena", "no funciona", "no me funciona", "no hay sonido"}) || (c.size() <= 6 && c.any({"no se oye", "no se escucha"}) && c.any({"porque", "por que"}))) || c.first(Kind::Track) || c.first(Kind::Fx) || !(c.verb({Do::Hear, Do::Sound}) || c.any({"funciona", "va", "sonido"}))) return false;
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
    const bool how = c.any({"que es", "que son", "para que sirve", "para que vale", "que hace", "que significa", "que quiere decir", "como funciona"}) || (talk_.topic_ == "que es" && cl_.size() == 1 && c.size() <= 4 && !ownVerb(c) && (c.question || c.join == "y"));   // "¿qué es un compresor?" "¿y un limitador?"
    if (how)
        for (const Fact& f : factList())
            if (std::any_of(f.words.begin(), f.words.end(), [&](const char* w) { return c.has(w); })) {
                c.done();
                while (next() && next()->size() <= 5 && next()->any({"para que vale", "para que sirve", "para que es", "como funciona", "como se usa", "cuando se usa", "que hace", "de que va"})) ++i_, cl_[i_].done();   // "qué es el compresor y para qué vale"
                topic_ = "que es";
                if (f.act.label.empty()) say(f.text);
                else say(f.text), r_.ask = Question{"", {f.act}};
                return true;
            }
    const auto says = [&](const std::string& t) {
        c.done();
        say(t);
        return true;
    };
    const auto done = [&](const std::string& id) {   // "· Subir «Voz» 2 dB", lo más nuevo abajo
        std::string list;
        int n = 0;
        const std::vector<Talk::Deed> v = talk_.deeds(ctx_);
        for (auto it = v.rbegin(); it != v.rend() && n < 8; ++it)
            if (id.empty() || it->track == id) list = "\n· " + it->text + list, ++n;
        return list;
    };
    const auto whose = [&]() -> std::string {
        for (const Hit& h : hits(c))
            if (!h.all && !h.ids.empty()) return h.ids[0];
        return {};
    };
    if (c.any({"2 beats", "2 bases", "2 instrumentales", "otro beat encima", "otra base encima", "varios beats", "varias bases"}) && !c.verb({Do::Up, Do::Down, Do::Remove, Do::Mute})) {
        if (!needProject()) return true;
        c.done();
        return ask("Sí: cada una va en su pista, las que quieras. ¿De dónde sale la otra?", {{"Traerla de un archivo", "importa un audio"}, {"Hacerla aquí", "hazme una instrumental"}}), true;
    }
    if (c.size() <= 3 && c.any({"te gusta", "te mola", "te late"}) && !c.has("no") && ctx_.hasProject) return c.done(), hear("todo", "", "todo"), true;   // "¿te gusta?"
    // "que el beat pare cuando digo mi nombre": las palabras no las oye
    if (!c.question && c.any({"cuando digo", "cuando dice", "donde digo", "donde dice", "cuando diga", "al decir"}) && (c.verb({Do::Mute, Do::Stop, Do::Remove, Do::Off, Do::Down, Do::Up}) || c.any({"pare", "se pare", "se calle", "calle"})) && !ctx_.song && !c.first(Kind::Fx)) {
        std::string n = "el beat";
        for (const Hit& h : hits(c))
            if (!h.all && !h.missing()) n = track(h.ids[0])->name;
        c.done();
        return ask("Las palabras no sé oírlas. Dime el momento y lo hago, por ejemplo: «calla " + n + " del 0:40 al 0:42»."), true;
    }
    if (hits(c).empty() && !c.verb({Do::Make, Do::Remove}) && (c.any({"zoom", "las ondas mas grandes", "las onda mas grandes", "la onda mas grande", "ver mas de cerca", "ver mas cerca", "verlo mas grande", "verla mas grande", "acercar la vista", "alejar la vista"}))) return says(ctx_.web ? "Con dos dedos: pellizca para acercar o alejar, y desliza para moverte." : "Con Ctrl y la rueda del ratón, encima de las pistas, se acerca y se aleja.");
    // "suena mejor así o como antes": eso se oye
    if (c.question && c.verb({Do::Sound}) && c.has("mejor") && c.any({"o como antes", "o antes", "o como estaba", "o asi"})) {
        c.done();
        return ask("Eso lo decides tú, oyéndolo. Vuelvo a lo de antes para que compares; con «rehaz» regresa lo de ahora.", {{"Volver a lo de antes", "deshaz"}, {"Dejarlo así", "déjalo así"}}), true;
    }
    if (c.any({"es legal", "es ilegal", "me pueden denunciar", "me pueden demandar", "me denuncian", "me demandan", "me van a denunciar", "tiene derechos", "tiene copyright"})) return says("La música que hago no lleva grabaciones ni melodías de nadie: puedes publicarla. Un beat que traigas de fuera o la voz de otra persona necesitan su permiso.");
    if (c.any({"sin internet", "sin conexion", "hace falta internet", "necesita internet", "sin wifi"}) && hits(c).empty()) return says(ctx_.web ? "Para abrir la página hace falta internet. Una vez abierta, tus canciones y tus voces se quedan en este aparato." : "Sí: todo se hace aquí, en tu ordenador, sin internet. Solo hace falta para bajar audio de un enlace.");
    if ((c.any({"ve alguien", "las ve alguien", "la ve alguien", "lo ve alguien", "alguien ve", "alguien las ve", "alguien puede ver", "alguien puede oir", "se sube a internet", "se suben a internet", "sale de mi ordenador", "es privado", "es privada", "son privadas"}))) return says("No las ve nadie: tus canciones y tu voz se quedan en este aparato. Salen de aquí solo si las mandas tú.");
    if (c.question && c.any({"cuanto vale", "cuanto cuesta", "que precio", "es gratis"}) && c.any({"programa", "app", "aplicacion", "esto"})) return says("De precios no sé. Lo mío es tu canción.");
    if (c.any({"boton rojo", "el rojo", "boton del circulo", "boton redondo"}) && c.any({"para que", "que es", "que hace", "cual es", "donde"})) return says("Es el de grabar: el del círculo, arriba. Si no hay ninguna pista preparada, prepara tu voz y empieza."), r_.ask = Question{"", {{"Grabar mi voz", "graba mi voz"}}}, true;
    if (c.any({"has hecho", "has cambiado", "hiciste", "cambiaste", "has tocado", "tocaste", "le has puesto", "has puesto", "le pusiste", "has arreglado", "arreglaste", "has quitado", "le quitaste", "me cambiaste", "ha cambiado"}) && (c.t[0].w == "que" || c.t[0].w == "dime" || c.t[0].w == "cuentame" || c.t[0].w == "explicame" || c.t[0].w == "y" || (c.question && c.any({"que has", "que le", "que me"}))) && !c.verb({Do::Like})) {
        const std::string id = whose(), list = done(id);
        return says(list.empty() ? "Todavía no he tocado nada" + (id.empty() ? std::string() : " en " + name(id)) + "." : "Esto es lo último que he hecho" + (id.empty() ? std::string() : " en " + name(id)) + ":" + list);
    }
    // "antes de grabar cuéntame hasta cuatro"
    if (c.any({"cuenta atras", "cuenta previa", "cuentame hasta", "cuente hasta", "cuenta hasta", "cuentame 4", "cuentame 3", "que me cuente", "que cuente", "cuentame antes", "cuenta antes"}) || (c.verb({Do::Tell}) && c.first(Kind::Number) && c.verb({Do::Record}))) {
        says("Al grabar ya cuenta un compás antes de empezar: cuatro golpes y entras. Se cambia a dos compases, o a ninguno, en «Audio y dispositivos», en «Cuenta previa al grabar».");
        r_.ask = Question{"", {{"Grabar mi voz", "graba mi voz"}, {"Abrir «Audio y dispositivos»", "abre los ajustes de audio"}}};
        return true;
    }
    // "a cómo tengo la voz": a qué volumen. "¿Y el beat?", lo mismo de esa
    if (const bool asks_ = c.any({"a que volumen", "que volumen tiene", "a cuanto esta", "a como esta", "a como tengo", "a cuanto tengo", "en cuanto esta", "en cuanto tengo", "a cuantos db", "que nivel tiene", "a que nivel", "que tan alta tengo", "que tan alto tengo", "cuanto volumen tiene", "que volumen lleva", "cuanto volumen lleva", "cuanto de volumen", "como tengo de volumen", "como esta de volumen"}) && !c.any({"tempo", "bpm", "la cancion", "el tema"}); ctx_.hasProject && (asks_ || (talk_.topic_ == "nivel" && c.size() <= 4 && !ownVerb(c) && !level(c)))) {
        const std::vector<Hit> f = hits(c);
        if (f.size() == 1 && !f[0].all && !f[0].missing()) {
            std::string list;
            for (const std::string& id : f[0].ids) list += (list.empty() ? "" : ", ") + name(id) + " está a " + decibels(double(track(id)->volumeDb)) + (track(id)->mute ? ", pero en silencio" : "");
            topic_ = "nivel";
            about_ = f[0].ids;
            return says(list + ".");
        }
    }
    if (c.any({"que calidad", "cuanta calidad", "a que calidad"}) && (c.first(Kind::Format) || c.verb({Do::Export, Do::Take, Do::Save}))) return says("El MP3 sale a 320 kb/s, lo máximo que da ese formato. El WAV no pierde nada: es el que piden las tiendas."), r_.ask = Question{"", {{"Sacarla en WAV", "exporta en wav"}, {"Sacarla en MP3", "exporta en mp3"}}}, true;
    // "¿has subido la voz?", "¿ya la masterizaste?", "¿le has quitado el ruido?": se mira en lo que se ha hecho, y no se hace nada
    if (c.question && c.size() <= 8) {
        const auto it = std::find_if(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb != Do::None && !x.order && !x.infinitive && (x.w.ends_with("aste") || x.w.ends_with("iste") || x.w.ends_with("ado") || x.w.ends_with("ido") || x.w == "puesto" || x.w == "hecho"); });
        const bool past = it != c.t.end() && (it->w.ends_with("ste") || c.any({"has", "ya has", "le has", "la has", "lo has"}));
        if (past && !c.verb({Do::Save, Do::Export, Do::Hear, Do::Clear, Do::Record})) {
            const std::string id = whose();
            const Token *const f = c.first(Kind::Fx), *const q = c.first(Kind::Tone);
            const bool noise = c.any({"ruido", "clics", "respiraciones", "silencios"});
            std::string list;
            for (const Talk::Deed& d : talk_.deeds(ctx_)) {
                const std::vector<Token> t = readWords(d.text, ctx_);
                const std::string text = producerNormalize(d.text);
                if (!id.empty() && d.track != id && text.find(producerNormalize(track(id)->name)) == std::string::npos) continue;
                const bool same = !t.empty() && (t[0].verb == it->verb || (it->verb == Do::Add && t[0].verb == Do::None) || (it->verb == Do::Master && text.find("masteri") != std::string::npos) || (it->verb == Do::Fix));
                if (same && (!f || text.find(producerNormalize(fxName(f->val))) != std::string::npos) && (!q || text.find(producerNormalize(moves::qualityName(q->val.substr(0, q->val.find_first_of("+-="))))) != std::string::npos) && (!noise || text.find("ruido") != std::string::npos || text.find("clics") != std::string::npos || text.find("respiraciones") != std::string::npos || text.find("silencios") != std::string::npos)) list += "\n· " + d.text;
            }
            return says(list.empty() ? "No, eso no lo he hecho." : "Sí:" + list);
        }
    }
    // "¿qué diferencia hay entre WAV y MP3?": las dos cosas, una detrás de otra
    if (c.has("diferencia") || (c.has("es mejor") && c.has("o"))) {
        std::string both;
        for (const Fact& f : factList())
            if (std::any_of(f.words.begin(), f.words.end(), [&](const char* w) { return c.has(w); })) both += (both.empty() ? "" : "\n") + std::string(f.text);
        if (!both.empty()) return says(both);
    }
    if (c.question && ctx_.hasProject && c.any({"cuanto pesa", "cuanto ocupa", "cuantos megas"}) && ctx_.seconds > 0) return says("Más o menos " + number(std::max(1.0, std::round(ctx_.seconds * 0.288))) + " MB en WAV y " + number(std::max(1.0, std::round(ctx_.seconds * 0.04))) + " en MP3.");
    if (c.size() <= 5 && c.any({"en que formato", "que formato"})) {
        says("Para publicarla, en WAV. Para mandarla o llevarla en el móvil, en MP3.");
        r_.ask = Question{"", {{"Sacarla en WAV", "exporta en wav"}, {"Sacarla en MP3", "exporta en mp3"}}};
        return true;
    }
    // "¿cuánto rato me tengo que grabar para que aprenda mi voz?"
    if ((c.any({"cuanto", "cuanta", "cuantos", "cuantas"})) && (c.verb({Do::Train}) || c.any({"aprenda", "aprende", "aprender", "entrenar", "entrenamiento", "clonar"}))) {
        says("Con 10 minutos de tu voz ya sale bien, y con 20 o 30, mejor. Que sea tu voz sola: sin música ni coros, y sin ruido. Menos de 3 minutos no basta. Así grabada, marca «Mis audios ya son la voz sola» y sale tal cual.");
        topic_ = "entrenar";
        r_.ask = Question{"", {{"Entrenar mi voz", "entrena mi voz"}}};
        return true;
    }
    if (c.any({"donde"}) && (c.verb({Do::Save, Do::Export}) || c.any({"se guardan", "se guarda"}) || c.any({"se guarda", "esta guardada", "esta guardado", "el archivo", "el fichero", "los archivos", "lo que exporte"}) || c.first(Kind::Format)) && !c.verb({Do::Like, Do::Detune}) && ctx_.hasProject) {   // "¿dónde me la has guardado?", "¿y dónde está el mp3?"
        c.done();
        step("project.where", "", "Decirte dónde está guardada");
        return act(Act::Kind::Heard, {}, 0, "donde"), true;
    }
    if (ctx_.hasProject && c.question && c.size() <= 6 && c.any({"se ha guardado", "se guardo", "esta guardada", "esta guardado", "has guardado", "guardaste", "quedo guardada", "quedo guardado", "ha quedado guardada", "se guarda sola", "se guarda solo"}) && !c.any({"donde", "como", "cuando", "que"})) {   // "¿se ha guardado?"
        c.done();
        step("project.where", "", "Decirte si está guardada, y dónde");
        return act(Act::Kind::Heard, {}, 0, "donde"), true;
    }
    if (ctx_.hasProject && c.size() <= 4 && c.t[0].w == "donde" && c.any({"donde esta", "donde quedo", "donde la dejaste", "donde lo dejaste", "donde la has dejado"}) && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind == Kind::Filler || x.kind == Kind::All || x.verb == Do::Leave || x.verb == Do::Other; })) {   // "expórtala" "¿dónde está?"
        c.done();
        step("project.where", "", "Decirte dónde está guardada");
        return act(Act::Kind::Heard, {}, 0, "donde"), true;
    }
    if (ctx_.hasProject && c.t[0].w == "dura" && c.first(Kind::Time)) {   // "dura cuatro minutos y es un montón": lo cuenta
        c.done();
        while (next() && next()->size() <= 3 && next()->any({"es mucho", "es demasiado", "es larga", "es muy larga", "es largo"})) ++i_, cl_[i_].done();
        return next() ? true : (say("Sí: " + clock(ctx_.seconds) + ". Dime en cuánto la dejo: «déjala en 2 minutos y medio»."), true);
    }
    if (ctx_.hasProject && !tracks_.empty() && c.question && ((c.any({"cual", "quien"}) && c.any({"se oye", "suena", "se escucha"}) && c.any({"mas", "menos"}) && hits(c).empty()) || c.any({"cual pista", "que pista", "cual esta", "cual suena", "cual se oye", "cual de las pistas", "cual es la pista"}) || (c.any({"cual", "que pistas"}) && c.has("pistas"))) && (c.any({"mas", "menos"}) || c.first(Kind::Loud) || c.first(Kind::Quiet) || c.any({"mas alta", "mas fuerte", "se oye mas", "suena mas", "mas baja", "mas floja"}))) {
        c.done();
        step("producer.loudest", "", "Medir qué pista suena más fuerte");
        return act(Act::Kind::Heard, {}, 0, "pistas"), true;
    }
    if (tempoNow(c)) return true;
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
    if ((c.any({"cuanto dura", "que dura", "cuanto dura la cancion", "duracion", "cuantos minutos dura", "cuantos minutos tiene", "cuantos minutos son", "cuanto mide", "cuanto tiempo dura"})) && !c.first(Kind::Section) && ctx_.seconds > 0) return says("Dura " + clock(ctx_.seconds) + ".");
    if (const Token* const f = c.first(Kind::Fx); f && c.question && c.any({"tiene", "tienen", "lleva", "llevan"}) && !found.empty() && !found[0].all && !found[0].ids.empty()) {   // "¿tiene autotune la voz?"
        const ProducerTrack* t = track(found[0].ids[0]);
        if (!t->fx) return false;
        return says(lacksFx(t->id, f->val) ? "No, " + name(t->id) + " no lleva " + fxName(f->val) + "." : "Sí, " + name(t->id) + " lleva " + fxName(f->val) + ".");
    }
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

// "a cuánto va el tema", "no sé a cuánto va el beat que metí, averígualo", "detecta el tempo"
bool Reader::tempoNow(Clause& c) {
    const bool asks = c.any({"a cuanto va", "a cuantos va", "a cuanto esta el tempo", "a que velocidad", "a que tempo", "a que bpm", "a cuantos bpm"}) || (c.question && c.any({"cuantos bpm", "que bpm", "que tempo", "cuantos bpms", "el tempo", "el bpm"}) && hits(c).empty()) || (c.verb({Do::Mark, Do::Check, Do::Tell, Do::Search, Do::Take}) && c.any({"tempo", "bpm", "bpms"}) && !c.first(Kind::Number));
    if (!asks || !ctx_.hasProject || tracks_.empty()) return false;
    while (next() && next()->size() <= 2 && next()->verb({Do::Tell, Do::Check, Do::Search}) && !next()->t[0].clitic.empty()) ++i_, cl_[i_].done();   // "..., averígualo"
    const auto pitchToo = [](const Clause& x) { return x.any({"tono", "tonalidad", "nota", "clave"}); };
    const bool both = pitchToo(c) || (next() && next()->size() <= 6 && pitchToo(*next()) && !ownVerb(*next()));   // "a qué velocidad va esto y en qué nota está"
    if (both && !pitchToo(c)) ++i_, cl_[i_].done();
    c.done();
    say("La canción está puesta a " + number(ctx_.bpm) + " BPM" + (both && !ctx_.key.empty() ? " y en " + keyText(ctx_.key) : std::string()) + ".");
    hear("tempo", "", "tempo");
    if (both) r_.plan.steps.back().text = "Escuchar a qué tempo va y en qué tono está";
    return true;
}

// Escuchar para contestar. 'about': de qué iba la pregunta, para que «arréglalo» arregle eso.
void Reader::hear(const std::string& topic, const std::string& id, const std::string& about) {
    static const std::map<std::string, const char*> text = {{"todo", "Escuchar la canción entera y decirte cómo está"}, {"tono", "Escuchar en qué tono está"}, {"tempo", "Escuchar a qué tempo va"}, {"recortes", "Mirar si algo satura"}, {"volumen", "Medir lo fuerte que suena"}, {"movil", "Escuchar cómo sonaría en un altavoz pequeño"}};
    if (!id.empty()) select(id);
    if (tracks_.empty()) return void(ask("La canción está vacía: todavía no hay nada que escuchar. ¿Por dónde empezamos?", starts()));
    step("producer.listen", topic, topic == "pista" ? "Escuchar " + name(id) + " y decirte cómo está" : text.at(topic));
    act(Act::Kind::Heard, id.empty() ? Strs() : Strs{id}, 0, about);
}

// "¿qué le falta?", "¿se entiende la voz?", "¿en qué tono está?": se contestan escuchando, no adivinando.
bool Reader::listen(Clause& c) {
    if (!c.question && c.size() > 2 && c.t[0].w == "que" && (c.t[1].w == "me" || c.t[1].w == "le") && c.t[2].wish && c.verb({Do::Up, Do::Down, Do::Remove, Do::Add, Do::Mute, Do::Clean, Do::Cut})) return false;   // "que me baje los coros": lo pide
    if (c.verb({Do::Open, Do::See}) && c.any({"letra", "letras"})) return false;   // "enséñame cómo va la letra"
    if (c.any({"las de"}) && c.question && (c.first(Kind::Tone) || c.first(Kind::Loud) || c.verb({Do::Hit})) && c.any({"que la mia", "que el mio", "que esta", "que mi cancion", "que mi tema"})) {   // "¿por qué las de Karol G suenan más duro que la mía?"
        if (!needProject()) return true;
        c.done();
        say("Casi siempre es el mastering: esas canciones van apretadas para sonar fuerte. Mido la tuya y te digo cuánto le falta.");
        return hear("volumen", "", "fuerte"), true;
    }
    // "¿por qué suena feo el coro?": el estribillo o la pista de coros
    if (c.question && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.w == "coro" && x.kind == Kind::Track; }) && !group("coros").empty() && !ctx_.sections.empty() && c.verb({Do::Sound, Do::Hear, Do::Lack})) {
        if (!needProject()) return true;
        c.done();
        const std::string n = track(group("coros")[0])->name;
        return ask("¿El estribillo, o la pista " + inQuotes(n) + "?", {{"El estribillo", "escucha la canción y dime qué le falta al estribillo"}, {"La pista " + inQuotes(n), "analiza " + n}}), true;
    }
    // "el bajo no se siente en el celular": un altavoz así no da esos graves
    if (const Token* const deep = c.first(Kind::Track, "bajo") ? c.first(Kind::Track, "bajo") : c.first(Kind::Track, "bombo"); (deep || c.first(Kind::Tone, "graves=")) && c.any({"en el movil", "en el celular", "en el telefono", "en el altavoz", "en un movil", "en la tele", "en el portatil"}) && c.has("no")) {
        if (!needProject()) return true;
        const Strs ids = deep ? group(deep->val) : group("bajo");
        c.done();
        const std::string n = ids.empty() ? "" : track(ids[0])->name;
        std::vector<Option> o;
        if (!n.empty()) o = {{"Saturación en " + inQuotes(n), "ponle un poco de saturación a " + n}, {"Más medios en " + inQuotes(n), "sube los medios de " + n + " 2 dB"}};
        else o = {{"Más medios en la mezcla", "más medios en la mezcla"}};
        o.push_back({"Escuchar cómo sonaría", "cómo se oye en el móvil"});
        return ask("Un altavoz tan pequeño no llega a esos graves. Con algo de saturación el oído los nota igual, porque añade notas más agudas que ahí sí suenan.", o), true;
    }
    if (offTopic(c)) return false;   // "¿qué me pongo esta noche?"
    // "suena mal", "esto es una mierda", "le falta algo": no dice qué. Se escucha y se dice, antes de tocar nada.
    if (cl_.size() == 1 && c.size() <= 7 && c.verb({Do::Lack}) && c.any({"no se que", "que le falta", "que falta"}) && hits(c).empty()) {
        if (!needProject()) return true;
        return c.done(), hear("todo", "", "todo"), true;
    }
    if (cl_.size() == 1 && c.size() <= 5 && about_.empty() && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun() || x.kind == Kind::Tone || x.kind == Kind::Fx || x.kind == Kind::Section || x.kind == Kind::Loud || x.kind == Kind::Quiet; }) && !ownVerb(c) && !c.verb({Do::Like, Do::Want}) && !c.any({"movil", "telefono", "altavoz", "altavoces", "tele", "portatil", "mono"}) &&
        ((c.size() <= 3 && c.any({"que asco", "que mal", "que horror", "que feo", "que fea", "que horrible"})) || (c.verb({Do::Lack}) && c.any({"algo", "algo mas"})) || (c.any({"mal", "fatal", "horrible", "mierda", "asco", "raro", "rara", "feo", "fea"}) && (c.verb({Do::Sound, Do::Hear}) || c.any({"es una", "es un"}))))) {
        if (!needProject()) return true;
        return c.done(), hear("todo", "", "todo"), true;
    }
    if (c.question && (c.any({"se puede", "se podria", "podemos"}) || (c.any({"puedo"}) && c.any({"ya", "asi", "puedo sacar", "puedo subir", "puedo mandar"}))) && c.verb({Do::Take, Do::Publish, Do::Up, Do::Share}) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun() || (x.order && x.verb != Do::None); })) {   // "¿se puede publicar ya?"
        if (!needProject()) return true;
        return c.done(), hear("todo", "", "todo"), true;
    }
    if (c.question && c.has("puedo") && c.verb({Do::Take, Do::Publish, Do::Up, Do::Share}) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun() || x.order; })) {   // "¿ya la puedo sacar?"
        if (!needProject()) return true;
        return c.done(), hear("todo", "", "todo"), true;
    }
    if (c.any({"en el carro", "en el coche", "en el auto"}) && c.any({"mal", "fatal", "raro", "rara", "horrible", "feo", "no se oye", "se pierde"}) && !ownVerb(c)) {   // una queja, no un encargo: se escucha antes de tocar nada
        if (!needProject()) return true;
        return c.done(), hear("todo", "", "todo"), true;
    }
    const std::string first = c.t[0].w, second = c.size() > 1 ? c.t[1].w : "";
    const std::vector<Hit> found = hits(c);
    if ((c.question || c.any({"dime si", "crees que"})) && (c.verb({Do::Detune, Do::Tune}) || c.any({"desafinado", "desafinada", "afinado", "afinada"})) && !c.t[0].order && !lead().empty()) {   // "¿estoy desafinado?", "dónde desafino"
        c.done();
        select(lead());
        step("vocal.analyze", "", "Escuchar " + name(lead()) + " y decirte cómo está: nivel, ruido, eses y tono");
        act(Act::Kind::Heard, {lead()}, 0, "desafina");
        return true;
    }
    if (c.first(Kind::Fx, "tune") && ((c.any({"suena", "se oye", "se escucha", "queda"}) && c.any({"raro", "mal", "fatal", "horrible", "feo"})) || c.any({"cosas raras", "ruidos raros", "se vuelve loco", "se raya", "falla", "tiembla", "chirria"})) && !lead().empty()) {   // puede que vaya en otro tono
        c.done();
        select(lead());
        step("producer.listen", "pista", "Escuchar " + name(lead()) + " y decirte qué le pasa");
        act(Act::Kind::Heard, {lead()}, 0, "pista");
        return true;
    }
    std::string topic = "todo", id;
    for (const Hit& h : found)
        if (!h.all && !h.ids.empty()) id = h.ids[0];
    if (id.empty() && c.question && (c.verb({Do::Clear}) || c.any({"lo que digo", "lo que canto", "la letra", "cantando", "canto"})) && !c.first(Kind::All)) id = lead();   // "¿se entiende lo que digo?": la voz
    const bool small = c.any({"en el movil", "en el telefono", "en el altavoz", "en los altavoces", "en mono", "en la tele", "en el portatil", "en el celular"});
    if (small && (c.any({"mal", "fatal", "raro", "horrible", "se pierde", "no"}) || c.question) && !c.verb({Do::Share, Do::Export})) {
        topic = "movil";
    } else {
        const bool what = first == "que" && (second == "tal" || second == "le" || second == "tono" || second == "tonalidad" || second == "tempo" || second == "bpm" || second == "volumen" || second == "opinas" || second == "harias" || second == "cambiarias" || second == "me" || second == "falla" || second == "problema" || second == "piensas" || second == "te" || second == "mejorarias" || (c.size() > 1 && !c.t[1].wish && (c.t[1].verb == Do::Lack || c.t[1].verb == Do::Tell || c.t[1].verb == Do::Make || c.t[1].verb == Do::Change || c.t[1].verb == Do::Fix)));
        const bool ask = what || c.any({"por que", "porque suena", "dime que", "dime si", "dime como", "dime en que", "a cuantos", "a cuanto", "a que bpm", "a que tempo", "a que velocidad", "que bpm", "que tempo", "cuantos bpm", "en que tono", "en que tonalidad", "en que nota", "como ves", "como lo ves", "como la ves", "como suena", "que te parece", "donde esta el fallo", "donde falla", "tu opinion", "como va", "como esta la", "como esta el", "como estan", "como quedo", "como queda", "como ha quedado", "que tal", "crees que", "piensas que", "te parece", "cuantas partes", "esta bien asi", "esta bien el", "esta bien la", "estan bien", "o que", "o no", "o le falta", "que hago", "cuanto le falta", "que me aconsejas", "que me recomiendas", "que harias", "que cambiarias", "dime la verdad", "se sincero"});
        const bool faults = c.verb({Do::Search}) && c.any({"fallo", "fallos", "error", "errores", "problema", "problemas"}), breaks = c.question && c.verb({Do::Saturate});
        const bool check = faults || breaks || (c.verb({Do::Check}) && (c.first(Kind::All) || c.has("mezcla"))), hear = c.verb({Do::Hear}) && !c.any({"se oye", "se escucha", "se oiga", "se escuche", "que se", "no"}) && (c.first(Kind::All) || c.size() <= 2) && !c.any({"quiero", "desde", "sola", "solo"});
        // Una pregunta cualquiera ("¿dónde está el piano roll?", "¿quién la canta?") la contesta otra regla: aquí, las de cómo suena.
        const bool sounds = c.question && first != "donde" && first != "cuanto" && first != "cuanta" && first != "quien" && (c.verb({Do::Hear, Do::Sound, Do::Clear, Do::Detune, Do::Saturate, Do::Lack, Do::Extra, Do::Mask, Do::Clash, Do::Annoy, Do::Harsh}) || c.first(Kind::Tone) || c.first(Kind::Loud) || c.first(Kind::Quiet) || c.first(Kind::Nice) || c.first(Kind::Poor) || c.any({"esta", "estan"}));
        if (!ask && !sounds && !check && !hear) return false;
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
    return hear(topic, topic == "pista" ? id : std::string(), topic), true;
}

// ---------------------------------------------------------------------------------------------- Lo que no hace, y la charla

bool Reader::cannot(Clause& c) {
    const auto no = [&](const std::string& text, std::vector<Option> o = {}) {
        c.done();
        ask(text, std::move(o));
        return true;
    };
    // De quién se habla, para que el botón se lo haga a esa pista; si no se dice, a la voz.
    const auto who = [&]() -> std::string {
        for (const Hit& h : hits(c))
            if (!h.all && !h.missing()) return track(h.ids[0])->name;
        return !about_.empty() && track(about_[0]) ? track(about_[0])->name : lead().empty() ? std::string("la voz") : track(lead())->name;
    };
    const auto sings = [&](const std::string& n) {
        const Strs g = group(producerNormalize(n));
        return n == "la voz" || (!g.empty() && vocal(g[0]));
    };
    if (const Token* x = c.first(Kind::NoFx); x && !c.any({"que es", "que hace", "para que sirve"})) {
        const std::string n = who(), what = x->w;
        if (x->val == "tremolo") return no(std::string(what == "vibrato" ? "Vibrato" : "Trémolo, que es que el sonido tiemble,") + " todavía no tengo. Lo que más se le acerca es un eco corto y suave.", {{"Un eco suave en " + inQuotes(n), "ponle un poco de eco a " + n}});
        if (x->val == "vocoder") return no("No tengo vocoder. Lo más parecido es el autotune a tope.", {{"Voz de robot", "ponle voz de robot a " + (sings(n) ? n : std::string("la voz"))}});
        std::vector<Option> o = {{"Un poco de reverb", "ponle un poco de reverb a " + n}};
        o.insert(o.begin(), sings(n) ? Option{"Dobles a los lados", "ponle dobles a " + n} : Option{"Un eco muy suave", "ponle un poco de eco a " + n});
        return no("No tengo " + what + ". " + (sings(n) ? "Para que suene más ancho puedo hacer dobles o darle algo de reverb." : "Para que suene más ancho puedo darle un eco suave o algo de reverb."), o);
    }
    // Lo que se mueve solo: un filtro que se abre, la voz que va de un oído a otro, el frenazo de un disco.
    if (c.any({"de lado a lado", "autopan", "8d", "paneo automatico", "alrededor de la cabeza"}) || (c.any({"vueltas", "gire", "de vueltas"}) && c.first(Kind::Track) && !c.any({"una vuelta"}))) {
        const std::string n = who();
        std::vector<Option> o = {{"A la izquierda", "pon " + n + " a la izquierda"}, {"A la derecha", "pon " + n + " a la derecha"}};
        if (sings(n)) o.insert(o.begin(), {"Abrirla a los dos lados", "ponle dobles a " + n});
        return no("Que " + inQuotes(n) + " vaya de un oído a otro sola todavía no lo hago. Puedo dejarla quieta a un lado" + std::string(sings(n) ? ", o abrirla a los dos con dobles." : "."), o);
    }
    if (c.any({"frenazo", "se para un disco", "se para el disco", "se frena un disco", "se frena el disco", "se frene", "parando el disco", "scratch"}) || (c.any({"disco", "vinilo", "cinta", "plato"}) && c.any({"se para", "se frena", "parandose", "frenandose", "se apaga"}))) {
        std::string where, called;
        if (const Token* const s = c.first(Kind::Section); s && s->val != "partes") where = said(c, size_t(s - c.t.data()), size_t(s - c.t.data()) + 1);
        if (where == "coro") where = "estribillo";
        if (where.empty()) where = "estribillo";
        return no("El frenazo de disco todavía no lo tengo. Lo más parecido: que todo calle un instante justo antes.", {{"Un silencio antes del " + where, "pon un silencio antes del " + where}});
    }
    if (c.any({"filtro", "filtros"}) && (c.verb({Do::Open, Do::Close}) || c.any({"poco a poco", "abriendo", "cerrando", "subiendo", "abriendose"})) && !c.verb({Do::Remove})) {
        const std::string n = who();
        return no("Un filtro que se abre poco a poco todavía no lo hago: los míos se quedan quietos.", {{"Dejarla como bajo el agua", "ponle efecto submarino a " + n}, {"Que la intro vaya subiendo", "que la intro empiece bajita y vaya subiendo"}});
    }
    // "que parezca que hay mucha gente cantando", "como si fuéramos muchos": más voces
    if (!lead().empty() && !c.question && (c.any({"mucha gente", "un monton de gente", "varias personas", "muchas personas", "multitud", "coro de iglesia", "coro de gente", "un coro de gente", "muchas voces", "como si fueramos", "como si fuesemos", "como si hubiera mucha", "varias voces", "mete gente", "ponle gente", "metele gente"})) && (c.verb({Do::Sing, Do::Sound, Do::Add, Do::Want, Do::Make, Do::Hear}) || c.any({"parezca", "haya"})) && !c.any({"en la fiesta"})) {
        const std::string n = track(lead())->name;
        c.done();
        return ask("Para que parezca que canta más gente, copio " + inQuotes(n) + " con otras notas o un poco movida. ¿Cómo?", {{"Dobles y coros con mi voz", "hazme dobles y coros con mi voz"}, {"Solo coros", "hazme coros con mi voz"}, {"Solo dobles", "ponle dobles a " + n}}), true;
    }
    // Sonidos sueltos: "métele sonido de lluvia", "un efecto de disparo", "pon una sirena antes del coro"
    static const Set sounds = {"lluvia", "trueno", "truenos", "sirena", "sirenas", "disparo", "disparos", "balazo", "balazos", "tiro", "tiros", "tiroteo", "pistola", "pistolas", "escopeta", "ametralladora", "bala", "balas", "laser", "aplauso", "aplausos", "explosion", "explosiones", "cristales", "helicoptero", "bocina", "corneta", "motor", "mar", "olas", "pajaros", "viento", "fuego", "pasos"};
    if (c.verb({Do::Add, Do::Want, Do::Make}) && !c.verb({Do::Remove}) && std::any_of(c.t.begin(), c.t.end(), [&](const Token& x) { return (x.kind == Kind::None || x.kind == Kind::Plain || x.kind == Kind::Common) && sounds.count(x.w) > 0; }) && !c.any({"como", "tipo"}))
        return no("Sonidos sueltos no tengo: ni lluvia, ni disparos, ni sirenas. Si tienes el archivo, impórtalo y va en su propia pista.", {{"Importar un sonido", "importa un audio"}});
    if (c.has("un solo de") && c.verb({Do::Add, Do::Want, Do::Make})) {   // "un solo de guitarra al final"
        const size_t k = c.find("un solo de") + 3;
        const std::string what = k < c.size() ? said(c, k, k + 1) : "";
        return no("Un solo no lo sé tocar: eso lo pones tú. Te preparo la pista y lo tocas o lo grabas ahí.", {{"Crear su pista", "crea una pista" + (what.empty() ? std::string() : " de " + what)}});
    }
    // "quiero un drop en el 1:30": que calle todo un momento y entre de golpe
    if (double at = 0; c.first(Kind::Section, "drop") && ctx_.beat.empty() && !ctx_.song && c.verb({Do::Make, Do::Add, Do::Want}) && !c.verb({Do::Go, Do::Play, Do::Remove}) && std::none_of(ctx_.sections.begin(), ctx_.sections.end(), [](const ProducerSection& s) { return producerNormalize(s.name).rfind("drop", 0) == 0; })) {
        const bool when = moment(c, at) && at > 1;
        const Token* part = nullptr;
        for (const Token& x : c.t)
            if (x.kind == Kind::Section && x.val != "drop" && x.val != "partes") part = &x;
        std::vector<Option> o;
        if (when) o = {{"Callar todo un segundo antes de " + clock(at), "calla todo del " + clock(at - 1) + " al " + clock(at)}};
        else if (part) o = {{"Un silencio justo antes", "pon un silencio antes " + std::string(part->val == "intro" || part->val == "verso" ? "de la " : "del ") + part->w}};
        if (!o.empty()) return no("Un drop es eso: todo calla un momento y entra de golpe. Lo de callar lo hago yo; una subida con ruido, todavía no.", o);
    }
    // "que el coro lo cante Bad Bunny": la voz de otro
    if (const size_t k = size_t(std::find_if(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Sing; }) - c.t.begin()); k + 1 < c.size() && !artistIn(said(c, k + 1, c.size())).empty() && !c.any({"como", "tipo", "estilo"})) return no("Una voz solo se puede usar con permiso de su dueño. Con la tuya, o con la de alguien que te lo dé por escrito, sí.", {{"Entrenar mi voz", "entrena mi voz"}, {"Mis voces", "abre mis voces"}});
    // "¿se le puede quitar la voz a una canción que no es mía?"
    if ((c.any({"a una cancion", "de una cancion", "a un tema", "de un tema", "a otra cancion", "de otra cancion", "a una pista que no", "a cualquier cancion", "de cualquier cancion", "a una base", "a un beat"})) && c.any({"la voz", "las voces", "voz", "la instrumental", "la base"}) && (c.verb({Do::Remove, Do::Take, Do::Split}))) {
        if (ctx_.web) return no("Sí se puede, pero solo en el programa de Windows: el navegador no llega.");
        return no("Sí. Trae la canción aquí y la separo en voz, batería, bajo y lo demás. Para publicar con música de otro hace falta su permiso.", {{"Traer la canción", "importa un audio"}, {"Abrir «Separar pistas»", "separa las pistas"}});
    }
    // Otra base a mitad de la canción
    if (c.any({"cambio de ritmo", "cambio de beat", "cambio de base", "cambio de tempo", "beat switch", "switch"}) || (c.verb({Do::Change}) && c.any({"a la mitad", "a mitad", "en medio", "de golpe"}) && c.first(Kind::Track))) {
        std::vector<Option> o = {{"Otra batería en toda la canción", "otra bateria"}};
        if (ctx_.beat.empty() && !ctx_.song) o = {{"Hacer otra base", "hazme una instrumental"}};
        for (const ProducerSection& s : ctx_.sections)
            if (producerNormalize(s.name).rfind("puente", 0) == 0) o.insert(o.begin(), {"Un silencio antes de " + s.name, "pon un silencio antes del puente"});
        return no("Cambiar de ritmo a mitad de la canción todavía no lo hago: la base lleva el mismo de principio a fin.", o);
    }
    // "junta la voz y los dobles en una sola pista"
    if (c.verb({Do::Join}) && !c.has("clip") && !c.has("clips")) {
        Strs ids;
        std::string names, list;
        for (const Hit& h : hits(c)) {
            if (h.missing()) return missing(c, h.noun);
            if (!h.all)
                for (const std::string& id : h.ids) ids.push_back(id);
        }
        for (const std::string& id : ids) names += (names.empty() ? "" : id == ids.back() ? " y " : ", ") + name(id), list += (list.empty() ? "" : "|") + id;
        if (ids.size() > 1) {
            c.done();
            step("bus.group", list, "Llevar " + names + " a un mismo bus: se suben, se bajan y llevan efectos a la vez");
            return act(Act::Kind::Other, ids), note("En una sola pista todavía no las junto: siguen siendo " + std::to_string(ids.size()) + ", con un mando común en el mezclador."), true;
        }
    }
    if (ctx_.beat.empty() && c.any({"que notas", "cuales notas", "las notas que", "que nota toca", "que notas hace"}) && !c.verb({Do::Sing, Do::Up, Do::Down, Do::Make, Do::Add}))
        return no("Las notas de un audio todavía no sé sacarlas. El tono y el tempo, sí.", {{"¿En qué tono está?", "en qué tono está"}, {"¿A qué tempo va?", "a qué tempo va"}});
    if (c.first(Kind::Compose, "chords") && ctx_.beat.empty() && (c.question || c.t[0].w == "que" || c.t[0].w == "cuales" || c.verb({Do::Tell, Do::Take, Do::Mark})) && !c.verb({Do::Make, Do::Add, Do::Want, Do::Change}))
        return no("Los acordes de un audio todavía no sé sacarlos. El tono y el tempo, sí.", {{"¿En qué tono está?", "en qué tono está"}, {"¿A qué tempo va?", "a qué tempo va"}});
    if (c.verb({Do::Write}) && (c.first(Kind::Track, "voz") || c.verb({Do::Sing}) || c.any({"lo que digo", "lo que dice"})))
        return no("Todavía no sé pasar a texto lo que cantas. La letra la puedes escribir tú, y la canción la sigue mientras suena.", {{"Abrir las letras", "abre las letras"}});
    // Con otra canción: ni se compara, ni se copia su sonido, ni se sabe si se parecen
    const bool its = c.any({"se parece", "se parecen", "suena parecida", "es igual que", "esta copiada", "es un plagio", "es plagio"}) && c.any({"otra", "alguna", "a una", "a la de", "que otra", "otra cancion", "alguna cancion", "plagio", "copiada"});
    if (its) return c.done(), say("Eso no lo puedo saber: no conozco otras canciones ni las busco. Si la base te la he hecho yo, es original: no sale de ninguna canción."), true;
    const bool theirs = c.any({"referencia", "otra cancion", "una de", "la de", "las de", "un tema de", "una cancion de", "esta cancion que", "la cancion que", "una cancion que", "el tema que", "un tema que"});
    if (c.verb({Do::Compare}) && std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Compare && (x.order || x.infinitive); }) && (theirs || c.has("con")) && !c.any({"antes", "original", "lo de antes"}))
        return no("Con otra canción no la comparo. Sí puedo medir lo fuerte que suena la tuya y decirte cuánto le falta para las de Spotify.", {{"Medir el volumen", "¿suena igual de fuerte que las de Spotify?"}});
    if (c.has("referencia") && c.verb({Do::Add, Do::Play, Do::Hear, Do::Want, Do::Make})) {
        while (next() && next()->size() <= 6 && next()->any({"la mia", "el mio", "la nuestra", "para ver", "para comparar"})) ++i_, cl_[i_].done();
        return no("No tienes ninguna canción de referencia aquí. Impórtala en su propia pista y ponla en solo para oírla; quita el solo para volver a la tuya. Antes de exportar, silencia esa pista.", {{"Importarla", "importa un audio"}});
    }
    if (c.any({"como esta cancion", "como la cancion que", "como una cancion que", "como un tema que", "igual que esta cancion", "como este tema", "como el tema que", "como la referencia"}) && (c.verb({Do::Sound, Do::Make, Do::Want, Do::Leave})) && !ctx_.song)
        return no("Copiar el sonido de otra canción todavía no lo hago. Sí mezclarla y ponerla al volumen de las que oyes en Spotify.", {{"Mezclarla y masterizarla", "mezcla la canción"}, {"Medir el volumen", "¿suena igual de fuerte que las de Spotify?"}});
    // "el sonido de los 2000, tipo reguetón viejo": ¿una base así, o ese color?
    if (c.any({"el sonido de los", "sonido de los", "sonido de", "el sonido"}) && c.verb({Do::Want, Do::Make, Do::Add}) && c.first(Kind::Style)) {
        const Token* const y = c.first(Kind::Style);
        const std::string style = said(c, size_t(y - c.t.data()), c.size());
        return no("¿Una base así, o que lo que ya tienes suene más antiguo?", {{"Hacer una base así", "hazme una base de " + style}, {"Que suene más antiguo", "más cuerpo en la mezcla"}});
    }
    if (std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::Compare && (x.order || x.infinitive); }) || c.any({"antes y despues", "el antes y el despues"}))
        return no("Para oír cómo estaba antes, deshaz y vuelve a rehacer: así comparas.", {{"Deshacer", "deshaz"}, {"Rehacer", "rehaz"}});
    if (c.any({"video", "videos", "videoclip", "portada", "foto", "imagen", "caratula", "logo", "subtitulos"}) && c.verb({Do::Make, Do::Add, Do::Want, Do::Fix, Do::Take, Do::Change}))
        return no("Solo trabajo con el sonido: ni vídeos ni portadas. La canción sí te la dejo lista.", {{"Mezclar y masterizar", "deja la canción lista"}});
    if ((c.verb({Do::Search}) && !c.any({"fallo", "fallos", "error", "errores", "problema", "problemas", "ruido", "mejor"})) || (c.any({"internet", "google"}) && c.verb({Do::Export, Do::Take, Do::Add, Do::Down, Do::Want, Do::Import})))
        return no("No busco nada en internet. Si tienes el enlace, pégamelo y lo abro en «Audio desde enlaces». Y si quieres una base, te la hago yo.", {{"Hazme una instrumental", "hazme una instrumental"}});
    // "quita la IA", sin más y con una instrumental: la versión que ha tocado la IA. Lo que no se hace es esconder que la hay.
    if (!ctx_.beat.empty() && c.size() <= 4 && c.any({"la ia"}) && c.verb({Do::Remove}) && !c.has("no") && !(next() && next()->any({"no", "sin que", "detecten", "detecte", "detector", "note", "noten", "distrokid", "spotify"})) && aiMusic(c)) return true;
    const bool made = c.any({"ia", "inteligencia artificial", "suno"}), trace = c.any({"rastro", "rastros", "huella", "huellas", "marca de agua", "note", "noten", "descubran", "descubra", "pillen", "pille", "disimula", "disimular", "camufla", "camuflar"});
    if ((made && trace) || (c.any({"detector", "detecten", "detecte", "que es ia", "hecha con ia", "hecho con ia", "la ia"}) && c.any({"no", "sin que", "quita", "quitale", "borra", "ocultar", "esconder", "que no"})))
        return no("Eso no lo hago. Al publicar una canción con una voz hecha por ordenador hay que decirlo: las plataformas lo preguntan.");
    if (c.any({"vinilo", "vinilos"}) && !c.verb({Do::Remove}) && !c.has("pista")) return no("El ruido de vinilo se toca en una pista, como un instrumento. O puedo darle un color antiguo a todo.", {{"Una pista de vinilo", "crea una pista de ruido de vinilo"}, {"Como una radio antigua", "que suene como una radio antigua"}, {"Más cálido", "más cuerpo en la mezcla"}});
    if (c.any({"automatiza", "automatizar", "automatizame", "automatizacion"})) {
        return no("Esa curva se dibuja a mano: el botón A de la pista. Por partes lo hago yo.", {{"Subirla en el estribillo", "sube " + who() + " en el estribillo"}, {"Bajarla en la estrofa", "baja " + who() + " en la estrofa"}});
    }
    if (c.any({"filtro", "filtros"}) && !c.verb({Do::Remove}) && !c.first(Kind::Tone) && !c.first(Kind::Section)) return no("¿Qué filtro?", {{"Como por teléfono", "ponle efecto de teléfono a " + who()}, {"Como debajo del agua", "ponle efecto submarino a " + who()}});
    // El eco del cuarto donde se grabó: "se oye mucho el cuarto", "la voz suena como metida en un baño", "grabé en mi cuarto y rebota mucho"
    const Token *room = c.first(Kind::Place, "chico"), *hall = c.first(Kind::Place, "grande");
    const bool told = !c.verb({Do::Want}) && (c.any({"parece", "parezco", "esta", "quedo", "queda", "grabe", "grabado", "grabada"}) || std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return (x.verb == Do::Sound || x.verb == Do::Hear) && !x.wish && !x.infinitive; }));
    const bool asked = std::any_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb != Do::None && (x.wish || (x.order && !tellsOnly(x.verb))); });
    const bool like = c.any({"en un", "en una", "como en", "en mi", "en el"});
    const bool noisy = c.any({"ventilador", "aire acondicionado", "ruido", "ruidos", "zumbido", "perro", "perros", "nevera", "calle", "coches", "trafico", "motor", "vecino", "vecina", "vecinos", "madre", "padre", "gente", "tele", "television", "moto", "motos", "lluvia"});   // lo que se oye es eso, no el cuarto
    if (!noisy && !c.first(Kind::Section) && !c.first(Kind::Fx, "reverb") && ((room && !c.verb({Do::Want, Do::Add, Do::Make, Do::Record}) && (c.verb({Do::Hear, Do::Remove, Do::Sound}) || c.any({"tiene", "hay", "mucho", "mucha"})) && !like) || ((room || hall) && told && !asked && like))) {
        const std::string n = who();
        while (next() && next()->size() <= 4 && hits(*next()).empty() && (next()->any({"rebota", "retumba", "hace eco", "se nota", "se oye"}) || next()->verb({Do::Boom}))) ++i_, cl_[i_].done();
        const ProducerTrack* const t = track(!group(producerNormalize(n)).empty() ? group(producerNormalize(n))[0] : lead());
        std::vector<Option> o = {{"Callarlo entre frases", "ponle una puerta de ruido a " + n}};
        if (hall && t && (!t->fx || !lacksFx(t->id, "reverb"))) {   // puede ser la reverb que lleva puesta
            o.insert(o.begin(), {"Menos reverb en " + inQuotes(t->name), "menos reverb en " + t->name});
            return no("Si es la reverb que lleva puesta, se la bajo. Si ese eco ya venía en la grabación, no se puede quitar del todo: solo callarlo entre frase y frase.", o);
        }
        return no("Ese eco está grabado con la voz y no se puede quitar del todo. Puedo callarlo entre frase y frase. Si la grabas otra vez, ponte más cerca del micro y con mantas o cortinas alrededor.", o);
    }
    if (c.any({"colaboracion", "colabo", "feat", "featuring"}) && c.has("con")) return no("Una voz solo se puede usar con permiso de su dueño. Con la tuya, o con la de alguien que te lo dé por escrito, sí.", {{"Entrenar mi voz", "entrena mi voz"}, {"Mis voces", "abre mis voces"}});
    // La voz de otra persona: "ponme la voz de Shakira", "cambia mi voz por la de otro"
    if (const size_t k = std::min({c.find("la voz de"), c.find("voz de"), c.find("la de")}); k < c.size() && !c.first(Kind::Chain) && c.first(Kind::Track, "voz")) {
        size_t at = k + (c.t[k].w == "la" && c.t[k + 1].w == "voz" ? 3 : 2);
        while (at < c.size() && (c.t[at].w == "un" || c.t[at].w == "una" || c.t[at].w == "el" || c.t[at].w == "la" || c.t[at].w == "mi")) ++at;
        const bool person = at < c.size() && (!artistIn(said(c, at, c.size())).empty() || (c.t[at].verb == Do::None && (c.t[at].kind == Kind::None || c.t[at].kind == Kind::Plain || c.t[at].w == "otra" || c.t[at].w == "otro" || c.t[at].w == "alguien")));
        if (person && (c.verb({Do::Add, Do::Make, Do::Want, Do::Convert, Do::Change, Do::Duplicate, Do::Sing, Do::Train})))
            return no("Una voz solo se puede usar con permiso de su dueño. Con la tuya, o con la de alguien que te lo dé por escrito, sí.", {{"Entrenar mi voz", "entrena mi voz"}, {"Mis voces", "abre mis voces"}});
    }
    return false;
}

// "qué bonita ha quedado", "te quedó brutal", "me encanta cómo suena": está contento. "Que quede bonita" lo pide, y "ha quedado muy baja" se queja.
static bool praises(const Clause& c) {
    static const Set nice = {"bonita", "bonito", "bien", "genial", "brutal", "preciosa", "precioso", "guapa", "guapo", "chula", "chulo", "increible", "espectacular", "perfecta", "perfecto", "linda", "lindo", "chida", "chido", "bacana", "bacano", "hermosa", "hermoso", "buenisima", "buenisimo", "impresionante", "divina", "divino", "joya", "maravilla", "lujo", "rica", "rico", "guay", "mejor", "cabrona", "cabron", "chimba", "chevere", "durisima", "durisimo"};
    static const Set light = {"que", "te", "ha", "han", "me", "la", "lo", "le", "se", "esta", "quedado", "quedo", "quedando", "va", "ya", "muy", "super", "re", "tan", "asi", "de", "una", "un", "todo", "cancion", "tema", "como", "suena", "oye", "encanta", "gusta", "ahora", "pero", "bro", "tio", "mano", "gracias", "ahi", "si", "eso", "oh", "ay", "wow"};
    const bool result = c.any({"ha quedado", "te ha quedado", "quedo", "te quedo", "esta quedando", "va quedando", "como suena", "como ha quedado"});
    return result && std::any_of(c.t.begin(), c.t.end(), [&](const Token& x) { return nice.count(x.w) > 0 || x.w == "encanta"; }) && std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) { return nice.count(x.w) || light.count(x.w); });
}

bool Reader::smallTalk(Clause& c) {
    // "no has hecho nada", "suena peor", y con la conversación recién empezada: lo que haya hecho, o que aún no ha tocado nada
    if (const bool worse = c.any({"suena peor", "esta peor", "quedo peor", "ha quedado peor", "se oye peor", "peor que antes"}), nothing = c.any({"no has hecho nada", "no hiciste nada", "no hizo nada", "no ha hecho nada", "no funciono", "no ha funcionado", "no cambio nada", "no ha cambiado nada", "no sirvio", "no ha servido", "sigue igual"}); (worse || nothing) && cl_.size() == 1 && !c.question && c.size() <= 6 && hits(c).empty() && ctx_.hasProject) {
        const std::vector<Talk::Deed> did = talk_.deeds(ctx_);
        c.done();
        const std::string last = did.empty() ? std::string("Yo todavía no he cambiado nada en esta canción.") : "Lo último que hice: " + did.back().text + ".";
        if (worse) return ask(last + " ¿Deshago lo último?", {{"Sí, deshazlo", "deshaz"}, {"Elegirlo en el historial", "abre el historial"}, {"Escucharla y decirte qué falla", "escucha la canción"}}), true;
        return ask(last + " ¿Qué hago?", {{"Escucharla y decirte qué falla", "escucha la canción"}, {"Mezclarla y masterizarla", "mezcla la canción"}, {"Deshacer lo último", "deshaz"}}), true;
    }
    const auto says = [&](const std::string& t) {
        c.done();
        if (r_.plan.reply.empty()) say(t);
        return true;
    };
    if ((c.verb({Do::Help}) && c.size() <= 2) || c.any({"ayuda", "que puedes hacer", "que sabes hacer", "como funcionas", "que te puedo pedir", "que cosas haces", "que puedo hacer", "que puedo pedirte", "que se puede hacer"})) {
        says(producerHelp());
        r_.ask = Question{"", {{"Mezcla la canción", "mezcla la canción"}, {"Hazme una instrumental", "hazme una instrumental"}, {"Canción desde mi letra", "abre canción desde la letra"}}};
        return true;
    }
    if (cl_.size() == 1 && c.size() <= 5 && (c.any({"has terminado", "has acabado", "ya acabaste", "ya terminaste", "terminaste", "acabaste", "ya has terminado", "ya has acabado"}))) return says("Sí, ya está. ¿Qué más hacemos?");
    if (cl_.size() == 1 && c.size() <= 4 && c.any({"cuanto falta", "cuanto queda", "cuanto tarda", "cuanto vas a tardar", "falta mucho", "queda mucho", "cuanto te queda"}) && hits(c).empty()) return says("Ahora mismo no estoy haciendo nada. Cuando trabajo en algo, aquí abajo sale cuánto lleva.");
    if (c.any({"por donde empiezo", "me he perdido", "me perdi", "estoy perdido", "estoy perdida", "me he liado", "como empiezo", "por donde empezamos", "no se que hacer", "no se por donde", "no entiendo nada", "no me entero de nada", "no me entero", "no entiendo esto", "no se usar esto", "no se como va esto", "como funciona esto", "como va esto", "como se usa esto", "como se usa", "como uso esto", "como funciona el programa", "como va el programa", "que hago aqui", "que se hace aqui"}) && !c.first(Kind::Fx) && hits(c).empty()) {
        c.done();
        if (r_.ask) return true;
        return ask("Depende de lo que tengas:", {{"Tengo una letra", "abre canción desde la letra"}, {"Quiero una base", "hazme una instrumental"}, {"Tengo un beat o una voz", "importa un audio"}, {"Ya está grabada", "mezcla la canción"}}), true;
    }
    if (c.any({"quien eres", "como te llamas", "eres una ia", "eres un robot", "eres una persona", "eres persona", "eres humano", "eres humana", "eres real", "eres de verdad", "eres una maquina", "eres un bot", "eres un programa", "eres alguien", "hay alguien detras", "quien te hizo", "quien te creo", "para que sirves", "que eres"}) || (c.size() <= 4 && c.any({"que es esto"}) && talk_.said_.empty())) return says("Soy SURGE PRODUCER, el asistente de este programa. Entiendo lo que me pides y lo hago con sus propias herramientas, aquí en tu ordenador.");
    static const Set hello = {"hola", "buenas", "hey", "ey", "klk", "epa", "saludos", "buenos", "dias", "tardes", "noches", "que", "tal", "como", "estas", "bro", "tio", "hay", "pasa", "hermano", "a", "todos"}, thanks = {"gracias", "muchas", "mil", "crack", "maquina", "grande", "eres", "un", "una", "el", "mejor", "genio", "muy", "bien", "te", "quiero"};
    const auto all = [&](const Set& s) { return std::all_of(c.t.begin(), c.t.end(), [&](const Token& x) { return s.count(x.w) > 0; }); };
    if (cl_.size() == 1 && c.size() <= 6 && c.any({"como estas", "como te va", "como andas", "como andamos", "como vas", "como te encuentras", "que tal estas", "que tal andas", "como tu esta", "como tu estas", "como esta usted", "todo bien", "que onda", "que hubo", "que mas pues", "que pasa tio", "que pasa bro", "que me cuentas", "que lo que", "klk que hay", "klk como", "hola como"}) && hits(c).empty()) return says("¡Bien, con ganas! ¿Qué hacemos con la canción?");
    if (cl_.size() == 1 && c.size() <= 4 && c.any({"estas ahi", "sigues ahi", "me lees", "me oyes", "me escuchas", "me estas escuchando", "hay alguien"}) && hits(c).empty()) return says("Aquí estoy. Dime qué hacemos con la canción.");
    if (cl_.size() == 1 && c.size() <= 5 && c.any({"esta fallando", "hay un error", "me sale un error", "me da error", "da error", "esto falla", "me falla", "esto no va", "no va", "no me deja", "no me va", "no tira", "algo falla"}) && !c.verb({Do::Record, Do::Open, Do::Save, Do::Export, Do::Import, Do::Hear, Do::Play, Do::Up, Do::Down, Do::Add}) && hits(c).empty() && !c.first(Kind::Fx) && !c.first(Kind::Tone)) {
        if (!needProject()) return true;
        c.done();
        return ask("¿Qué es lo que falla?", {{"No se oye nada", "no se oye nada"}, {"No me graba", "no me deja grabar"}, {"Va a tirones", "va a tirones"}, {"La canción suena mal", "escucha la canción"}}), true;
    }
    if (cl_.size() == 1 && c.any({"el boton de grabar", "para grabar", "el boton rojo"}) && c.any({"donde", "cual es"})) {
        if (!needProject()) return true;
        c.done();
        return ask("El de grabar es el del círculo, arriba, al lado de reproducir y parar. ¿Empiezo yo?", {{"Sí, graba", "graba mi voz"}, {"Elegir el micrófono", "abre los ajustes de audio"}}), true;
    }
    if (cl_.size() == 1 && c.size() <= 4 && (c.any({"que haces", "que andas haciendo"}) || (c.size() == 1 && c.t[0].w == "haces")) && hits(c).empty()) return says("Aquí, esperando a que me digas qué hacemos con la canción.");
    if (cl_.size() == 1 && all(hello) && c.any({"hola", "buenas", "hey", "ey", "klk", "epa", "saludos", "buenos dias", "buenos", "que pasa", "que hay"})) return says("¡Hola! Dime qué hacemos con la canción.");
    if (c.size() <= 6 && c.any({"gracias", "crack", "maquina", "genio", "eres el mejor", "te quiero"}) && all(thanks)) return cl_.size() == 1 ? says("A ti. ¿Qué más hacemos?") : (c.done(), true);
    if (cl_.size() == 1 && c.size() <= 5 && !c.has("no") && !c.question && !c.verb({Do::Want}) && ((c.verb({Do::Like}) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.noun() || x.verb == Do::Can || x.w == "mas" || x.w == "gustaria"; })) || c.any({"que guapo", "que bonito", "que rico", "que chulo", "que duro", "que brutal", "que bueno", "que fino", "que chimba", "que padre", "que chido"}))) return says("Me alegro. ¿Qué más hacemos?");   // "me encanta", "qué guapo quedó"
    // "quiero hacer una canción", y no hay ninguna
    if (cl_.size() == 1 && c.size() <= 4 && c.verb({Do::Make}) && c.any({"hacer musica", "hacer canciones", "hacer una musica"})) return c.done(), ask(ctx_.hasProject && tracks_.empty() ? "La canción está vacía. ¿Por dónde empezamos?" : "¿Por dónde empezamos?", starts()), true;
    if (ctx_.hasProject && !tracks_.empty() && cl_.size() == 1 && c.size() <= 4 && c.t[0].verb == Do::Make && c.t[0].order && c.any({"una cancion", "un tema", "una rola", "un temazo"}) && !c.first(Kind::Style) && !c.first(Kind::Tone) && c.t.back().verb == Do::None && (c.t.back().kind == Kind::All || c.t.back().kind == Kind::Filler)) return c.done(), ask("¿Una nueva, o seguimos con la que está abierta?", {{"Una nueva", "proyecto nuevo"}, {"Hacer aquí una instrumental", "hazme una instrumental"}, {"Desde mi letra", "abre canción desde la letra"}}), true;
    if (ctx_.hasProject && cl_.size() == 1 && c.size() <= 5 && c.verb({Do::Make}) && c.verb({Do::Want}) && c.any({"hacer una cancion", "hacer un tema", "hacer una rola", "hacer un temazo", "hacer mi cancion"})) return c.done(), ask("¿Una nueva, o seguimos con la que está abierta?", {{"Una nueva", "proyecto nuevo"}, {"Hacer aquí una instrumental", "hazme una instrumental"}, {"Desde mi letra", "abre canción desde la letra"}}), true;
    if (cl_.size() == 1 && ((!ctx_.hasProject && c.size() <= 6) || ((!ctx_.hasProject || tracks_.empty()) && c.size() <= 9 && c.any({"con mi", "para mi", "con un", "con una", "con mis", "para mis"}))) && c.verb({Do::Make, Do::Want, Do::Begin}) && c.any({"una cancion", "un tema", "una rola", "un temazo", "mi cancion"}) && !c.first(Kind::Style) && !c.verb({Do::Record, Do::Open, Do::Import}) && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return (x.kind == Kind::None && x.verb == Do::None) || x.kind == Kind::Tone; })) {
        c.done();
        std::vector<Option> o = starts();
        return ask("¿Por dónde empezamos?", o), true;
    }
    if (cl_.size() == 1 && ((c.any({"cuanto me dan", "cuanto dan", "cuanto me pagan", "cuanto pagan", "cuanto paga", "cuanto gano", "cuanto se gana", "cuanto cobro", "cuanto me pagarian"})))) return says("De eso no sé: lo mío es tu canción.");
    if (c.any({"donde estan mis canciones", "donde estan mis temas", "donde estan mis proyectos", "donde estan las canciones", "mis canciones guardadas", "no encuentro mi cancion", "no encuentro la cancion", "no encuentro mis canciones", "no encuentro mi tema", "no encuentro el proyecto", "no encuentro mi proyecto", "no aparece mi cancion"})) return c.done(), ask("Cada canción es una carpeta dentro de la de proyectos. Te la abro para elegir una.", {{"Abrir una canción", "abre un proyecto"}, {"Abrir la última", "abre la última canción"}}), true;
    if (c.any({"he perdido la cancion", "he perdido todo", "perdi la cancion", "se me ha borrado", "se me borro", "se ha borrado", "se borro todo", "ha desaparecido", "se me perdio", "se me ha perdido"}) && hits(c).size() <= 1 && !c.first(Kind::Section)) {
        c.done();
        return ask("Tranquilo: nada se borra sin preguntarte. Si ha sido un cambio, se deshace; si es la canción entera, estará en la lista. Además, dentro de su carpeta hay copias, en «Backups».", {{"Deshacer lo último", "deshaz"}, {"Ver mis canciones", "abre un proyecto"}, {"Abrir el historial", "abre el historial"}}), true;
    }
    if (c.any({"se cerro", "se me cerro", "se apago", "se cayo", "se colgo", "se me colgo"}) && hits(c).size() <= 1 && !c.first(Kind::Section)) return says("Vaya. Al abrir el programa te ofrece recuperar lo que tenías a medias. Además, dentro de la carpeta de cada canción hay copias, en «Backups».");
    if (c.any({"como se llama", "como le puse", "que nombre tiene", "que nombre le puse", "cual es el nombre"}) && (c.any({"cancion", "tema", "proyecto", "esto", "esta"}) || c.size() <= 3) && ctx_.hasProject) {
        says(ctx_.name.empty() ? "Todavía no tiene nombre." : "Se llama " + inQuotes(ctx_.name) + ".");
        r_.ask = Question{"", {{"Cambiarle el nombre", "cámbiale el nombre a la canción"}}};
        return true;
    }
    if (cl_.size() == 1 && c.size() <= 7 && c.any({"que nombre le pongo", "que nombre le pondrias", "como la llamo", "como lo llamo", "que titulo le pongo", "como la titulo", "como la llamarias", "un nombre para"}) && ctx_.hasProject) {
        c.done();
        topic_ = "nombre";
        return ask("El título lo pones tú, que sabes de qué va. Escríbelo aquí y se lo cambio."), true;
    }
    // El título lo pone la persona
    if ((c.verb({Do::Name}) || c.any({"nombre", "titulo"})) && c.any({"a la cancion", "al tema", "a esta cancion", "a mi cancion", "la cancion", "el tema"}) && !c.first(Kind::Title) && (c.verb({Do::Add, Do::Tell, Do::Make, Do::Want, Do::Name})) && (c.any({"no se me ocurre", "un nombre", "algun nombre", "ninguno", "un titulo", "tu"}) || c.size() <= 5)) {
        c.done();
        while (next() && next()->has("no")) ++i_, cl_[i_].done();
        if (!r_.ask) topic_ = "nombre";
        return ask("El título lo pones tú, que sabes de qué va. Escríbelo aquí y se lo cambio."), true;
    }
    if (cl_.size() == 1 && c.size() <= 4 && c.any({"adios", "chao", "chau", "bye", "hasta luego", "hasta manana", "nos vemos", "buenas noches"})) return says("Hasta luego. Guarda la canción antes de cerrar.");
    if (cl_.size() == 1 && c.size() <= 4 && hits(c).empty() && (c.any({"espera", "esperame", "esperate", "aguanta", "aguantame", "bancame", "dame un momento", "dame un segundo", "dame un minuto", "espera un momento", "ahora vengo", "ahora vuelvo"})) && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.kind != Kind::Fx && x.kind != Kind::Tone && x.kind != Kind::Section; })) return says("Vale, aquí estoy.");
    if (cl_.size() == 1 && c.size() <= 4 && !c.question && hits(c).empty() && !c.has("no") && (c.any({"esa si", "ese si", "esta si", "este si", "esa mola", "esa me gusta", "ese me gusta", "esta me gusta", "este me gusta", "esa es", "ese es"}) || (c.size() == 1 && (c.t[0].w == "ya" || c.t[0].w == "listo" || c.t[0].w == "lista")))) return says("Vale. ¿Qué más hacemos?");
    if (cl_.size() == 1 && c.size() <= 4 && c.any({"te amo", "te adoro", "te como", "te quiero"})) return says("A ti. ¿Qué más hacemos?");
    if (cl_.size() == 1 && c.any({"sabes de musica", "te gusta la musica", "sabes de esto"})) return says("De mezclar, afinar y hacer bases, sí. Dime qué hacemos con la canción.");
    if (cl_.size() == 1 && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.w.size() >= 4 && x.w.find_first_not_of("jaeihu") == std::string::npos && (x.w.find('j') != std::string::npos || x.w.find('h') != std::string::npos); })) return says("Ja, ja. ¿Qué hacemos con la canción?");
    if (cl_.size() == 1 && c.size() <= 6 && c.any({"comemos", "cenamos", "que como hoy", "que ceno", "que hay de comer", "que hay para cenar", "que me pongo"})) return says("De eso no sé: lo mío es tu canción.");
    if (cl_.size() == 1 && c.size() <= 6 && c.any({"vete a la mierda", "vete al carajo", "vete al diablo", "a la mierda", "que te den", "eres una mierda", "eres un inutil", "eres un desastre", "subnormal", "gilipollas", "imbecil", "idiota", "pendejo", "no vales para nada", "no sirves para nada"}) && hits(c).empty()) return says("Perdona. Dime la pista y qué le pasa, con tus palabras, y lo intento otra vez.");
    if (c.any({"no entiendes", "no me entiendes", "no te enteras", "eres malo", "eres muy malo", "eres tonto", "inutil", "no sirves", "no vales", "no vale para nada", "no sirve para nada", "no tienes ni idea"})) return says("Perdona. Dime la pista y qué le pasa, con tus palabras, y lo intento otra vez.");
    if (c.size() <= 3 && !c.question && ((c.t[0].verb == Do::Mute && c.t[0].clitic == "te") || c.t[0].w == "silencio" || c.t[0].w == "shh" || c.t[0].w == "chito" || c.t[0].w == "quieto") && std::all_of(c.t.begin() + 1, c.t.end(), [](const Token& x) { return x.kind == Kind::Filler || x.w == "silencio"; })) {   // con la canción sonando, es que se pare
        if (!ctx_.playing) return says("Vale.");
        c.done();
        step("transport.stop", "", "Parar");
        return act(Act::Kind::Other), true;
    }
    if (c.question && c.any({"puedo", "se puede"}) && c.any({"ya", "asi"}) && c.verb({Do::Publish, Do::Up, Do::Take, Do::Share})) return false;   // si está para sacarla: se escucha
    if (!c.question && c.size() <= 6 && praises(c)) return cl_.size() == 1 || std::all_of(cl_.begin(), cl_.begin() + long(i_), [&](const Clause& x) { return x.any({"gracias"}); }) ? says("Me alegro. ¿Qué más hacemos?") : (c.done(), true);
    if (c.size() <= 2 && !c.question && c.first(Kind::Nice) && std::all_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb == Do::None && (x.kind == Kind::Nice || x.kind == Kind::Filler || x.kind == Kind::Degree); }) && !c.any({"mas", "menos"})) return says("Me alegro. ¿Qué más hacemos?");   // "brutal"
    if (c.any({"dame ideas", "alguna idea", "ideas para", "que mas puedo hacer", "que mas hago", "no se que mas hacer"}) || (c.size() <= 2 && c.t.back().w == "ideas") || (c.size() <= 3 && c.any({"ahora que", "que mas"}) && c.t.back().w != "da" && std::none_of(c.t.begin(), c.t.end(), [](const Token& x) { return x.verb != Do::None; }))) {
        c.done();
        std::vector<Option> o;
        for (const std::string& x : examples(ctx_))
            if (o.size() < 6) o.push_back({x, x});
        return ask("Prueba con una de estas:", o), true;
    }
    if (c.any({"derechos", "copyright", "autoria", "vender", "venderla", "monetizar", "monetizarla", "ganar dinero"}) || (c.any({"puedo", "podria"}) && (c.verb({Do::Publish}) || c.has("publicarla"))))
        return says("La música que hago no lleva grabaciones ni melodías de nadie: puedes publicarla. Un beat que traigas de fuera o la voz de otra persona necesitan su permiso. Y si canta una voz hecha por ordenador, al publicarla hay que decirlo.");
    if ((cl_.size() == 1 && c.any({"cuanto cuesta", "es gratis", "que precio", "el precio", "chiste", "que tiempo hace", "el tiempo que hace", "que tiempo hara", "el tiempo de manana", "que hora es", "como se dice", "como se traduce", "futbol", "receta", "politica", "quiero ser", "que calor", "que frio", "hace calor", "hace frio", "la vida es"})) || (cl_.size() == 1 && c.size() <= 4 && c.verb({Do::Make}) && c.any({"famoso", "famosa", "rico", "rica", "millonario", "millonaria"}))) return says("De eso no sé: lo mío es tu canción.");
    return false;
}

std::vector<std::string> examples(const ProducerContext& c) {
    const bool full = std::any_of(c.tracks.begin(), c.tracks.end(), [](const ProducerTrack& t) { return t.hasClips; });
    const bool voice = std::any_of(c.tracks.begin(), c.tracks.end(), [](const ProducerTrack& t) { return t.hasClips && !t.instrument && isVocalRole(t.role); });
    std::vector<std::string> v;
    if (c.song && c.web) v = {"Más lenta y con piano", "Otra melodía para el estribillo", "Crea una pista para grabar mi voz", "Cambia la letra", "¿Qué tal suena?"};   // ahí no canta
    else if (c.song) v = {"Cántala", "Otra toma del estribillo", "Más lenta y con piano", "Otra melodía para el estribillo", "La música más bajita"};
    else if (!c.beat.empty()) v = {"Más triste y sin piano", "Cambia solo la melodía", "Hazla más larga", "Crea una pista para grabar mi voz", "Déjala lista para Spotify"};
    else if (voice) v = {"Mezcla la canción", "Sube un poco la voz", "El beat tapa la voz", "Ponle eco a la voz", "Quita las respiraciones", "¿Qué tal suena?"};
    else if (full) v = {"¿En qué tono está?", "Crea una pista para grabar mi voz", "Más graves", "Déjala lista para Spotify"};
    else v = {"Hazme un trap triste a 140 con guitarra", "Quiero una canción con mi letra", "Quiero grabar mi voz", "Importa un audio", c.web ? "Hazme un reggaetón romántico" : "Entrena mi voz"};   // en un navegador no se entrena
    if (full) v.push_back("Expórtala en MP3");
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
