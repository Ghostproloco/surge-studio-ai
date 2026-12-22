// SURGE PRODUCER · API de herramientas (1.6). Ver tool_api.h.
#include "services/producer/tool_api.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>

#include "json.hpp"
#include "services/compose/compose.h"

namespace surge {

using nlohmann::json;

namespace {

std::string num(double v) {
    char b[32];
    if (std::fabs(v - std::round(v)) < 1e-6)
        std::snprintf(b, sizeof b, "%.0f", v);
    else
        std::snprintf(b, sizeof b, "%.1f", v);
    return b;
}

std::string dbText(double v) {
    std::string s = (v > 0 ? "+" : "") + num(v);
    for (char& c : s)
        if (c == '.') c = ',';
    return s + " dB";
}

// Valores ya validados de una llamada.
struct Args {
    std::map<std::string, double> n;
    std::map<std::string, std::string> s;
    std::map<std::string, bool> b;
    std::map<std::string, const ProducerTrack*> t;
    bool has(const std::string& k) const { return n.count(k) || s.count(k) || b.count(k) || t.count(k); }
};

using Builder = std::function<bool(const Args&, const ProducerContext&, std::vector<ProducerStep>&, std::string&)>;

struct Entry {
    ToolSpec spec;
    Builder build;
};

ToolParam P(const std::string& name, ToolParamType type, const std::string& desc, double mn = 0, double mx = 0) {
    ToolParam p;
    p.name = name;
    p.type = type;
    p.description = desc;
    p.min = mn;
    p.max = mx;
    return p;
}
ToolParam C(const std::string& name, const std::string& desc, std::vector<std::string> choices) {
    ToolParam p = P(name, ToolParamType::Choice, desc);
    p.choices = std::move(choices);
    return p;
}
ToolParam optional(ToolParam p) {
    p.required = false;
    return p;
}
ToolParam trackP() { return P("track", ToolParamType::Track, "Nombre exacto de la pista (o \"@ultima\" = la ultima creada)"); }

void step(std::vector<ProducerStep>& out, const std::string& cmd, const std::string& arg, const std::string& text) {
    out.push_back(ProducerStep{cmd, arg, text});
}

// Selecciona la pista de la llamada (los comandos de pista actuan sobre la seleccionada).
void select(const Args& a, std::vector<ProducerStep>& out) {
    const ProducerTrack* t = a.t.at("track");
    if (t->id == "@ultima")
        step(out, "track.select", "@ultima", "Seleccionar la ultima pista creada");
    else
        step(out, "track.select", t->id, "Seleccionar la pista '" + t->name + "'");
}

const std::string& tname(const Args& a) { return a.t.at("track")->name; }

std::vector<Entry> buildCatalog() {
    using T = ToolParamType;
    std::vector<Entry> c;
    auto add = [&](std::string name, std::string desc, std::vector<ToolParam> params, Builder b, bool changes = true,
                   bool destructive = false) {
        Entry e;
        e.spec.name = std::move(name);
        e.spec.description = std::move(desc);
        e.spec.params = std::move(params);
        e.spec.changesProject = changes;
        e.spec.destructive = destructive;
        e.build = std::move(b);
        c.push_back(std::move(e));
    };

    // ---- Pistas ----
    add("track_set_volume", "Pone el volumen (fader) de una pista en dB", {trackP(), P("db", T::Number, "dB", -60, 12)},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            select(a, o);
            step(o, "track.set_volume", num(a.n.at("db")), "Volumen de '" + tname(a) + "' a " + dbText(a.n.at("db")));
            return true;
        });
    add("track_adjust_volume", "Sube (positivo) o baja (negativo) el volumen de una pista tantos dB",
        {trackP(), P("delta_db", T::Number, "dB a sumar", -24, 24)},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string& err) {
            const ProducerTrack* t = a.t.at("track");
            if (t->id == "@ultima") {
                err = "track_adjust_volume: usa track_set_volume para una pista nueva";
                return false;
            }
            const double d = a.n.at("delta_db");
            const double v = std::clamp(t->volumeDb + d, -60.0, 12.0);
            const_cast<ProducerTrack*>(t)->volumeDb = v;  // los pasos siguientes parten de aqui
            select(a, o);
            step(o, "track.set_volume", num(v),
                 std::string(d >= 0 ? "Subir '" : "Bajar '") + t->name + "' " + num(std::fabs(d)) + " dB (queda en " + dbText(v) + ")");
            return true;
        });
    add("track_set_pan", "Panorama de una pista: -100 izquierda, 0 centro, 100 derecha",
        {trackP(), P("pan", T::Number, "-100..100", -100, 100)},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            const double v = a.n.at("pan");
            select(a, o);
            step(o, "track.set_pan", num(v),
                 "Panorama de '" + tname(a) + "' " +
                     (v == 0 ? std::string("al centro") : num(std::fabs(v)) + (v < 0 ? " a la izquierda" : " a la derecha")));
            return true;
        });
    add("track_mute", "Silencia (on=true) o vuelve a activar (on=false) una pista",
        {trackP(), P("on", T::Boolean, "true = silenciada")},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            const ProducerTrack* t = a.t.at("track");
            if (t->id != "@ultima" && t->mute == a.b.at("on")) return true;  // ya esta asi
            // El plan trabaja sobre su propia copia del contexto: los pasos siguientes ven el cambio.
            const_cast<ProducerTrack*>(t)->mute = a.b.at("on");
            select(a, o);
            step(o, "track.mute", "", (a.b.at("on") ? "Silenciar '" : "Volver a activar '") + t->name + "'");
            return true;
        });
    add("track_solo", "Pone o quita el solo de una pista", {trackP(), P("on", T::Boolean, "true = en solo")},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            const ProducerTrack* t = a.t.at("track");
            if (t->id != "@ultima" && t->solo == a.b.at("on")) return true;
            const_cast<ProducerTrack*>(t)->solo = a.b.at("on");
            select(a, o);
            step(o, "track.solo", "", (a.b.at("on") ? "Solo en '" : "Quitar el solo de '") + t->name + "'");
            return true;
        });
    add("track_rename", "Cambia el nombre de una pista", {trackP(), P("name", T::Text, "Nombre nuevo")},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            select(a, o);
            step(o, "track.rename", a.s.at("name"), "Renombrar '" + tname(a) + "' como '" + a.s.at("name") + "'");
            return true;
        });
    add("track_duplicate", "Duplica una pista con sus clips y efectos", {trackP()},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            select(a, o);
            step(o, "track.duplicate", "", "Duplicar la pista '" + tname(a) + "'");
            return true;
        });
    add("track_delete", "Elimina una pista (se puede deshacer)", {trackP()},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            select(a, o);
            step(o, "track.delete", "", "ELIMINAR la pista '" + tname(a) + "' (se puede deshacer)");
            return true;
        },
        true, true);
    add("track_output", "Envia la salida de una pista a un bus o al master",
        {trackP(), P("bus", T::Bus, "Nombre del bus o \"master\"")},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            select(a, o);
            step(o, "track.output", a.s.at("bus"), "Salida de '" + tname(a) + "' a " + a.s.at("bus"));
            return true;
        });
    add("track_send_reverb", "Envia una pista al bus de reverb (lo crea si no hay)",
        {trackP(), optional(P("db", T::Number, "Nivel del envio en dB (por defecto -14)", -40, 0))},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            const double db = a.n.count("db") ? a.n.at("db") : -14.0;
            select(a, o);
            step(o, "track.send_reverb", num(db), "Enviar '" + tname(a) + "' a la reverb (" + dbText(db) + ")");
            return true;
        });
    add("track_create", "Crea una pista de audio vacia", {P("name", T::Text, "Nombre")},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            step(o, "track.create", a.s.at("name"), "Crear la pista '" + a.s.at("name") + "'");
            return true;
        });
    add("track_create_vocal", "Crea una pista de voz (lista para grabar)", {P("name", T::Text, "Nombre")},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            step(o, "track.create_vocal", a.s.at("name"), "Crear la pista de voz '" + a.s.at("name") + "'");
            return true;
        });
    add("track_create_instrument", "Crea una pista de instrumento vacia (synth, sampler o drums = bateria SURGE Drums)",
        {C("kind", "Instrumento", {"synth", "sampler", "drums"})},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            const std::string& k = a.s.at("kind");
            if (k == "synth") step(o, "track.create_synth", "", "Crear una pista de SURGE Synth");
            else if (k == "drums") step(o, "track.create_drums", "", "Crear una pista de bateria SURGE Drums");
            else step(o, "track.create_sampler", "", "Crear una pista de Sampler");
            return true;
        });

    // ---- Composicion (1.7): crean una pista de instrumento con notas en el cursor ----
    {
        ToolParam prog = P("progression", T::Text, "Grados (I V vi IV, i VI III VII, ii7 V7 Imaj7) o acordes (Am F C G)");
        prog.maxLength = 120;
        add("compose_chords", "Crea acordes en una pista nueva (en la tonalidad del proyecto)",
            {optional(prog), optional(C("rhythm", "Ritmo", {"sostenidos", "blancas", "negras", "corcheas", "arpegio", "tresillo"}))},
            [](const Args& a, const ProducerContext& ctx, std::vector<ProducerStep>& o, std::string& err) {
                std::string p = a.s.count("progression") ? a.s.at("progression") : "";
                if (!p.empty()) {
                    int key = 0;
                    pitch::Scale sc = pitch::Scale::Major;
                    if (!ctx.key.empty()) pitch::parseKey(ctx.key, key, sc);
                    std::vector<compose::Chord> chords;
                    if (!compose::parseProgression(p, key, sc, chords, err)) return false;
                }
                const std::string r = a.s.count("rhythm") ? a.s.at("rhythm") : "";
                step(o, "compose.chords", p + (r.empty() ? "" : " @" + r),
                     "Crear acordes" + (p.empty() ? std::string() : ": " + p) + (r.empty() ? "" : " (" + r + ")"));
                return true;
            });
    }
    add("compose_bass", "Crea la linea de bajo de la progresion en una pista nueva",
        {optional(C("style", "Estilo", {"fundamental", "corcheas", "octavas", "tresillo"}))},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            const std::string st = a.s.count("style") ? a.s.at("style") : "";
            step(o, "compose.bass", st, "Crear el bajo" + (st.empty() ? std::string() : " (" + st + ")"));
            return true;
        });
    add("compose_drums", "Crea un patron de bateria (SURGE Drums) en una pista nueva",
        {C("style", "Estilo", {"reggaeton", "trap", "boombap", "pop", "house", "rock"})},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            step(o, "compose.drums", a.s.at("style"), "Crear una bateria de " + a.s.at("style"));
            return true;
        });
    add("compose_melody", "Crea una melodia sobre la progresion en una pista nueva",
        {optional(C("notes", "Cantidad de notas (otra = otra variacion)", {"pocas", "normal", "muchas", "otra"}))},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            const std::string d = a.s.count("notes") ? a.s.at("notes") : "";
            step(o, "compose.melody", d, "Crear una melodia" + (d.empty() ? std::string() : " (" + d + ")"));
            return true;
        });
    add("beat_create", "Crea una instrumental entera, o cambia la que hay, a partir de una frase en espanol",
        {P("request", T::Text, "Como la quiere la persona, con sus palabras y sin resumir")},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            step(o, "beat.create", a.s.at("request"), "Instrumental: " + a.s.at("request"));
            return true;
        });

    // ---- Edicion inteligente (1.8) ----
    add("edit_strip_silence", "Quita los silencios de los clips de audio de una pista", {trackP()},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            select(a, o);
            step(o, "edit.strip_silence", "", "Quitar los silencios de '" + tname(a) + "'");
            return true;
        });
    add("edit_breaths", "Baja (o quita) las respiraciones de una pista de voz",
        {trackP(), C("mode", "bajar o quitar", {"bajar", "quitar"}),
         optional(P("db", T::Number, "dB a bajar (si mode=bajar)", -40, -1))},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            select(a, o);
            if (a.s.at("mode") == "quitar") {
                step(o, "edit.breaths", "quitar", "Quitar las respiraciones de '" + tname(a) + "'");
            } else {
                const double db = a.n.count("db") ? a.n.at("db") : -10.0;
                char v[16];
                std::snprintf(v, sizeof v, "%.0f", db);
                step(o, "edit.breaths", v, "Bajar " + std::string(v + 1) + " dB las respiraciones de '" + tname(a) + "'");
            }
            return true;
        });
    add("edit_split_transients", "Divide los clips de una pista en cada golpe (y opcionalmente los pone a tiempo)",
        {trackP(), optional(P("quantize", T::Boolean, "true = mover cada golpe a la rejilla"))},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            select(a, o);
            const bool q = a.b.count("quantize") && a.b.at("quantize");
            step(o, "edit.split_transients", q ? "cuantizar" : "",
                 "Dividir '" + tname(a) + "' en cada golpe" + (q ? " y ponerlos a tiempo" : ""));
            return true;
        });
    add("edit_align", "Alinea en el tiempo un doble (o coros) con la pista guia (la voz principal)",
        {trackP(), P("guide", T::Track, "Pista guia (nombre exacto)")},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string& err) {
            const ProducerTrack* g = a.t.at("guide");
            if (g->id == a.t.at("track")->id || g->id == "@ultima") {
                err = "La guia tiene que ser otra pista que ya exista";
                return false;
            }
            select(a, o);
            step(o, "edit.align", g->name, "Alinear '" + tname(a) + "' con '" + g->name + "'");
            return true;
        });

    // ---- Efectos y voz ----
    add("fx_add", "Anade un efecto SURGE al final de la cadena de una pista",
        {trackP(), C("effect", "Efecto", {"eq", "compressor", "deesser", "gate", "reverb", "delay", "saturation", "limiter", "tune"})},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            select(a, o);
            step(o, "fx.add", a.s.at("effect"), "Anadir " + a.s.at("effect") + " a '" + tname(a) + "'");
            return true;
        });
    add("fx_vocal_chain", "Pone la cadena de voz basica (corte de graves, de-esser, compresor, EQ de presencia)", {trackP()},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            select(a, o);
            step(o, "fx.vocal_chain", "", "Cadena de voz basica en '" + tname(a) + "'");
            return true;
        });
    add("vocal_analyze", "Analiza la toma de voz de una pista (nivel, ruido, eses, respiraciones, tono)", {trackP()},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            select(a, o);
            step(o, "vocal.analyze", "", "Analizar la toma de '" + tname(a) + "'");
            return true;
        },
        false);
    add("vocal_chain", "Analiza la voz y le pone una cadena ajustada a lo medido, segun el estilo",
        {trackP(), C("style", "Estilo", {"urbano", "pop", "rnb", "rap", "podcast"}),
         optional(P("tune", T::Boolean, "true = con afinacion automatica"))},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            const bool tune = a.b.count("tune") && a.b.at("tune");
            select(a, o);
            step(o, "vocal.chain", a.s.at("style") + (tune ? " afinar" : ""),
                 "Cadena de voz " + a.s.at("style") + (tune ? " con afinacion" : "") + " en '" + tname(a) + "'");
            return true;
        });
    add("vocal_parts", "Crea dobles o una armonia de una voz en una pista nueva",
        {trackP(), C("part", "Voz nueva", {"dobles", "tercera", "tercera-abajo", "quinta", "octava-abajo"})},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            select(a, o);
            step(o, "vocal.parts", a.s.at("part"), "Crear " + a.s.at("part") + " de '" + tname(a) + "'");
            return true;
        });

    // ---- Buses y master ----
    add("bus_create", "Crea un bus (vacio, con reverb o con delay)", {C("kind", "Tipo", {"vacio", "reverb", "delay"})},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            step(o, "bus.create", a.s.at("kind"), "Crear un bus " + a.s.at("kind"));
            return true;
        });
    add("bus_output", "Envia la salida de un bus a otro bus o al master",
        {P("bus", T::Bus, "Bus de origen"), P("to", T::Bus, "Bus de destino o \"master\"")},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string& err) {
            if (a.s.at("bus") == "master") {
                err = "El master no tiene salida a un bus";
                return false;
            }
            step(o, "bus.output", a.s.at("bus") + " > " + a.s.at("to"), "Salida del bus " + a.s.at("bus") + " a " + a.s.at("to"));
            return true;
        });
    add("master_auto", "Masteriza la cancion para un destino", {C("target", "Destino", {"streaming", "apple", "loud", "podcast"})},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            step(o, "master.auto", a.s.at("target"), "Masterizar para " + a.s.at("target"));
            return true;
        });
    add("master_remove", "Quita el mastering automatico", {},
        [](const Args&, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            step(o, "master.remove", "", "Quitar el mastering automatico");
            return true;
        });
    add("master_limiter", "Anade un limitador al master", {},
        [](const Args&, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            step(o, "fx.master_limiter", "", "Anadir un limitador al master");
            return true;
        });
    add("master_volume", "Volumen del master en dB", {P("db", T::Number, "dB", -60, 12)},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            step(o, "mixer.master_volume", num(a.n.at("db")), "Volumen del master a " + dbText(a.n.at("db")));
            return true;
        });
    add("auto_mix", "Mezcla automatica (volumenes, cadena de voz, reverb) y mastering opcional",
        {C("target", "Mastering despues", {"streaming", "apple", "loud", "podcast", "none"})},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            step(o, "producer.auto", a.s.at("target"),
                 "Mezcla automatica" + (a.s.at("target") == "none" ? std::string() : " y mastering para " + a.s.at("target")));
            return true;
        });

    // ---- Proyecto, transporte y exportacion ----
    add("project_set_tempo", "Cambia el tempo", {P("bpm", T::Number, "BPM", 20, 300)},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            step(o, "project.set_tempo", num(a.n.at("bpm")), "Tempo a " + num(a.n.at("bpm")) + " BPM");
            return true;
        });
    add("project_set_key", "Declara la tonalidad (p. ej. C, F#m, Bbm)", {P("key", T::Text, "Tonalidad")},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string& err) {
            const std::string& k = a.s.at("key");
            size_t i = 0;
            bool ok = !k.empty() && k[0] >= 'A' && k[0] <= 'G';
            i = 1;
            if (ok && i < k.size() && (k[i] == '#' || k[i] == 'b')) ++i;
            if (ok && i < k.size() && k[i] == 'm') ++i;
            if (!ok || i != k.size()) {
                err = "Tonalidad no valida: " + k + " (ejemplos: C, F#m, Bbm)";
                return false;
            }
            step(o, "project.set_key", k, "Tonalidad " + k);
            return true;
        });
    add("transport_play", "Reproduce", {},
        [](const Args&, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            step(o, "transport.play", "", "Reproducir");
            return true;
        },
        false);
    add("transport_stop", "Detiene la reproduccion", {},
        [](const Args&, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            step(o, "transport.stop", "", "Detener");
            return true;
        },
        false);
    add("transport_seek", "Lleva el cursor a un tiempo", {P("seconds", T::Number, "Segundos", 0, 36000)},
        [](const Args& a, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            step(o, "transport.seek", num(a.n.at("seconds")), "Ir a " + num(a.n.at("seconds")) + " s");
            return true;
        },
        false);
    add("export_song", "Exporta la cancion completa y verifica el archivo",
        {C("format", "Formato", {"wav", "wav16", "wav32", "flac", "flac16", "mp3", "mp3v0", "mp3192"})},
        [](const Args& a, const ProducerContext& ctx, std::vector<ProducerStep>& o, std::string& err) {
            if (ctx.web && a.s.at("format").rfind("mp3", 0) == 0) {
                err = "La version web no exporta MP3";
                return false;
            }
            step(o, "render.export", a.s.at("format"), "Preparar la exportacion en " + a.s.at("format"));
            step(o, "render.run", "", "Exportar la cancion y verificar el archivo");
            return true;
        },
        false);
    add("undo", "Deshace el ultimo cambio", {},
        [](const Args&, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            step(o, "history.undo", "", "Deshacer el ultimo cambio");
            return true;
        });
    add("redo", "Rehace", {},
        [](const Args&, const ProducerContext&, std::vector<ProducerStep>& o, std::string&) {
            step(o, "history.redo", "", "Rehacer");
            return true;
        });
    add("open_window", "Abre una ventana del programa",
        {C("window", "Ventana", {"master", "vocal", "tune", "restore", "stems", "lyrics", "prompter", "voice_lab", "fx_editor"})},
        [](const Args& a, const ProducerContext& ctx, std::vector<ProducerStep>& o, std::string& err) {
            if (ctx.web && a.s.at("window") == "stems") {
                err = "La version web no separa pistas";
                return false;
            }
            step(o, "view." + a.s.at("window"), "", "Abrir la ventana " + a.s.at("window"));
            return true;
        },
        false);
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

