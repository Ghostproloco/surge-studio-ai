#include "ui/command_search.h"

#include <algorithm>
#include <cctype>
#include <sstream>

#include "services/producer/producer.h"

namespace surge::ui {

namespace {

std::vector<std::string> words(const std::string& text) {
    std::vector<std::string> w;
    std::istringstream in(text);
    for (std::string x; in >> x;) w.push_back(x);
    return w;
}

// Palabras sin tildes ni signos: "Panorama de pista (-100..100)" -> panorama de pista 100 100.
std::vector<std::string> foldedWords(const std::string& text) {
    std::string s = producerNormalize(text);
    for (char& c : s)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '#') c = ' ';
    return words(s);
}

bool hasDigit(const std::string& s) {
    return std::any_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
}

constexpr const char kOptional[] = ", opcional";

// El valor es un numero (dB, bpm, tiempo, tramo) o un texto libre (nombre, estilo).
bool numericHint(std::string hint) {
    if (hint.ends_with(kOptional)) hint.resize(hint.size() - (sizeof kOptional - 1));
    return hasDigit(hint) || hint == "dB" || hint == "bpm" || hint == "valor" || hint == "ms ms" || hint == "m:ss";
}

// Puntos de una palabra buscada en las palabras de la orden; 0 = no esta.
int wordScore(const std::string& q, const std::vector<std::string>& label, const std::vector<std::string>& id, const std::vector<std::string>& also) {
    int best = 0;
    for (size_t i = 0; i < label.size(); ++i) {
        const std::string& w = label[i];
        if (w == q)
            best = std::max(best, i == 0 ? 12 : 9);
        else if (w.compare(0, q.size(), q) == 0)
            best = std::max(best, i == 0 ? 10 : 7);
        else if (q.size() >= 3 && w.find(q) != std::string::npos)
            best = std::max(best, 2);
    }
    for (const std::string& w : id) {
        if (w == q)
            best = std::max(best, 6);
        else if (w.compare(0, q.size(), q) == 0)
            best = std::max(best, 4);
    }
    for (const std::string& w : also) {
        if (w == q)
            best = std::max(best, 11);
        else if (q.size() >= 3 && w.compare(0, q.size(), q) == 0)
            best = std::max(best, 7);
    }
    return best;
}

// «abrir canción desde la letra», «ver mezclador»: en las que abren una ventana, el verbo no dice nada más.
bool opens(const std::string& w) {
    static const char* const k[] = {"abrir", "abre", "abreme", "mostrar", "muestra", "muestrame", "ver", "ventana", "panel"};
    return std::any_of(std::begin(k), std::end(k), [&](const char* x) { return w == x; });
}

bool filler(const std::string& w) {
    static const char* const k[] = {"a", "al", "de", "del", "el", "en", "la", "las", "lo", "los", "un", "una", "y", "con", "por"};
    return std::any_of(std::begin(k), std::end(k), [&](const char* x) { return w == x; });
}

}  // namespace

bool opensWindow(const std::string& name) {
    static const char* const k[] = {"song.open", "beat.create", "media.links", "audio.devices", "voice.library", "voice.train", "voice.alone", "render.export"};
    return name.rfind("view.", 0) == 0 || std::any_of(std::begin(k), std::end(k), [&](const char* x) { return name == x; });
}

