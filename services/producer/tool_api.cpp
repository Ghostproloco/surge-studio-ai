// SURGE PRODUCER · API de herramientas. Ver tool_api.h.
#include "services/producer/tool_api.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <map>

#include "json.hpp"
#include "services/compose/compose.h"
#include "services/producer/language_internal.h"

namespace surge {

using nlohmann::json;
using lang::decibels, lang::inQuotes, lang::number, lang::spoken;
using Strs = std::vector<std::string>;

namespace {

// Los valores de una llamada, ya comprobados.
struct Args {
    std::map<std::string, double> n;
    std::map<std::string, std::string> s;
    std::map<std::string, bool> b;
    std::map<std::string, ProducerTrack*> t;
    bool has(const std::string& k) const { return n.count(k) || s.count(k) || b.count(k) || t.count(k); }
    double num(const std::string& k, double def = 0) const { return n.count(k) ? n.at(k) : def; }
    std::string text(const std::string& k) const { return s.count(k) ? s.at(k) : std::string(); }
    bool yes(const std::string& k) const { return b.count(k) && b.at(k); }
    std::string who(const char* k = "track") const { return inQuotes(t.at(k)->name); }
};

// Lo que sale de una llamada: sus pasos (ninguno: ya está así), o por qué no se puede.
struct Made {
    std::vector<ProducerStep> steps;
    std::string error;
};
Made one(const std::string& command, const std::string& arg, const std::string& text) { return {{{command, arg, text}}, {}}; }
Made no(const std::string& why) { return {{}, why}; }
using Build = std::function<Made(const Args&, const ProducerContext&)>;

struct Entry {
    ToolSpec spec;
    Build build;
};

using T = ToolParamType;
ToolParam P(const std::string& name, ToolParamType type, const std::string& desc, double mn = 0, double mx = 0) {
    ToolParam p;
    p.name = name;
    p.type = type;
    p.description = desc;
    p.min = mn;
    p.max = mx;
    return p;
}
ToolParam C(const std::string& name, const std::string& desc, Strs choices) {
    ToolParam p = P(name, T::Choice, desc);
    p.choices = std::move(choices);
    return p;
}
ToolParam text(const std::string& name, const std::string& desc, size_t most, bool lines = false) {
    ToolParam p = P(name, T::Text, desc);
    p.maxLength = most;
    p.lines = lines;
    return p;
}
ToolParam optional(ToolParam p) {
    p.required = false;
    return p;
}
ToolParam trackP(const char* name = "track", const char* desc = "Nombre exacto de la pista (o \"@ultima\", la última creada)") { return P(name, T::Track, desc); }

const Strs kFx = {"eq", "compressor", "deesser", "gate", "reverb", "delay", "saturation", "limiter", "tune"};
const Strs kTone = {"brillo", "agudos", "presencia", "dureza", "medios", "caja", "barro", "cuerpo", "graves", "pegada"};

Strs with(Strs v, const char* x) {
    v.push_back(x);
    return v;
}
// El nombre de una parte de la canción tal como está en ella. Vacío si no hay ninguna así.
std::string sectionNamed(const ProducerContext& c, const std::string& asked) {
    for (const ProducerSection& s : c.sections)
        if (producerNormalize(s.name) == producerNormalize(asked)) return s.name;
    return {};
}
Made noSection(const ProducerContext& c, const std::string& asked) {
    std::string all;
    for (const ProducerSection& s : c.sections) all += (all.empty() ? "" : ", ") + s.name;
    return no("No hay ninguna parte " + inQuotes(asked) + (all.empty() ? ": la canción no tiene partes marcadas" : ". Están: " + all));
}

std::vector<Entry> buildCatalog() {
    std::vector<Entry> c;
    // Con un parámetro "track", la pista se elige sola antes de los pasos.
    const auto add = [&](std::string name, std::string desc, std::vector<ToolParam> params, Build b, bool changes = true, bool destructive = false) {
        c.push_back({{std::move(name), std::move(desc), std::move(params), changes, destructive}, std::move(b)});
    };

    // ---- Pistas ----
    add("track_set_volume", "Pone el volumen de una pista en dB", {trackP(), P("db", T::Number, "dB", -60, 6)}, [](const Args& a, auto&) {
        a.t.at("track")->volumeDb = float(a.num("db"));   // los pasos siguientes parten de aquí
        return one("track.set_volume", number(a.num("db")), "Volumen de " + a.who() + " a " + decibels(a.num("db")));
    });
    add("track_adjust_volume", "Sube (positivo) o baja (negativo) una pista tantos dB", {trackP(), P("delta_db", T::Number, "dB que se suman", -24, 24)}, [](const Args& a, auto&) {
        ProducerTrack* t = a.t.at("track");
        if (t->id == "@ultima") return no("track_adjust_volume: usa track_set_volume para una pista nueva");
        const double d = a.num("delta_db"), v = std::clamp(double(t->volumeDb) + d, -60.0, 6.0);
        t->volumeDb = float(v);
        return one("track.set_volume", number(v), (d >= 0 ? "Subir " : "Bajar ") + a.who() + " " + spoken(std::fabs(d)) + " dB (queda en " + decibels(v) + ")");
    });
    add("track_set_pan", "Panorama de una pista: -100 izquierda, 0 centro, 100 derecha", {trackP(), P("pan", T::Number, "-100..100", -100, 100)}, [](const Args& a, auto&) {
        return one("track.set_pan", number(a.num("pan")), a.who() + lang::panText(a.num("pan")));
    });
    add("track_mute", "Silencia (on=true) o vuelve a oír (on=false) una pista", {trackP(), P("on", T::Boolean, "true = en silencio")}, [](const Args& a, auto&) {
        ProducerTrack* t = a.t.at("track");
        if (t->id != "@ultima" && t->mute == a.yes("on")) return Made{};
        t->mute = a.yes("on");
        return one("track.mute", t->mute ? "on" : "off", (t->mute ? "Silenciar " : "Volver a oír ") + a.who());
    });
    add("track_solo", "Pone o quita el solo de una pista", {trackP(), P("on", T::Boolean, "true = en solo")}, [](const Args& a, auto&) {
        ProducerTrack* t = a.t.at("track");
        if (t->id != "@ultima" && t->solo == a.yes("on")) return Made{};
        t->solo = a.yes("on");
        return one("track.solo", t->solo ? "on" : "off", (t->solo ? "Que suene solo " : "Quitar el solo de ") + a.who());
    });
    add("track_rename", "Cambia el nombre de una pista", {trackP(), P("name", T::Text, "Nombre nuevo")}, [](const Args& a, auto&) { return one("track.rename", a.text("name"), a.who() + " pasa a llamarse " + inQuotes(a.text("name"))); });
    add("track_duplicate", "Duplica una pista con sus clips y efectos", {trackP()}, [](const Args& a, auto&) { return one("track.duplicate", "", "Duplicar la pista " + a.who()); });
    add("track_delete", "Borra una pista (se puede deshacer)", {trackP()}, [](const Args& a, auto&) { return one("track.delete", "", "BORRAR la pista " + a.who() + " (se puede deshacer)"); }, true, true);
    add("track_output", "Manda la salida de una pista a un bus o al master", {trackP(), P("bus", T::Bus, "Nombre del bus o \"master\"")}, [](const Args& a, auto&) { return one("track.output", a.text("bus"), a.who() + " sale por " + a.text("bus")); });
    add("track_send_reverb", "Pone reverb en una pista (por el bus de reverb; lo crea si no hay)", {trackP(), optional(P("db", T::Number, "Cuánta, en dB (por defecto -14)", -40, 0))}, [](const Args& a, auto&) {
        return one("track.send_reverb", number(a.num("db", -14)), "Reverb en " + a.who() + " (" + decibels(a.num("db", -14)) + ")");
    });
    add("track_create", "Crea una pista de audio vacía", {P("name", T::Text, "Nombre")}, [](const Args& a, auto&) { return one("track.create", a.text("name"), "Crear la pista " + inQuotes(a.text("name"))); });
    add("track_create_vocal", "Crea una pista de voz, lista para grabar", {P("name", T::Text, "Nombre")}, [](const Args& a, auto&) { return one("track.create_vocal", a.text("name"), "Crear la pista de voz " + inQuotes(a.text("name"))); });
    const auto instrument = [](const std::string& words, std::string& sound) {
        InstrumentType type = InstrumentType::Synth;
        const InstrumentPreset* preset = nullptr;
        if (!findInstrument(words, type, preset)) return false;
        return sound = preset ? preset->name : instrumentInfo(type).name, true;
    };
    const char* const which = "Cualquiera, por su nombre: piano, guitarra, cuerdas, flauta, campanas, 808, sintetizador, sampler, batería...";
    add("track_create_instrument", "Crea una pista de instrumento vacía, para tocarla o escribirle notas", {P("instrument", T::Text, which)}, [instrument](const Args& a, auto&) {
        std::string sound;
        if (!instrument(a.text("instrument"), sound)) return no("No hay ningún instrumento " + inQuotes(a.text("instrument")));
        return one("track.create_instrument", a.text("instrument"), "Crear una pista de " + inQuotes(sound));
    });
    add("track_set_instrument", "Cambia el instrumento de una pista de instrumento", {trackP(), P("instrument", T::Text, which)}, [instrument](const Args& a, auto&) {
        std::string sound;
        if (!instrument(a.text("instrument"), sound)) return no("No hay ningún instrumento " + inQuotes(a.text("instrument")));
        const ProducerTrack* t = a.t.at("track");
        if (t->id != "@ultima" && !t->instrument) return no(a.who() + " es audio grabado: no se le puede cambiar el instrumento");
        return one("track.instrument", a.text("instrument"), a.who() + " pasa a sonar con " + inQuotes(sound));
    });
    add("track_sidechain", "Que una pista baje un momento cada vez que suena otra (el bajo con el bombo)", {trackP(), trackP("source", "La pista que manda")}, [](const Args& a, auto&) {
        const ProducerTrack* from = a.t.at("source");
        if (from->id == a.t.at("track")->id || from->id == "@ultima") return no("La pista que manda tiene que ser otra que ya exista");
        return one("track.sidechain", from->id, a.who() + " baja con cada golpe de " + a.who("source"));
    });

    // ---- Una instrumental o una canción enteras ----
    add("beat_create", "Crea una instrumental entera, o cambia la que hay, con una frase en español", {text("request", "Cómo la quiere la persona, con sus palabras y sin resumir", 300)}, [](const Args& a, auto&) { return one("beat.create", a.text("request"), "Instrumental: " + a.text("request")); });
    add("song_create", "Abre «Canción desde la letra» con la letra y el estilo puestos. La letra la escribe la persona, nunca tú", {text("lyrics", "La letra tal como la ha dado la persona, con sus saltos de línea", 12000, true), optional(text("style", "El estilo, con sus palabras: trap triste con guitarra", 200))},
        [](const Args& a, auto&) { return one("song.open", a.text("style") + "\n" + a.text("lyrics"), "Abrir «Canción desde la letra» con tu letra" + (a.text("style").empty() ? "" : " y este estilo: " + inQuotes(a.text("style")))); }, false);
    const auto song = [](const ProducerContext& x) { return x.song; };
    const char* const noSong = "Esta canción no está hecha desde una letra: primero hay que crearla con song_create";
    add("song_sing", "Canta con la voz entrenada los versos que falten", {}, [=](const Args&, const ProducerContext& x) { return song(x) ? one("song.sing", "", "Cantar los versos que faltan con tu voz entrenada") : no(noSong); });
    add("song_polish", "Que la voz entrenada de la canción suene más natural y menos a robot: la IA la repasa con la misma melodía y la misma letra", {optional(C("what", "otra = otra pasada; antes = oír la de antes; repasada = oír la repasada", {"repasar", "otra", "antes", "repasada"}))}, [=](const Args& a, const ProducerContext& x) {
        const std::string what = a.text("what");
        if (!song(x)) return no(noSong);
        if (what == "antes") return one("song.polish", what, "Que suene la voz de antes, sin repasar");
        if (what == "repasada") return one("song.polish", what, "Que suene la voz repasada por la IA");
        return one("song.polish", what == "otra" ? what : "", "Que la IA repase la voz para que suene más natural");
    });
    add("song_line", "Una parte o una línea de la canción: otra toma, otra melodía u otra letra", {text("where", "Verso 2 | Estribillo | Verso 1, línea 3 | «lo que dice»", 160), C("what", "toma = cantarla otra vez", {"toma", "melodia", "letra"}), optional(text("text", "La letra nueva, si what=letra", 2000, true))},
        [=](const Args& a, const ProducerContext& x) {
            const std::string where = a.text("where"), what = a.text("what");
            if (!song(x)) return no(noSong);
            if (what == "toma") return one("song.again", where, "Cantar otra vez " + inQuotes(where));
            if (what == "melodia") return one("song.melody", where, "Otra melodía para " + inQuotes(where));
            if (a.text("text").empty()) return no("song_line: falta 'text' con la letra nueva");
            return one("song.rewrite", where + "\n" + a.text("text"), "Cambiar la letra de " + inQuotes(where) + " por: " + inQuotes(a.text("text")));
        });
    add("song_change", "Cambia la canción hecha desde la letra con una frase: más lenta, con piano, sin coros, rapeada", {text("request", "El cambio, con palabras de la persona", 200)}, [=](const Args& a, const ProducerContext& x) { return song(x) ? one("song.change", a.text("request"), "Cambiar la canción: " + a.text("request")) : no(noSong); });

    // ---- Componer por piezas: cada una, en una pista nueva en el cursor ----
    add("compose_chords", "Crea acordes en una pista nueva, en la tonalidad de la canción", {optional(text("progression", "Grados (I V vi IV, i VI III VII) o acordes (Am F C G)", 120)), optional(C("rhythm", "Ritmo", {"sostenidos", "blancas", "negras", "corcheas", "arpegio", "tresillo"}))}, [](const Args& a, const ProducerContext& x) {
        const std::string p = a.text("progression"), r = a.text("rhythm");
        int key = 0;
        pitch::Scale scale = pitch::Scale::Major;
        if (!x.key.empty()) pitch::parseKey(x.key, key, scale);
        std::vector<compose::Chord> chords;
        if (std::string why; !p.empty() && !compose::parseProgression(p, key, scale, chords, why)) return no(why);
        return one("compose.chords", p + (r.empty() ? "" : " @" + r), "Crear unos acordes" + (p.empty() ? std::string() : ": " + p) + (r.empty() ? "" : ", en " + r));
    });
    const auto detail = [](const std::string& x) { return x.empty() ? std::string() : " (" + x + ")"; };
    add("compose_bass", "Crea el bajo de esos acordes en una pista nueva", {optional(C("style", "Estilo", {"fundamental", "corcheas", "octavas", "tresillo"}))}, [=](const Args& a, auto&) { return one("compose.bass", a.text("style"), "Crear un bajo" + detail(a.text("style"))); });
    add("compose_drums", "Crea un ritmo de batería en una pista nueva", {C("style", "Estilo", {"reggaeton", "trap", "boombap", "pop", "house", "rock"})}, [](const Args& a, auto&) { return one("compose.drums", a.text("style"), "Crear una batería de " + a.text("style")); });
    add("compose_melody", "Crea una melodía sobre esos acordes en una pista nueva", {optional(C("notes", "Cuántas notas (otra = otra distinta)", {"pocas", "normal", "muchas", "otra"}))}, [=](const Args& a, auto&) { return one("compose.melody", a.text("notes"), "Crear una melodía" + detail(a.text("notes"))); });

    // ---- La voz y los clips ----
    add("edit_strip_silence", "Quita los silencios de los clips de audio de una pista", {trackP()}, [](const Args& a, auto&) { return one("edit.strip_silence", "", "Quitar los silencios de " + a.who()); });
    add("edit_breaths", "Baja o quita las respiraciones de una voz", {trackP(), C("mode", "bajar o quitar", {"bajar", "quitar"}), optional(P("db", T::Number, "dB que se bajan (con mode=bajar)", -40, -1))}, [](const Args& a, auto&) {
        const bool all = a.text("mode") == "quitar";
        return one("edit.breaths", all ? "quitar" : number(std::round(a.num("db", -10))), (all ? "Quitar" : "Bajar " + spoken(std::fabs(std::round(a.num("db", -10)))) + " dB") + " las respiraciones de " + a.who());
    });
    add("edit_split_transients", "Corta los clips de una pista en cada golpe y, si se pide, los pone a tiempo", {trackP(), optional(P("quantize", T::Boolean, "true = mover cada golpe a la cuadrícula"))}, [](const Args& a, auto&) {
        return one("edit.split_transients", a.yes("quantize") ? "cuantizar" : "", "Cortar " + a.who() + " en cada golpe" + (a.yes("quantize") ? " y ponerlos a tiempo" : ""));
    });
    add("edit_align", "Cuadra en el tiempo un doble o unos coros con la voz principal", {trackP(), trackP("guide", "La voz con la que se cuadra")}, [](const Args& a, auto&) {
        const ProducerTrack* g = a.t.at("guide");
        if (g->id == a.t.at("track")->id || g->id == "@ultima") return no("La guía tiene que ser otra pista que ya exista");
        return one("edit.align", g->name, "Cuadrar " + a.who() + " con " + a.who("guide"));
    });
    add("vocal_analyze", "Escucha una voz y dice cómo está: nivel, ruido, eses, respiraciones y tono", {trackP()}, [](const Args& a, auto&) { return one("vocal.analyze", "", "Escuchar " + a.who() + " y decir cómo está"); }, false);
    add("vocal_chain", "Escucha la voz y le pone una cadena de efectos a su medida", {trackP(), C("style", "Estilo", {"urbano", "pop", "rnb", "rap", "podcast"}), optional(P("tune", T::Boolean, "true = con autotune"))}, [](const Args& a, auto&) {
        return one("vocal.chain", a.text("style") + (a.yes("tune") ? " afinar" : ""), "Cadena de voz de " + a.text("style") + (a.yes("tune") ? ", con autotune," : "") + " en " + a.who());
    });
    add("vocal_parts", "Crea dobles o una segunda voz a partir de una voz", {trackP(), C("part", "Qué voz", {"dobles", "tercera", "tercera-abajo", "quinta", "octava-abajo"})}, [](const Args& a, auto&) { return one("vocal.parts", a.text("part"), "Crear " + a.text("part") + " a partir de " + a.who()); });

    // ---- Efectos y color ----
    add("fx_add", "Pone un efecto en una pista", {trackP(), C("effect", "Efecto", kFx)}, [](const Args& a, auto&) { return one("fx.add", a.text("effect"), "Poner " + a.text("effect") + " en " + a.who()); });
    add("fx_remove", "Quita un efecto de una pista, o todos", {trackP(), C("effect", "Efecto", with(kFx, "todos"))}, [](const Args& a, auto&) { return one("fx.remove", a.text("effect"), a.text("effect") == "todos" ? "Quitar todos los efectos de " + a.who() : "Quitar " + a.text("effect") + " de " + a.who()); });
    add("fx_adjust", "Más (positivo) o menos (negativo) de un efecto que ya tiene la pista", {trackP(), C("effect", "Efecto", kFx), P("steps", T::Number, "1 = un poco más; -1 = un poco menos", -3, 3)}, [](const Args& a, auto&) {
        return a.num("steps") == 0 ? Made{} : one("fx.nudge", a.text("effect") + " " + number(a.num("steps")), (a.num("steps") > 0 ? "Más " : "Menos ") + a.text("effect") + " en " + a.who());
    });
    add("tone", "Da (positivo) o quita (negativo) brillo, cuerpo, graves... a una pista", {trackP(), C("quality", "caja = sonido a lata", kTone), P("db", T::Number, "dB", -9, 9)}, [](const Args& a, auto&) {
        return a.num("db") == 0 ? Made{} : one("tone.shape", a.text("quality") + " " + number(a.num("db")), (a.num("db") > 0 ? "Más " : "Menos ") + a.text("quality") + " en " + a.who());
    });
    add("mix_tone", "Lo mismo que tone, en toda la mezcla", {C("quality", "Cualidad", kTone), P("db", T::Number, "dB", -9, 9)}, [](const Args& a, auto&) {
        return a.num("db") == 0 ? Made{} : one("tone.master", a.text("quality") + " " + number(a.num("db")), (a.num("db") > 0 ? "Más " : "Menos ") + a.text("quality") + " en toda la mezcla");
    });

    // ---- Las partes de la canción ----
    add("section_volume", "Sube o baja una parte de la canción, entera o en una sola pista", {text("section", "Nombre exacto de la parte: Estribillo", 64), P("db", T::Number, "dB (-60 = callarla)", -60, 9), optional(trackP())}, [](const Args& a, const ProducerContext& x) {
        const std::string part = sectionNamed(x, a.text("section"));
        if (part.empty()) return noSection(x, a.text("section"));
        return one(a.t.count("track") ? "section.gain" : "section.gain_all", number(a.num("db")) + " " + part, decibels(a.num("db")) + (a.t.count("track") ? " a " + a.who() : std::string()) + " en " + part);
    });
    add("section_action", "Hace algo con una parte de la canción", {text("section", "Nombre exacto de la parte", 64), C("action", "bucle = repetirla en bucle; mitad = dejarla en la mitad", {"ir", "bucle", "repetir", "mitad", "quitar"})}, [](const Args& a, const ProducerContext& x) {
        static const std::map<std::string, std::pair<const char*, const char*>> k = {{"ir", {"section.go", "Ir a "}}, {"bucle", {"section.loop", "Repetir en bucle "}}, {"repetir", {"section.repeat", "Repetir a continuación "}}, {"mitad", {"section.halve", "Dejar en la mitad "}}, {"quitar", {"section.delete", "QUITAR y juntar lo de después: "}}};
        const std::string part = sectionNamed(x, a.text("section"));
        return part.empty() ? noSection(x, a.text("section")) : one(k.at(a.text("action")).first, part, k.at(a.text("action")).second + part);
    });
    add("song_edges", "Cómo empieza y acaba la canción", {C("what", "entrar = que entre poco a poco; apagar = que se vaya apagando", {"entrar", "apagar", "quitar_silencio_inicio", "quitar_silencio_final"}), optional(P("seconds", T::Number, "Segundos (entrar y apagar)", 1, 30))}, [](const Args& a, auto&) {
        const std::string w = a.text("what");
        if (w == "quitar_silencio_inicio") return one("song.trim_start", "", "Quitar el silencio del principio");
        if (w == "quitar_silencio_final") return one("song.trim_end", "", "Quitar el silencio del final");
        const double s = a.num("seconds", w == "entrar" ? 3 : 6);
        return one(w == "entrar" ? "song.fade_in" : "song.fade_out", number(s), (w == "entrar" ? "Que la canción entre poco a poco (" : "Que la canción se vaya apagando al final (") + spoken(s) + " segundos)");
    });
    add("song_cut", "Quita un trozo de la canción, en todas las pistas, y junta lo demás", {P("from", T::Number, "Desde qué segundo", 0, 36000), optional(P("to", T::Number, "Hasta qué segundo; sin él, hasta el final", 0, 36000))}, [](const Args& a, auto&) {
        const double from = a.num("from"), to = a.num("to", -1);
        if (to >= 0 && to <= from) return no("song_cut: 'to' tiene que ser mayor que 'from'");
        return one("song.cut", number(from) + (to < 0 ? " fin" : " " + number(to)), to < 0 ? "Quitar todo lo que hay después de " + lang::clock(from) : "Quitar de " + lang::clock(from) + " a " + lang::clock(to));
    });
    add("track_fill", "Repite una pista hasta el final de la canción", {trackP()}, [](const Args& a, auto&) { return one("track.fill", "", "Repetir " + a.who() + " hasta el final de la canción"); });

    // ---- Buses, mezcla y master ----
    add("bus_create", "Crea un bus vacío, con reverb o con eco", {C("kind", "Tipo", {"vacio", "reverb", "delay"})}, [](const Args& a, auto&) { return one("bus.create", a.text("kind"), "Crear un bus" + (a.text("kind") == "vacio" ? std::string() : " de " + a.text("kind"))); });
    add("bus_output", "Manda la salida de un bus a otro bus o al master", {P("bus", T::Bus, "Bus de origen"), P("to", T::Bus, "Bus de destino o \"master\"")}, [](const Args& a, auto&) {
        return a.text("bus") == "master" ? no("El master no sale por ningún bus") : one("bus.output", a.text("bus") + " > " + a.text("to"), "El bus " + a.text("bus") + " sale por " + a.text("to"));
    });
    add("auto_mix", "Mezcla la canción entera (volumen, cadena de voz y reverb) y, si se pide, la masteriza", {C("target", "Mastering después", {"streaming", "apple", "loud", "podcast", "none"})}, [](const Args& a, auto&) { return one("producer.auto", a.text("target"), lang::goalText("producer.auto", a.text("target"))); });
    add("master_auto", "Masteriza la canción para un destino", {C("target", "streaming = Spotify y YouTube", {"streaming", "apple", "loud", "podcast"})}, [](const Args& a, auto&) { return one("master.auto", a.text("target"), lang::goalText("master.auto", a.text("target"))); });
    add("master_remove", "Quita el mastering", {}, [](auto&, auto&) { return one("master.remove", "", "Quitar el mastering"); });
    add("master_limiter", "Pone un limitador en el master", {}, [](auto&, auto&) { return one("fx.master_limiter", "", "Limitador en toda la mezcla"); });
    add("master_volume", "Volumen general en dB", {P("db", T::Number, "dB", -60, 6)}, [](const Args& a, auto&) { return one("mixer.master_volume", number(a.num("db")), "Volumen general a " + decibels(a.num("db"))); });

    // ---- Proyecto, transporte y archivo ----
    add("project_set_tempo", "Dice a qué tempo va la canción (los audios no cambian de velocidad)", {P("bpm", T::Number, "BPM", 40, 300)}, [](const Args& a, auto&) { return one("project.set_tempo", number(a.num("bpm")), "Tempo a " + spoken(a.num("bpm")) + " BPM"); });
    add("project_speed", "Hace que la canción entera vaya más rápida o más lenta, audios incluidos", {P("bpm", T::Number, "El tempo nuevo", 40, 300)}, [](const Args& a, auto&) { return one("project.speed", number(a.num("bpm")), "Que toda la canción vaya a " + spoken(a.num("bpm")) + " BPM"); });
    add("project_set_key", "Dice en qué tonalidad está la canción (C, F#m, Bbm)", {P("key", T::Text, "Tonalidad")}, [](const Args& a, auto&) {
        const std::string& k = a.s.at("key");
        size_t i = 1;
        const bool letter = k[0] >= 'A' && k[0] <= 'G';
        if (i < k.size() && (k[i] == '#' || k[i] == 'b')) ++i;
        if (i < k.size() && k[i] == 'm') ++i;
        return letter && i == k.size() ? one("project.set_key", k, "Tonalidad: " + lang::keyText(k)) : no("Esa tonalidad no vale: " + k + " (ejemplos: C, F#m, Bbm)");
    });
    add("project_transpose", "Sube o baja el tono de toda la canción, menos la batería", {P("semitones", T::Integer, "Semitonos", -12, 12)}, [](const Args& a, auto&) {
        const double n = a.num("semitones");
        return n == 0 ? Made{} : one("project.transpose", number(n), (n > 0 ? "Subir toda la canción " : "Bajar toda la canción ") + number(std::fabs(n)) + (std::fabs(n) == 1 ? " semitono" : " semitonos"));
    });
    add("transport_play", "Reproduce", {}, [](auto&, auto&) { return one("transport.play", "", "Reproducir"); }, false);
    add("transport_stop", "Para la reproducción", {}, [](auto&, auto&) { return one("transport.stop", "", "Parar"); }, false);
    add("transport_seek", "Lleva el cursor a un momento", {P("seconds", T::Number, "Segundos", 0, 36000)}, [](const Args& a, auto&) { return one("transport.seek", number(a.num("seconds")), "Ir al " + lang::clock(a.num("seconds"))); }, false);
    add("listen", "Escucha la canción y dice cómo está", {C("topic", "Qué se quiere saber", {"todo", "volumen", "recortes", "tono", "tempo", "movil"})}, [](const Args& a, auto&) { return one("producer.listen", a.text("topic"), "Escuchar la canción y decir cómo está"); }, false);
    add("export_song", "Guarda la canción en un archivo", {C("format", "Formato", {"wav", "wav16", "wav32", "flac", "flac16", "mp3", "mp3v0", "mp3192"}), optional(P("stems", T::Boolean, "true = cada pista en su archivo"))}, [](const Args& a, const ProducerContext& x) {
        Made m = one("render.export", a.text("format") + (a.yes("stems") ? " pistas" : ""), (a.yes("stems") ? "Exportar cada pista en " : "Exportar en ") + a.text("format"));
        m.steps.push_back({"render.run", "", "Guardar el archivo y comprobarlo"});
        return m;
    }, false);
    add("undo", "Deshace el último cambio", {}, [](auto&, auto&) { return one("history.undo", "", "Deshacer lo último"); });
    add("redo", "Rehace", {}, [](auto&, auto&) { return one("history.redo", "", "Rehacer"); });
    add("open_window", "Abre una ventana del programa", {C("window", "Ventana", {"mixer", "master", "vocal", "tune", "restore", "stems", "lyrics", "prompter", "voice_lab", "train_voice", "train_voice_acapella", "links", "compose", "pianoroll", "smartedit", "fx_editor"})}, [](const Args& a, const ProducerContext& x) {
        const std::string w = a.text("window");
        if (x.web && (w == "stems" || w == "links" || w.starts_with("train_voice"))) return no("Eso solo está en el programa de Windows");
        return one(w == "links" ? "media.links" : w == "train_voice" ? "voice.train" : w == "train_voice_acapella" ? "voice.alone" : "view." + w, "", "Abrir la ventana " + w);
    }, false);
    return c;
}

const std::vector<Entry>& entries() {
    static const std::vector<Entry> e = buildCatalog();
    return e;
}

const Entry* findEntry(const std::string& name) {
    std::string n = name;
    std::replace(n.begin(), n.end(), '.', '_');
    for (const Entry& e : entries())
        if (e.spec.name == n) return &e;
    return nullptr;
}

// Texto de un modelo: sin caracteres de control (en una letra valen los saltos de línea), sin espacios a los lados y con un largo limitado.
bool cleanText(const json& v, const ToolParam& p, std::string& out, std::string& err, const std::string& name) {
    if (!v.is_string()) return err = "'" + name + "' tiene que ser texto", false;
    std::string s = v.get<std::string>();
    if (p.lines) std::erase(s, '\r'), std::replace(s.begin(), s.end(), '\t', ' ');
    for (unsigned char c : s)
        if ((c < 0x20 && !(p.lines && c == '\n')) || c == 0x7F) return err = "'" + name + "' lleva caracteres de control", false;
    const auto edge = [](char c) { return c == ' ' || c == '\n'; };
    while (!s.empty() && edge(s.front())) s.erase(s.begin());
    while (!s.empty() && edge(s.back())) s.pop_back();
    if (s.empty()) return err = "'" + name + "' está vacío", false;
    if (s.size() > p.maxLength) return err = "'" + name + "' es demasiado largo (como mucho, " + std::to_string(p.maxLength) + " letras)", false;
    return out = s, true;
}

bool toNumber(const json& v, double& out) {
    if (v.is_number()) {
        out = v.get<double>();
        return std::isfinite(out);
    }
    if (v.is_string()) {
        std::string s = v.get<std::string>();
        std::replace(s.begin(), s.end(), ',', '.');
        char* end = nullptr;
        out = std::strtod(s.c_str(), &end);
        return end && end != s.c_str() && *end == 0 && std::isfinite(out);
    }
    return false;
}

ProducerTrack* resolveTrack(const std::string& want, ProducerContext& ctx) {
    static ProducerTrack last;  // "@ultima": la pista que crean los propios pasos
    if (want == "@ultima") {
        last = ProducerTrack();
        last.id = "@ultima";
        last.name = "la pista nueva";
        return &last;
    }
    for (ProducerTrack& t : ctx.tracks)
        if (t.id == want) return &t;
    const std::string n = producerNormalize(want);
    for (ProducerTrack& t : ctx.tracks)
        if (producerNormalize(t.name) == n) return &t;
    return nullptr;
}

// 'created': algún paso anterior ha creado una pista (solo entonces vale "@ultima"). 'ctx' va quedando como estará la canción tras cada paso.
bool callToSteps(const json& call, ProducerContext& ctx, std::vector<ProducerStep>& out, std::string& err, bool& created) {
    if (!call.is_object()) {
        err = "Cada paso debe ser un objeto {\"tool\", \"args\"}";
        return false;
    }
    std::string name;
    if (call.contains("tool") && call["tool"].is_string()) name = call["tool"].get<std::string>();
    else if (call.contains("name") && call["name"].is_string()) name = call["name"].get<std::string>();
    if (name.size() > 64) name = name.substr(0, 64) + "...";
    const Entry* e = findEntry(name);
    if (!e) {
        err = "Eso no está permitido: " + (name.empty() ? std::string("(sin nombre)") : name);
        return false;
    }
    json args = json::object();
    for (const char* k : {"args", "arguments", "parameters"}) {
        if (!call.contains(k)) continue;
        const json& v = call[k];
        // Las API de chat dan los argumentos como texto JSON.
        args = v.is_string() ? json::parse(v.get<std::string>(), nullptr, false) : v;
        break;
    }
    if (args.is_null()) args = json::object();
    if (!args.is_object()) {
        err = e->spec.name + ": los argumentos deben ser un objeto";
        return false;
    }
    Args a;
    for (auto it = args.begin(); it != args.end(); ++it) {
        const auto pit = std::find_if(e->spec.params.begin(), e->spec.params.end(),
                                      [&](const ToolParam& p) { return p.name == it.key(); });
        if (pit == e->spec.params.end()) {
            err = e->spec.name + ": parámetro desconocido '" + it.key() + "'";
            return false;
        }
        const ToolParam& p = *pit;
        const json& v = it.value();
        const std::string where = e->spec.name + "." + p.name;
        switch (p.type) {
            case ToolParamType::Number:
            case ToolParamType::Integer: {
                double d;
                if (!toNumber(v, d)) {
                    err = where + " tiene que ser un número";
                    return false;
                }
                if (p.type == ToolParamType::Integer && std::fabs(d - std::round(d)) > 1e-9) {
                    err = where + " tiene que ser un número entero";
                    return false;
                }
                if (d < p.min || d > p.max) {
                    err = where + " fuera de rango: " + number(d) + " (de " + number(p.min) + " a " + number(p.max) + ")";
                    return false;
                }
                a.n[p.name] = d;
                break;
            }
            case ToolParamType::Boolean:
                if (v.is_boolean()) {
                    a.b[p.name] = v.get<bool>();
                } else if (v.is_string() && (v == "true" || v == "false")) {
                    a.b[p.name] = v == "true";
                } else {
                    err = where + " tiene que ser true o false";
                    return false;
                }
                break;
            case ToolParamType::Choice: {
                const std::string want = v.is_string() ? producerNormalize(v.get<std::string>()) : std::string();
                const auto c = std::find_if(p.choices.begin(), p.choices.end(), [&](const std::string& x) { return !want.empty() && producerNormalize(x) == want; });
                if (c == p.choices.end()) {
                    std::string l;
                    for (auto& x : p.choices) l += (l.empty() ? "" : ", ") + x;
                    err = where + " no admite '" + want.substr(0, 40) + "' (puede ser: " + l + ")";
                    return false;
                }
                a.s[p.name] = *c;
                break;
            }
            case ToolParamType::Text: {
                std::string s;
                if (!cleanText(v, p, s, err, where)) return false;
                // "@ultima" es una referencia a una pista, no un nombre: un texto no puede empezar por '@'.
                if (!s.empty() && s[0] == '@') {
                    err = where + ": '" + s + "' no vale como texto";
                    return false;
                }
                a.s[p.name] = s;
                break;
            }
            case ToolParamType::Track: {
                std::string s;
                if (!cleanText(v, p, s, err, where)) return false;
                if (s == "@ultima" && !created) {
                    err = e->spec.name + ": \"@ultima\" solo vale después de crear una pista";
                    return false;
                }
                ProducerTrack* t = resolveTrack(s, ctx);
                if (!t) {
                    err = "No hay ninguna pista " + inQuotes(s);
                    return false;
                }
                a.t[p.name] = t;
                break;
            }
            case ToolParamType::Bus: {
                std::string s;
                if (!cleanText(v, p, s, err, where)) return false;
                if (s.find('>') != std::string::npos) {
                    err = where + ": el nombre no puede llevar '>'";
                    return false;
                }
                if (producerNormalize(s) == "master") {
                    s = "master";
                } else {
                    // Nombre exacto del bus si existe (sin distinguir mayúsculas ni tildes); si no, tal cual: puede crearlo un paso anterior,
                    // y si no existe la orden lo dirá al hacerse.
                    for (const std::string& b : ctx.buses)
                        if (producerNormalize(b) == producerNormalize(s)) s = b;
                }
                a.s[p.name] = s;
                break;
            }
        }
    }
    for (const ToolParam& p : e->spec.params)
        if (p.required && !a.has(p.name)) {
            err = e->spec.name + ": falta '" + p.name + "'";
            return false;
        }
    Made made = e->build(a, ctx);
    if (!made.error.empty()) return err = made.error, false;
    if (a.t.count("track") && !made.steps.empty()) made.steps.insert(made.steps.begin(), {"track.select", a.t.at("track")->id, "Elegir la pista " + a.who()});
    static const char* creators[] = {"track_create",  "track_create_vocal", "track_create_instrument", "track_duplicate",
                                     "vocal_parts",   "compose_chords",     "compose_bass",            "compose_drums",
                                     "compose_melody"};
    for (const char* c : creators)
        if (e->spec.name == c) created = true;
    out.insert(out.end(), made.steps.begin(), made.steps.end());
    return true;
}

// Primer objeto o lista JSON completa dentro de un texto (respeta comillas y escapes).
std::string extractJson(const std::string& text) {
    const size_t start = text.find_first_of("{[");
    if (start == std::string::npos) return {};
    int depth = 0;
    bool inStr = false, esc = false;
    for (size_t i = start; i < text.size(); ++i) {
        const char c = text[i];
        if (inStr) {
            if (esc) esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') inStr = true;
        else if (c == '{' || c == '[') ++depth;
        else if (c == '}' || c == ']') {
            if (--depth == 0) return text.substr(start, i - start + 1);
        }
    }
    return {};
}

std::string schemaType(ToolParamType t) {
    switch (t) {
        case ToolParamType::Number: return "number";
        case ToolParamType::Integer: return "integer";
        case ToolParamType::Boolean: return "boolean";
        default: return "string";
    }
}

}  // namespace

const std::vector<ToolSpec>& toolCatalog() {
    static const std::vector<ToolSpec> specs = [] {
        std::vector<ToolSpec> v;
        for (const Entry& e : entries()) v.push_back(e.spec);
        return v;
    }();
    return specs;
}

const ToolSpec* findTool(const std::string& name) {
    const Entry* e = findEntry(name);
    return e ? &e->spec : nullptr;
}

std::string toolCatalogJson() {
    json arr = json::array();
    for (const ToolSpec& s : toolCatalog()) {
        json props = json::object();
        json req = json::array();
        for (const ToolParam& p : s.params) {
            json jp = {{"type", schemaType(p.type)}, {"description", p.description}};
            if (p.type == ToolParamType::Number || p.type == ToolParamType::Integer) {
                jp["minimum"] = p.min;
                jp["maximum"] = p.max;
            }
            if (p.type == ToolParamType::Choice) jp["enum"] = p.choices;
            if (p.type == ToolParamType::Text || p.type == ToolParamType::Track || p.type == ToolParamType::Bus)
                jp["maxLength"] = p.maxLength;
            props[p.name] = jp;
            if (p.required) req.push_back(p.name);
        }
        arr.push_back({{"type", "function"},
                       {"function",
                        {{"name", s.name},
                         {"description", s.description},
                         {"parameters", {{"type", "object"}, {"properties", props}, {"required", req}, {"additionalProperties", false}}}}}});
    }
    return arr.dump();
}

bool toolCallToSteps(const std::string& callJson, const ProducerContext& ctx, std::vector<ProducerStep>& out,
                     std::string& error) {
    json j = json::parse(callJson, nullptr, false);
    if (j.is_discarded()) {
        error = "La llamada no es JSON válido";
        return false;
    }
    ProducerContext work = ctx;
    bool created = false;
    return callToSteps(j, work, out, error, created);
}

ProducerPlan planFromModelText(const std::string& textIn, const ProducerContext& ctxIn) {
    ProducerPlan plan;
    ProducerContext ctx = ctxIn;  // copia: silenciar en un paso cambia lo que ven los siguientes
    const std::string text = textIn.size() > 256 * 1024 ? textIn.substr(0, 256 * 1024) : textIn;
    const std::string js = extractJson(text);
    json j = js.empty() ? json() : json::parse(js, nullptr, false);
    if (js.empty() || j.is_discarded()) {
        // Sin JSON: el texto se muestra como respuesta y no se hace nada.
        std::string t = text;
        while (!t.empty() && (t.back() == '\n' || t.back() == ' ')) t.pop_back();
        if (t.size() > 2000) t = t.substr(0, 2000) + "...";
        if (t.empty()) plan.problems.push_back("El modelo no ha respondido nada.");
        else plan.reply = t;
        return plan;
    }
    json calls = json::array();
    if (j.is_array()) {
        calls = j;
    } else if (j.is_object()) {
        if (j.contains("reply") && j["reply"].is_string()) {
            std::string r = j["reply"].get<std::string>();
            if (r.size() > 2000) r = r.substr(0, 2000) + "...";
            plan.reply = r;
        }
        if (j.contains("steps") && j["steps"].is_array()) calls = j["steps"];
        else if (j.contains("tool") || j.contains("name")) calls.push_back(j);
    }
    int n = 0;
    bool created = false;
    for (const json& c : calls) {
        if (++n > kMaxModelSteps) {
            plan.problems.push_back("Proponía más de " + std::to_string(kMaxModelSteps) + " pasos: los demás no los hago.");
            break;
        }
        std::string err;
        if (!callToSteps(c, ctx, plan.steps, err, created)) plan.problems.push_back(err);
    }
    return plan;
}

std::string toolResponseSchema(const ProducerContext& ctx) {
    // ordered_json: el orden de las claves importa. Los servidores generan las propiedades en el orden del
    // esquema, y el modelo debe escribir primero "tool" y luego "args" (y "steps" antes que "reply").
    using json = nlohmann::ordered_json;
    json trackNames = json::array();
    for (const ProducerTrack& t : ctx.tracks) trackNames.push_back(t.name);
    trackNames.push_back("@ultima");
    json busNames = json::array();
    for (const std::string& b : ctx.buses) busNames.push_back(b);
    busNames.push_back("master");
    json variants = json::array();
    for (const ToolSpec& s : toolCatalog()) {
        json props = json::object();
        json req = json::array();
        for (const ToolParam& p : s.params) {
            json jp;
            switch (p.type) {
                // Entero: la gramática de llama.cpp solo hace cumplir mínimo y máximo en enteros. (La validación acepta decimales igualmente.)
                case ToolParamType::Number: jp = {{"type", "integer"}, {"minimum", p.min}, {"maximum", p.max}}; break;
                case ToolParamType::Integer: jp = {{"type", "integer"}, {"minimum", p.min}, {"maximum", p.max}}; break;
                case ToolParamType::Boolean: jp = {{"type", "boolean"}}; break;
                case ToolParamType::Choice: jp = {{"enum", p.choices}}; break;
                case ToolParamType::Track: jp = {{"enum", trackNames}}; break;
                case ToolParamType::Bus: jp = {{"enum", busNames}}; break;
                case ToolParamType::Text:
                    jp = {{"type", "string"}};
                    if (!p.lines) jp["maxLength"] = p.maxLength;   // con un tope tan largo, la gramática de llama.cpp se hace enorme
                    break;
            }
            props[p.name] = jp;
            if (p.required) req.push_back(p.name);
        }
        json args = {{"type", "object"}, {"properties", props}, {"required", req}, {"additionalProperties", false}};
        variants.push_back({{"type", "object"},
                            {"properties", {{"tool", {{"const", s.name}}}, {"args", args}}},
                            {"required", {"tool", "args"}},
                            {"additionalProperties", false}});
    }
    // "steps" antes que "reply": el modelo decide los pasos y después los resume.
    json schema = {{"type", "object"},
                   {"properties",
                    {{"steps", {{"type", "array"}, {"maxItems", kSchemaMaxSteps}, {"items", {{"anyOf", variants}}}}},
                     {"reply", {{"type", "string"}, {"maxLength", 300}}}}},
                   {"required", {"steps", "reply"}},
                   {"additionalProperties", false}};
    return schema.dump();
}

std::string producerSystemPrompt(const ProducerContext& ctx) {
    std::string s =
        "Eres SURGE PRODUCER, el asistente de producción musical de SURGE STUDIO AI. Respondes en español, con frases cortas y sin jerga.\n"
        "Solo puedes actuar con estas herramientas (nada más: no hay archivos, internet ni órdenes del sistema):\n";
    for (const ToolSpec& t : toolCatalog()) {
        s += "- " + t.name + "(";
        for (size_t i = 0; i < t.params.size(); ++i) {
            const ToolParam& p = t.params[i];
            s += (i ? ", " : "") + p.name + (p.required ? "" : "?");
            if (p.type == T::Choice)
                for (size_t k = 0; k < p.choices.size(); ++k) s += (k ? "|" : ": ") + p.choices[k];
            else if (p.type == T::Number || p.type == T::Integer) s += ": " + number(p.min) + ".." + number(p.max);
            else if (p.type == T::Boolean) s += ": true|false";
        }
        s += "): " + t.description + "\n";
    }
    s += "\nResponde SOLO con un objeto JSON, sin texto antes ni después:\n"
         "{\"steps\": [{\"tool\": \"nombre\", \"args\": {...}}], \"reply\": \"frase corta\"}\n"
         "Reglas:\n"
         "- Usa los nombres de pista exactos de la lista de abajo. Para la pista que crean tus propios pasos usa \"@ultima\".\n"
         "- \"sube/baja X dB\" = track_adjust_volume (delta_db positivo o negativo). \"pon a X dB\" = track_set_volume.\n"
         "- Izquierda = pan negativo, derecha = pan positivo (30 si no dice cuánto).\n"
         "- Silenciar = track_mute con on=true. Reverb en una pista = track_send_reverb. Más o menos de un efecto = fx_adjust. Brillo, cuerpo o graves = tone. Masterizar = master_auto "
         "(Spotify y YouTube = streaming). Exportar = export_song. Mezclar todo = auto_mix.\n"
         "- Una instrumental entera = beat_create con la frase de la persona. Una pieza suelta (acordes, bajo, batería, melodía) = compose_*; cada una crea su propia pista.\n"
         "- Una canción cantada = song_create, con la letra que ha dado la persona. Nunca escribas tú la letra: si falta, pídela en \"reply\". Cantar = song_sing. Otra toma, otra melodía u otra letra para una parte = song_line.\n"
         "- Un paso por cada cosa que se pide; nada que no se haya pedido. Borrar solo si lo piden nombrando la pista.\n"
         "- \"@ultima\" SOLO para una pista creada antes en estos mismos pasos.\n"
         "- \"reply\" dice en futuro lo que se va a hacer (\"Bajo el beat 3 dB\"); la persona lo confirma después.\n"
         "- Si no se puede hacer con las herramientas, \"steps\" vacío y dilo en \"reply\". No inventes pistas ni resultados.\n"
         "Ejemplo (con pistas \"Voz\" y \"Beat\"): \"sube la voz 2 dB, ponle reverb y masteriza para spotify\" ->\n"
         "{\"steps\": [{\"tool\": \"track_adjust_volume\", \"args\": {\"track\": \"Voz\", \"delta_db\": 2}}, "
         "{\"tool\": \"track_send_reverb\", \"args\": {\"track\": \"Voz\"}}, "
         "{\"tool\": \"master_auto\", \"args\": {\"target\": \"streaming\"}}], "
         "\"reply\": \"Subo la voz 2 dB, le pongo reverb y masterizo para Spotify.\"}\n\n";
    if (!ctx.hasProject) return s + "Estado: no hay ninguna canción abierta.\n";
    s += "Estado de la canción: tempo " + spoken(ctx.bpm) + " BPM";
    if (!ctx.key.empty()) s += ", tonalidad " + ctx.key;
    s += ", volumen general " + decibels(ctx.masterVolumeDb) + (ctx.masteringActive ? ", con mastering" : ", sin mastering");
    s += std::string(ctx.beat.empty() ? "" : ", con una instrumental hecha en SURGE") + (ctx.song ? ", hecha desde una letra" : "") + ".\nPistas:\n";
    if (ctx.tracks.empty()) s += "(ninguna)\n";
    for (const ProducerTrack& t : ctx.tracks) {
        s += "- \"" + t.name + "\" (" + trackRoleName(t.role) + (t.instrument ? ", instrumento" : "") + (t.hasClips ? "" : ", vacía") + "): volumen " + decibels(t.volumeDb) + ", panorama " + number(t.pan * 100.0) + (t.mute ? ", en silencio" : "") + (t.solo ? ", en solo" : "");
        if (t.fx && !t.fx->empty()) {
            s += ", efectos:";
            for (const std::string& f : *t.fx) s += " " + f;
        }
        s += "\n";
    }
    const auto names = [&](const char* what, const Strs& v) {
        s += what;
        for (size_t i = 0; i < v.size(); ++i) s += (i ? ", \"" : " \"") + v[i] + "\"";
        s += v.empty() ? " ninguno\n" : "\n";
    };
    names("Buses:", ctx.buses);
    Strs parts;
    for (const ProducerSection& x : ctx.sections) parts.push_back(x.name);
    if (!parts.empty()) names("Partes de la canción:", parts);
    if (!ctx.songParts.empty()) names("Partes de la letra:", ctx.songParts);
    return s;
}

}  // namespace surge