// Texto de un modelo: sin caracteres de control, sin espacios a los lados, longitud limitada.
bool cleanText(const json& v, size_t maxLen, std::string& out, std::string& err, const std::string& name) {
    if (!v.is_string()) {
        err = "'" + name + "' debe ser texto";
        return false;
    }
    std::string s = v.get<std::string>();
    for (unsigned char c : s)
        if (c < 0x20 || c == 0x7F) {
            err = "'" + name + "' contiene caracteres de control";
            return false;
        }
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    while (!s.empty() && s.back() == ' ') s.pop_back();
    if (s.empty()) {
        err = "'" + name + "' esta vacio";
        return false;
    }
    if (s.size() > maxLen) {
        err = "'" + name + "' es demasiado largo (max. " + std::to_string(maxLen) + ")";
        return false;
    }
    out = s;
    return true;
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

const ProducerTrack* resolveTrack(const std::string& want, const ProducerContext& ctx) {
    static ProducerTrack last;  // "@ultima": la pista que crea el propio plan
    if (want == "@ultima") {
        last = ProducerTrack();
        last.id = "@ultima";
        last.name = "la ultima pista creada";
        return &last;
    }
    for (const ProducerTrack& t : ctx.tracks)
        if (t.id == want) return &t;
    const std::string n = producerNormalize(want);
    for (const ProducerTrack& t : ctx.tracks)
        if (producerNormalize(t.name) == n) return &t;
    return nullptr;
}

// 'created': algun paso anterior del mismo plan ha creado una pista (solo entonces vale "@ultima").
bool callToSteps(const json& call, const ProducerContext& ctx, std::vector<ProducerStep>& out, std::string& err,
                 bool& created) {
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
        err = "Herramienta no permitida: " + (name.empty() ? std::string("(sin nombre)") : name);
        return false;
    }
    json args = json::object();
    for (const char* k : {"args", "arguments", "parameters"}) {
        if (!call.contains(k)) continue;
        const json& v = call[k];
        // Las API compatibles con OpenAI dan los argumentos como texto JSON.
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
            err = e->spec.name + ": parametro desconocido '" + it.key() + "'";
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
                    err = where + " debe ser un numero";
                    return false;
                }
                if (p.type == ToolParamType::Integer && std::fabs(d - std::round(d)) > 1e-9) {
                    err = where + " debe ser un numero entero";
                    return false;
                }
                if (d < p.min || d > p.max) {
                    err = where + " fuera de rango (" + num(d) + "; de " + num(p.min) + " a " + num(p.max) + ")";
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
                    err = where + " debe ser true o false";
                    return false;
                }
                break;
            case ToolParamType::Choice: {
                if (!v.is_string()) {
                    err = where + " debe ser una de: " + [&] {
                        std::string l;
                        for (auto& c : p.choices) l += (l.empty() ? "" : ", ") + c;
                        return l;
                    }();
                    return false;
                }
                const std::string want = producerNormalize(v.get<std::string>());
                auto c = std::find_if(p.choices.begin(), p.choices.end(), [&](const std::string& x) { return producerNormalize(x) == want; });
                if (c == p.choices.end()) {
                    std::string l;
                    for (auto& x : p.choices) l += (l.empty() ? "" : ", ") + x;
                    err = where + " no admite '" + v.get<std::string>().substr(0, 40) + "' (opciones: " + l + ")";
                    return false;
                }
                a.s[p.name] = *c;
                break;
            }
            case ToolParamType::Text: {
                std::string s;
                if (!cleanText(v, p.maxLength, s, err, where)) return false;
                // "@ultima" es una referencia a una pista, no un nombre: un texto no puede empezar por '@'.
                if (!s.empty() && s[0] == '@') {
                    err = where + ": '" + s + "' no es un texto valido";
                    return false;
                }
                a.s[p.name] = s;
                break;
            }
            case ToolParamType::Track: {
                std::string s;
                if (!cleanText(v, p.maxLength, s, err, where)) return false;
                if (s == "@ultima" && !created) {
                    err = e->spec.name + ": \"@ultima\" solo vale despues de crear una pista en este mismo plan";
                    return false;
                }
                const ProducerTrack* t = resolveTrack(s, ctx);
                if (!t) {
                    err = "No hay ninguna pista '" + s + "'";
                    return false;
                }
                a.t[p.name] = t;
                break;
            }
            case ToolParamType::Bus: {
                std::string s;
                if (!cleanText(v, p.maxLength, s, err, where)) return false;
                if (s.find('>') != std::string::npos) {
                    err = where + ": el nombre no puede llevar '>'";
                    return false;
                }
                if (producerNormalize(s) == "master") {
                    s = "master";
                } else {
                    // Nombre exacto del bus si existe (sin distinguir mayusculas ni tildes); si no, tal cual: puede
                    // crearlo un paso anterior del mismo plan, y si no existe el comando lo dira al ejecutarse.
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
    std::vector<ProducerStep> steps;
    if (!e->build(a, ctx, steps, err)) return false;
    static const char* creators[] = {"track_create",  "track_create_vocal", "track_create_instrument", "track_duplicate",
                                     "vocal_parts",   "compose_chords",     "compose_bass",            "compose_drums",
                                     "compose_melody"};
    for (const char* c : creators)
        if (e->spec.name == c) created = true;
    out.insert(out.end(), steps.begin(), steps.end());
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
        error = "La llamada no es JSON valido";
        return false;
    }
    ProducerContext work = ctx;
    bool created = false;
    return callToSteps(j, work, out, error, created);
}

ProducerPlan planFromModelText(const std::string& textIn, const ProducerContext& ctxIn) {
    ProducerPlan plan;
    ProducerContext ctx = ctxIn;  // copia: silenciar o solo en un paso cambia lo que ven los siguientes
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
            plan.problems.push_back("El plan tenia mas de " + std::to_string(kMaxModelSteps) + " pasos: el resto se ignora.");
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
                // Entero: la gramatica de llama.cpp solo hace cumplir minimo y maximo en enteros. (La validacion
                // acepta decimales igualmente.)
                case ToolParamType::Number: jp = {{"type", "integer"}, {"minimum", p.min}, {"maximum", p.max}}; break;
                case ToolParamType::Integer: jp = {{"type", "integer"}, {"minimum", p.min}, {"maximum", p.max}}; break;
                case ToolParamType::Boolean: jp = {{"type", "boolean"}}; break;
                case ToolParamType::Choice: jp = {{"enum", p.choices}}; break;
                case ToolParamType::Track: jp = {{"enum", trackNames}}; break;
                case ToolParamType::Bus: jp = {{"enum", busNames}}; break;
                case ToolParamType::Text: jp = {{"type", "string"}, {"maxLength", p.maxLength}}; break;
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
    // "steps" antes que "reply": el modelo decide los pasos y despues los resume.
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
        "Eres SURGE PRODUCER, el asistente de produccion musical de SURGE STUDIO AI. Respondes en espanol.\n"
        "Solo puedes actuar con estas herramientas (nada mas: no hay archivos, internet ni ordenes del sistema):\n";
    for (const ToolSpec& t : toolCatalog()) {
        s += "- " + t.name + "(";
        for (size_t i = 0; i < t.params.size(); ++i) {
            const ToolParam& p = t.params[i];
            if (i) s += ", ";
            s += p.name;
            if (!p.required) s += "?";
            if (p.type == ToolParamType::Choice) {
                s += ": ";
                for (size_t k = 0; k < p.choices.size(); ++k) s += (k ? "|" : "") + p.choices[k];
            } else if (p.type == ToolParamType::Number || p.type == ToolParamType::Integer) {
                s += ": " + num(p.min) + ".." + num(p.max);
            } else if (p.type == ToolParamType::Boolean) {
                s += ": true|false";
            }
        }
        s += "): " + t.description + "\n";
    }
    s += "\nResponde SOLO con un objeto JSON, sin texto antes ni despues:\n"
         "{\"steps\": [{\"tool\": \"nombre\", \"args\": {...}}], \"reply\": \"frase corta\"}\n"
         "Reglas:\n"
         "- Usa los nombres de pista exactos de la lista de abajo. Para la pista que crea el propio plan usa \"@ultima\".\n"
         "- \"sube/baja X dB\" = track_adjust_volume (delta_db positivo o negativo). \"pon a X dB\" = track_set_volume.\n"
         "- Izquierda = pan negativo, derecha = pan positivo (30 si no dice cuanto).\n"
         "- Silenciar = track_mute con on=true. Reverb en una pista = track_send_reverb. Masterizar = master_auto "
         "(Spotify/YouTube = streaming). Exportar = export_song. Mezclar todo = auto_mix.\n"
         "- Crear musica nueva (acordes, bajo, bateria, melodia) = compose_chords, compose_bass, compose_drums, "
         "compose_melody; cada una crea su propia pista.\n"
         "- Quitar silencios, bajar o quitar respiraciones, dividir por golpes y alinear dobles con la voz = "
         "edit_strip_silence, edit_breaths, edit_split_transients, edit_align.\n"
         "- Un paso por accion pedida; nada que no se haya pedido. Borrar solo si lo piden nombrando la pista.\n"
         "- \"@ultima\" SOLO para una pista creada antes en este mismo plan.\n"
         "- \"reply\" dice en futuro lo que se va a hacer (\"Bajo el beat 3 dB\"); la persona lo confirma despues.\n"
         "- Si no se puede hacer con las herramientas, \"steps\" vacio y explicalo en \"reply\". No inventes pistas.\n"
         "Ejemplo (con pistas \"Voz\" y \"Beat\"): \"sube la voz 2 dB, ponle reverb y masteriza para spotify\" ->\n"
         "{\"steps\": [{\"tool\": \"track_adjust_volume\", \"args\": {\"track\": \"Voz\", \"delta_db\": 2}}, "
         "{\"tool\": \"track_send_reverb\", \"args\": {\"track\": \"Voz\"}}, "
         "{\"tool\": \"master_auto\", \"args\": {\"target\": \"streaming\"}}], "
         "\"reply\": \"Subo la voz 2 dB, la mando a la reverb y masterizo para streaming.\"}\n\n";
    if (!ctx.hasProject) {
        s += "Estado: no hay ningun proyecto abierto.\n";
        return s;
    }
    s += "Estado del proyecto: tempo " + num(ctx.bpm) + " BPM";
    if (!ctx.key.empty()) s += ", tonalidad " + ctx.key;
    s += ", master " + dbText(ctx.masterVolumeDb) + (ctx.masteringActive ? ", con mastering" : ", sin mastering") + ".\n";
    s += "Pistas:\n";
    if (ctx.tracks.empty()) s += "(ninguna)\n";
    for (const ProducerTrack& t : ctx.tracks) {
        s += "- \"" + t.name + "\" (" + trackRoleName(t.role) + (t.instrument ? ", instrumento" : "") +
             (t.hasClips ? "" : ", vacia") + "): volumen " + dbText(t.volumeDb) + ", panorama " + num(t.pan * 100.0) +
             (t.mute ? ", silenciada" : "") + (t.solo ? ", en solo" : "") + "\n";
    }
    s += "Buses:";
    if (ctx.buses.empty()) s += " ninguno";
    for (size_t i = 0; i < ctx.buses.size(); ++i) s += (i ? ", \"" : " \"") + ctx.buses[i] + "\"";
    s += "\n";
    return s;
}

}  // namespace surge