std::vector<CommandHit> searchCommands(const std::string& query, const std::vector<CommandText>& all,
                                       const std::vector<std::string>& recent) {
    std::vector<CommandHit> out;
    const std::vector<std::string> raw = words(query);
    if (raw.empty()) {
        for (const std::string& r : recent)
            for (size_t i = 0; i < all.size(); ++i)
                if (all[i].name == r) out.push_back({int(i), "", 1});
        for (size_t i = 0; i < all.size(); ++i)
            if (std::find(recent.begin(), recent.end(), all[i].name) == recent.end()) out.push_back({int(i), "", 0});
        return out;
    }
    std::string head = raw.front();
    std::transform(head.begin(), head.end(), head.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    for (size_t i = 0; i < all.size(); ++i) {
        const CommandText& c = all[i];
        if (c.name == head) {  // identificador exacto: el resto es el valor, tal como se ha escrito
            const size_t at = query.find(raw.front()) + raw.front().size();
            const size_t v = query.find_first_not_of(' ', at);
            std::string value = v == std::string::npos ? "" : query.substr(v);
            while (!value.empty() && value.back() == ' ') value.pop_back();
            out.push_back({int(i), value, 100000});
            continue;
        }
        if (raw.size() == 1 && head.find('.') != std::string::npos) {
            if (c.name.compare(0, head.size(), head) == 0) out.push_back({int(i), "", 5000 - int(c.name.size())});
            continue;
        }
        const std::vector<std::string> label = foldedWords(c.label), id = foldedWords(c.name), also = foldedWords(commandAlso(c.name));
        // Se quita lo minimo del final para que sea el valor: primero nada, luego una palabra, luego dos...
        const size_t most = c.argHint.empty() ? 0 : raw.size() - 1;
        // «tema claro», «añadir efecto delay»: si la última palabra es uno de sus valores, ya está dicho cuál.
        const std::vector<std::string> options = commandOptions(c.argHint);
        const auto option = [&](const std::string& w, bool whole) { return std::any_of(options.begin(), options.end(), [&](const std::string& o) { return whole ? o == w : o.rfind(w, 0) == 0; }); };
        const bool said = raw.size() > 1 && option(producerNormalize(raw.back()), true);
        for (size_t k = said ? 1 : 0; k <= most; ++k) {
            int sum = 0, used = 0;
            bool ok = true;
            for (size_t j = 0; j + k < raw.size() && ok; ++j)
                for (const std::string& q : foldedWords(raw[j])) {
                    if (filler(q) && raw.size() > 1) continue;
                    int p = wordScore(q, label, id, also);
                    if (p == 0 && opens(q) && opensWindow(c.name)) p = 4;
                    ok = ok && p > 0;
                    sum += p;
                    ++used;
                }
            if (!ok || used == 0) continue;
            std::string value;
            bool number = true;
            for (size_t j = raw.size() - k; j < raw.size(); ++j) {
                value += (value.empty() ? "" : " ") + raw[j];
                number = number && hasDigit(raw[j]);
            }
            const bool chosen = said && k == 1;
            if (k > 0 && !chosen && numericHint(c.argHint) && !number) break;  // "volumen hola": no es un valor
            if (k > 0 && !options.empty() && !option(producerNormalize(raw[raw.size() - k]), false)) break;   // ni «hola» un efecto
            // A igualdad, antes la frase corta. Una palabra tomada como valor cuenta en contra: si otra orden las explica todas
            // ("crear pista vocal"), es esa y no un bus llamado "pista vocal".
            int score = 100 * sum / used + 20 * used - (number ? 15 : chosen ? -250 : 400) * int(k) - int(std::min<size_t>(label.size(), 14));
            if (const std::vector<std::string> q = foldedWords(query); k == 0 && q == label) score += 5000;  // su nombre, entero
            else if (k == 0 && q.size() > 1 && q.size() < label.size() && std::equal(q.begin(), q.end(), label.begin())) score += 150;  // o como empieza: "guardar como"
            out.push_back({int(i), value, score});
            break;
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const CommandHit& a, const CommandHit& b) { return a.score > b.score; });
    return out;
}

std::vector<std::string> commandOptions(const std::string& argHint) {
    std::string s = argHint;
    if (s.size() > 2 && s.front() == '[' && s.back() == ']') s = s.substr(1, s.size() - 2);
    if (const size_t k = s.find(" ["); k != std::string::npos) s.resize(k);  // "eq|reverb [cuánto]": se elige y ya
    if (s.find('|') == std::string::npos) return {};
    for (unsigned char c : s)
        if (!(std::islower(c) || std::isdigit(c) || c == '|' || c == '_' || c == '-')) return {};
    std::vector<std::string> out;
    std::istringstream in(s);
    for (std::string x; std::getline(in, x, '|');)
        if (!x.empty()) out.push_back(x);
    return out;
}

std::string defaultValue(const CommandText& c) {
    constexpr const char kSays[] = "por defecto ";
    size_t at = c.label.find(kSays);
    if (at == std::string::npos) return {};
    at += sizeof kSays - 1;
    return c.label.substr(at, c.label.find_first_of("),.;", at) - at);
}

bool valueOptional(const CommandText& c) {
    return c.argHint.starts_with("[") || c.argHint.ends_with(kOptional) || c.label.find("opcional") != std::string::npos || !defaultValue(c).empty();
}

std::vector<CommandValue> commandValues(const CommandText& c, const std::string& typed) {
    std::vector<CommandValue> rows;
    const std::vector<std::string> options = commandOptions(c.argHint);
    const std::string usual = defaultValue(c), want = producerNormalize(typed);
    const size_t from = typed.find_first_not_of(' ');
    if (from == std::string::npos && valueOptional(c)) rows.push_back({usual.empty() ? "Sin valor" : usual, usual.empty() ? "" : "si no escribes nada", c.name});
    for (const std::string& o : options)
        if ((from != std::string::npos || o != usual) && producerNormalize(o).find(want) != std::string::npos) rows.push_back({o, "", c.name + " " + o});
    if (rows.empty() && from != std::string::npos) {  // si no vale, la orden dice que se puede poner
        const std::string value = typed.substr(from, typed.find_last_not_of(' ') + 1 - from);
        rows.push_back({value, "", c.name + " " + value});
    }
    return rows;
}

const char* commandAlso(const std::string& name) {
    static const struct { const char *name, *words; } k[] = {
        {"project.save_as", "copia duplicar renombrar"},
        {"clip.delete", "eliminar quitar suprimir"},
        {"track.delete", "eliminar borrar"},
        {"time.delete", "borrar eliminar trozo compases"},
        {"time.insert", "hueco silencio espacio"},
        {"clip.split", "cortar partir tijera trocear"},
        {"clip.fade", "desvanecer fade difuminar"},
        {"clip.set_gain", "volumen subir bajar"},
        {"clip.normalize", "volumen subir"},
        {"clip.stretch", "acelerar ralentizar estirar rapido lento"},
        {"clip.pitch", "agudo grave transponer afinar subir bajar"},
        {"clip.reverse", "invertir reves"},
        {"clip.import", "anadir subir cargar meter archivo mp3 wav cancion"},
        {"clip.duplicate", "copiar"},
        {"clip.repeat", "copiar loop bucle"},
        {"clip.consolidate", "juntar pegar"},
        {"section.create", "marcador marca marcar seccion"},
        {"view.tune", "afinar autotune desafinado corregir"},
        {"view.restore", "limpiar ruido quitar arreglar"},
        {"view.stems", "acapella karaoke quitar extraer instrumental"},
        {"master.auto", "fuerte volumen mastering sonoridad"},
        {"producer.auto", "mezclar equilibrar"},
        {"producer.listen", "analizar revisar mezcla fallos falla opinion"},
        {"track.repair", "quitar ruido arreglar restaurar"},
        {"track.tune_key", "tonalidad afinar"},
        {"view.lyrics", "letra"},
        {"view.prompter", "karaoke teleprompter"},
        {"render.export", "descargar guardar compartir terminar mp3 wav archivo"},
        {"record.toggle", "microfono cantar"},
        {"record.metronome", "claqueta clic"},
        {"record.measure_latency", "retraso"},
        {"audio.devices", "altavoz auriculares cascos latencia sonido ajustes"},
        {"view.appearance", "tema claro oscuro ajustes"},
        {"view.lights", "leds"},
        {"beat.create", "beat base trap reggaeton drill hacer"},
        {"beat.fit_voice", "acortar alargar duracion instrumental beat"},
        {"music_ai.play", "inteligencia artificial real realista produccion estudio suno instrumental beat"},
        {"music_ai.switch", "inteligencia artificial original comparar"},
        {"view.music_ai", "inteligencia artificial instalar motor red acestep suno"},
        {"voice.nudge", "adelantar atrasar retrasar tarde pronto tiempo destiempo"},
        {"song.open", "generar crear hacer letra"},
        {"voice.train", "clonar entrenamiento rvc"},
        {"voice.alone", "acapella a capela vocales clonar entrenamiento rvc"},
        {"voice.convert", "cambiar"},
        {"media.links", "video url enlace descargar"},
        {"track.send_reverb", "eco sala"},
        {"track.create_vocal", "voz microfono"},
        {"track.mute", "callar"},
        {"fx.add", "reverb eco delay compresor ecualizador filtro distorsion"},
        {"view.producer", "ayuda ia"},
        {"takes.lanes", "versiones"},
        {"transport.play", "escuchar sonar play"},
        {"transport.stop", "parar"},
        {"transport.loop", "loop repetir"},
        {"punch.from_loop", "loop"},
        {"history.undo", "atras"},
        {"project.set_tempo", "bpm velocidad"},
        {"project.set_key", "tono"},
        {"project.download", "copia"},
    };
    for (const auto& x : k)
        if (name == x.name) return x.words;
    return "";
}

const char* commandShortcut(const std::string& name) {
    // Los mismos que App::handleShortcuts.
    static const struct { const char *name, *keys; } k[] = {
        {"project.save", "Ctrl+S"},  {"transport.play", "Espacio"}, {"transport.loop", "L"},  {"clip.split", "S"},
        {"clip.duplicate", "Ctrl+D"}, {"clip.import", "Ctrl+I"},    {"render.export", "Ctrl+E"}, {"record.toggle", "Ctrl+R"},
        {"history.undo", "Ctrl+Z"},  {"history.redo", "Ctrl+Y"},    {"track.mute", "M"},      {"clip.delete", "Supr"},
#ifndef __EMSCRIPTEN__
        {"view.playlist", "F5"},  // en el navegador, F5 recarga la pagina
#endif
        {"view.pianoroll", "F7"},    {"view.mixer", "F9"},
    };
    for (const auto& x : k)
        if (name == x.name) return x.keys;
    return "";
}

}  // namespace surge::ui
