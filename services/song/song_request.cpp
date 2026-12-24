// La petición: lo que la frase del estilo dice de la voz, semillas y propuestas.
#include <algorithm>

#include "services/song/song_internal.h"

namespace surge::song {

const char* deliveryKey(Delivery d) {
    static const char* k[] = {"auto", "cantado", "melodico", "hablado"};
    return k[std::clamp(int(d), 0, 3)];
}
const char* deliveryName(Delivery d) {
    static const char* k[] = {"Según el género", "Cantado", "Rap melódico", "Rap hablado"};
    return k[std::clamp(int(d), 0, 3)];
}
bool deliveryFromKey(const std::string& key, Delivery& out) {
    for (int i = 0; i < int(Delivery::Count); ++i)
        if (key == deliveryKey(Delivery(i))) {
            out = Delivery(i);
            return true;
        }
    return false;
}
const char* voiceRoleKey(VoiceRole r) {
    static const char* k[] = {"lead", "double", "harmony", "adlib"};
    return k[std::clamp(int(r), 0, 3)];
}

SongSeeds SongSeeds::from(uint32_t seed) {
    SongSeeds s;
    s.rhythm = mixSeed(seed, 0x51);
    s.melody = mixSeed(seed, 0x52);
    s.parts = mixSeed(seed, 0x53);
    return s;
}

bool SongRequest::operator==(const SongRequest& o) const {
    return lyrics == o.lyrics && beat == o.beat && accent == o.accent && verse == o.verse && chorus == o.chorus && voice.low == o.voice.low && voice.mid == o.voice.mid &&
           voice.high == o.voice.high && singer == o.singer && ownWay == o.ownWay && ownFlow == o.ownFlow && heldVerse == o.heldVerse && heldChorus == o.heldChorus && seeds == o.seeds && transpose == o.transpose && pace == o.pace && doubles == o.doubles && harmonies == o.harmonies && adlibs == o.adlibs &&
           tune == o.tune && repeatChorus == o.repeatChorus;
}

SongRequest forVoice(SongRequest r, const voice::VoiceRange& range, const voice::SingerHabits& habits) {
    const FlowDef was = flowFor(r);
    r.voice = range;
    r.singer = habits;
    r.singer.flow = {};   // la melodía es la que había, con el ritmo con el que se escribió: con el de quien viene, si se pide
    const FlowDef now = flowFor(r);
    if (now.verse != was.verse) r.heldVerse = was.verse;
    if (now.chorus != was.chorus) r.heldChorus = was.chorus;
    return r;
}

const std::vector<Singer>& singers() {
    static const std::vector<Singer> k = {{"De mujer", "una mujer", voice::rangeForRegister("aguda")}, {"Mujer, grave", "una mujer de voz grave", {140, 185, 310}}, {"De hombre", "un hombre", {98, 139, 233}},
                                          {"Hombre, grave", "un hombre de voz grave", voice::rangeForRegister("grave")}};
    return k;
}
int singerOf(const voice::VoiceRange& v) {
    const auto& k = singers();
    for (size_t i = 0; i < k.size(); ++i)
        if (k[i].range.low == v.low && k[i].range.mid == v.mid && k[i].range.high == v.high) return int(i);
    return -1;
}

namespace {

struct Phrase {
    std::string words;   // sin tildes, en minúsculas
    const char* said;    // lo que se enseña
    void (*set)(SongRequest&);
    std::vector<std::string> each = {};   // las mismas, una a una
};

// De más larga a más corta: gana la primera que encaja.
const std::vector<Phrase>& phrases() {
    static const std::vector<Phrase> k = [] {
        std::vector<Phrase> v = {
            {"todo rapeado", "Voz: rapeada, también el estribillo", [](SongRequest& r) { r.verse = r.chorus = Delivery::Spoken; }},
            {"todo hablado", "Voz: hablada, también el estribillo", [](SongRequest& r) { r.verse = r.chorus = Delivery::Spoken; }},
            {"rap hablado", "Versos: rap hablado", [](SongRequest& r) { r.verse = Delivery::Spoken; }},
            {"rapeado", "Versos: rapeados", [](SongRequest& r) { r.verse = Delivery::Spoken; }},
            {"rapeada", "Versos: rapeados", [](SongRequest& r) { r.verse = Delivery::Spoken; }},
            {"rapeando", "Versos: rapeados", [](SongRequest& r) { r.verse = Delivery::Spoken; }},
            {"rap melodico", "Versos: rap melódico", [](SongRequest& r) { r.verse = Delivery::Melodic; }},
            {"voz melodica", "Versos: rap melódico", [](SongRequest& r) { r.verse = Delivery::Melodic; }},
            {"flow melodico", "Versos: rap melódico", [](SongRequest& r) { r.verse = Delivery::Melodic; }},
            {"todo cantado", "Voz: cantada", [](SongRequest& r) { r.verse = r.chorus = Delivery::Sung; }},
            {"versos cantados", "Versos: cantados", [](SongRequest& r) { r.verse = Delivery::Sung; }},
            {"bien cantado", "Voz: cantada", [](SongRequest& r) { r.verse = r.chorus = Delivery::Sung; }},
            {"cantado", "Voz: cantada", [](SongRequest& r) { r.verse = r.chorus = Delivery::Sung; }},
            {"cantada", "Voz: cantada", [](SongRequest& r) { r.verse = r.chorus = Delivery::Sung; }},
            {"con mucho autotune", "Afinación: autotune muy marcado", [](SongRequest& r) { r.tune = 1.0f; }},
            {"mucho autotune", "Afinación: autotune muy marcado", [](SongRequest& r) { r.tune = 1.0f; }},
            {"con poco autotune", "Afinación: autotune suave", [](SongRequest& r) { r.tune = 0.35f; }},
            {"poco autotune", "Afinación: autotune suave", [](SongRequest& r) { r.tune = 0.35f; }},
            {"sin autotune", "Afinación: natural, sin autotune", [](SongRequest& r) { r.tune = 0.1f; }},
            {"con autotune", "Afinación: con autotune", [](SongRequest& r) { r.tune = 0.85f; }},
            {"autotune", "Afinación: con autotune", [](SongRequest& r) { r.tune = 0.85f; }},
            {"voz natural", "Afinación: natural", [](SongRequest& r) { r.tune = 0.15f; }},
            {"sin segundas voces", "Sin coros", [](SongRequest& r) { r.harmonies = 0; }},
            {"sin voces de fondo", "Sin coros ni dobles", [](SongRequest& r) { r.harmonies = r.doubles = r.adlibs = 0; }},
            {"sin coros", "Sin coros", [](SongRequest& r) { r.harmonies = 0; }},
            {"con muchos coros", "Con muchos coros", [](SongRequest& r) { r.harmonies = 2; }},
            {"muchos coros", "Con muchos coros", [](SongRequest& r) { r.harmonies = 2; }},
            {"con coros", "Con coros", [](SongRequest& r) { r.harmonies = std::max(r.harmonies, 1); }},
            {"con segundas voces", "Con coros", [](SongRequest& r) { r.harmonies = std::max(r.harmonies, 1); }},
            {"con segunda voz", "Con coros", [](SongRequest& r) { r.harmonies = std::max(r.harmonies, 1); }},
            {"sin dobles", "Sin dobles", [](SongRequest& r) { r.doubles = 0; }},
            {"con dobles", "Con dobles", [](SongRequest& r) { r.doubles = 2; }},
            {"sin adlibs", "Sin adornos de voz", [](SongRequest& r) { r.adlibs = 0; }},
            {"sin ad libs", "Sin adornos de voz", [](SongRequest& r) { r.adlibs = 0; }},
            {"sin adornos", "Sin adornos de voz", [](SongRequest& r) { r.adlibs = 0; }},
            {"con muchos adlibs", "Con muchos adornos de voz", [](SongRequest& r) { r.adlibs = 2; }},
            {"muchos adlibs", "Con muchos adornos de voz", [](SongRequest& r) { r.adlibs = 2; }},
            {"con adlibs", "Con adornos de voz", [](SongRequest& r) { r.adlibs = std::max(r.adlibs, 1); }},
            {"con ad libs", "Con adornos de voz", [](SongRequest& r) { r.adlibs = std::max(r.adlibs, 1); }},
            {"voz mas aguda", "Voz: más aguda", [](SongRequest& r) { r.transpose += 3; }},
            {"voz mas grave", "Voz: más grave", [](SongRequest& r) { r.transpose -= 3; }},
            {"canta mas agudo", "Voz: más aguda", [](SongRequest& r) { r.transpose += 3; }},
            {"canta mas grave", "Voz: más grave", [](SongRequest& r) { r.transpose -= 3; }},
            {"flow rapido", "Voz: más apretada", [](SongRequest& r) { r.pace = 1; }},
            {"rapeo rapido", "Voz: más apretada", [](SongRequest& r) { r.pace = 1; }},
            {"flow lento", "Voz: más suelta", [](SongRequest& r) { r.pace = -1; }},
            {"flow pausado", "Voz: más suelta", [](SongRequest& r) { r.pace = -1; }},
            {"flow relajado", "Voz: más suelta", [](SongRequest& r) { r.pace = -1; }},
            {"repite el estribillo", "El estribillo se repite al final", [](SongRequest& r) { r.repeatChorus = 1; }},
            {"repite el coro", "El estribillo se repite al final", [](SongRequest& r) { r.repeatChorus = 1; }},
            {"sin repetir el estribillo", "El estribillo no se repite", [](SongRequest& r) { r.repeatChorus = 0; }},
            {"sin repetir el coro", "El estribillo no se repite", [](SongRequest& r) { r.repeatChorus = 0; }},
        };
        for (const char* w : {"con acento de espana", "acento de espana", "acento espanol", "con acento espanol", "acento castellano", "espanol de espana"})
            v.push_back({w, "Acento: de España", [](SongRequest& r) { r.accent = Accent::Spain; }});
        for (const char* w : {"con acento latino", "acento latino", "acento mexicano", "acento colombiano", "acento argentino", "acento caribeno", "acento puertorriqueno", "acento dominicano",
                              "acento venezolano", "acento chileno", "acento peruano"})
            v.push_back({w, "Acento: latino", [](SongRequest& r) { r.accent = Accent::Latin; }});
        for (const char* w : {"a su manera", "a su manera de cantar", "con su manera de cantar", "con su manera", "con su estilo de cantar"})
            v.push_back({w, "Voz: a su manera", [](SongRequest& r) { r.ownWay = true; }});
        for (const char* w : {"como canta el", "como canta ella", "como canta la persona", "como la canta el", "como la canta ella", "como lo canta el", "como lo canta ella", "como la cantaria el", "como la cantaria ella",
                              "como lo cantaria el", "como lo cantaria ella", "igual que canta el", "igual que canta ella"})
            v.push_back({w, "Voz: a su manera y con su ritmo", [](SongRequest& r) { r.ownWay = r.ownFlow = true; }});
        for (const char* w : {"sin su manera de cantar", "sin su manera", "con la manera del estilo", "a la manera del estilo"})
            v.push_back({w, "Voz: con la manera del estilo", [](SongRequest& r) { r.ownWay = false; }});
        // Su ritmo: cómo reparte las palabras por el compás. Cada cual lo llama de una forma, y la voz puede ser la de quien lo pide.
        const auto rhythm = [&](const std::string& w, bool own) {
            if (own) v.push_back({w, "Ritmo: el suyo", [](SongRequest& r) { r.ownFlow = true; }});
            else v.push_back({w, "Ritmo: el del estilo", [](SongRequest& r) { r.ownFlow = false; }});
        };
        const std::initializer_list<const char*> does = {"lleve ", "tenga ", "copie ", "use ", "siga ", "imite ", "coja "};
        for (const std::string its : {"su ", "mi "})
            for (const char* what : {"ritmo", "flow", "mismo ritmo", "mismo flow", "propio ritmo", "propio flow", "ritmo de cantar", "fraseo", "cadencia", "forma de rapear", "manera de rapear"}) {
                for (const char* how : {"con ", "ponle ", "dale ", "metele ", "copia ", "copiale ", "usa ", "sigue ", "imita "}) rhythm(how + its + what, true);
                for (const char* how : {"sin ", "quitale ", "no copies ", "no uses ", "que no cante con ", "que no la cante con ", "no quiero que cante con ", "no quiero que la cante con "}) rhythm(how + its + what, false);
                for (const char* how : does) rhythm("que " + (how + its) + what, true), rhythm("que no " + (how + its) + what, false);
            }
        for (const std::string what : {"ritmo", "flow", "mismo ritmo", "mismo flow"}) {
            for (const char* whose : {" que canta el", " que canta ella", " que canta", " de la persona", " de el", " de ella"}) {
                rhythm("con el " + what + whose, true);
                for (const char* how : does) rhythm("que " + (how + ("el " + what)) + whose, true);
            }
            for (const char* whose : {" del estilo", " del genero"}) rhythm("con el " + what + whose, false), rhythm(what + whose, false);
        }
        rhythm("a su ritmo", true), rhythm("a su flow", true);
        // Quién canta. Vale mientras no se elija una voz entrenada, que trae su propio registro.
        const auto singer = [&](std::initializer_list<const char*> how, const char* said, void (*set)(SongRequest&)) {
            for (const char* w : how) v.push_back({w, said, set}), v.push_back({std::string("con ") + w, said, set});
        };
        singer({"voz de mujer", "voz de chica", "voz femenina", "cantado por una mujer", "cantada por una mujer", "cantado por una chica", "cantada por una chica", "que cante una mujer",
                "que cante una chica", "que la cante una mujer", "que la cante una chica", "una cantante", "cantante femenina", "voz aguda de mujer", "voz de mujer aguda", "voz femenina aguda"},
               "Voz: de mujer", [](SongRequest& r) { r.voice = singers()[0].range; });
        singer({"voz grave de mujer", "voz de mujer grave", "voz femenina grave"}, "Voz: de mujer, grave", [](SongRequest& r) { r.voice = singers()[1].range; });
        singer({"voz de hombre", "voz de chico", "voz masculina", "cantado por un hombre", "cantada por un hombre", "cantado por un chico", "cantada por un chico", "que cante un hombre",
                "que cante un chico", "que la cante un hombre", "que la cante un chico", "un cantante", "cantante masculino"},
               "Voz: de hombre", [](SongRequest& r) { r.voice = singers()[2].range; });
        singer({"voz grave de hombre", "voz de hombre grave", "voz masculina grave", "voz grave"}, "Voz: grave", [](SongRequest& r) { r.voice = singers()[3].range; });
        singer({"voz aguda de hombre", "voz de hombre aguda", "voz masculina aguda"}, "Voz: de hombre, aguda", [](SongRequest& r) { r.voice = voice::rangeForRegister("media"); });
        singer({"voz aguda"}, "Voz: aguda", [](SongRequest& r) { r.voice = voice::rangeForRegister("aguda"); });
        for (Phrase& p : v) {
            p.each.resize(1);
            for (const char c : p.words)
                if (c == ' ') p.each.emplace_back();
                else p.each.back() += c;
        }
        std::stable_sort(v.begin(), v.end(), [](const Phrase& a, const Phrase& b) { return a.each.size() > b.each.size(); });
        return v;
    }();
    return k;
}

}  // namespace

std::string readVoiceWords(const std::string& style, SongRequest& r, std::vector<std::string>& said) {
    // Palabras con su sitio en la frase original, para poder quitar las que se gastan.
    struct Word {
        std::string plain;
        size_t from, to;
    };
    std::vector<Word> w;
    for (size_t i = 0; i < style.size();) {
        const auto sep = [](char c) { return c == ' ' || c == ',' || c == '.' || c == ';' || c == '\n' || c == '\t' || c == '(' || c == ')'; };
        if (sep(style[i])) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < style.size() && !sep(style[j])) ++j;
        std::string p = plainText(style.substr(i, j - i));
        if (p == "auto tune" || p == "autotuneado") p = "autotune";
        // «auto tune» separado: se une con la siguiente.
        if (p == "tune" && !w.empty() && w.back().plain == "auto") {
            w.back().plain = "autotune";
            w.back().to = j;
        } else w.push_back({p, i, j});
        i = j;
    }
    std::vector<bool> used(w.size(), false);
    for (const Phrase& p : phrases()) {
        const std::vector<std::string>& want = p.each;
        for (size_t i = 0; i + want.size() <= w.size(); ++i) {
            bool same = true;
            for (size_t k = 0; k < want.size() && same; ++k) same = !used[i + k] && w[i + k].plain == want[k];
            if (!same) continue;
            for (size_t k = 0; k < want.size(); ++k) used[i + k] = true;
            p.set(r);
            if (std::find(said.begin(), said.end(), p.said) == said.end()) said.push_back(p.said);
        }
    }
    std::string rest;
    for (size_t i = 0; i < w.size(); ++i) {
        if (used[i]) continue;
        // Se conservan los signos de detrás: separan ideas.
        const size_t end = i + 1 < w.size() ? w[i + 1].from : style.size();
        rest += style.substr(w[i].from, end - w[i].from);
        if (!rest.empty() && rest.back() != ' ') rest += ' ';
    }
    return trimmed(rest);
}

int flowAsked(const std::string& phrase) {
    SongRequest yes, no;
    std::vector<std::string> said;
    yes.ownFlow = true, no.ownFlow = false;
    readVoiceWords(phrase, yes, said), readVoiceWords(phrase, no, said);
    return yes.ownFlow != no.ownFlow ? -1 : int(yes.ownFlow);   // si no lo nombra, cada una se queda como estaba
}

SongRequest requestFrom(const std::string& lyrics, const std::string& style, uint32_t seed, std::string* summary) {
    SongRequest r;
    r.lyrics = lyrics;
    r.seeds = SongSeeds::from(seed);
    std::vector<std::string> said;
    const std::string rest = readVoiceWords(style, r, said);
    beat::ParsedRequest q = beat::parseRequest(rest, nullptr, seed);
    r.beat = q.request;
    std::string text;
    if (q.kind == beat::RequestKind::Nothing) {
        // Sin estilo: una canción pop, que admite casi cualquier letra.
        r.beat = {};
        r.beat.genre = Genre::Pop;
        r.beat.seeds = beat::BeatSeeds::from(seed);
        text = trimmed(rest).empty() ? "No has dicho el estilo: la hago pop. Puedes pedir otro («trap triste», «balada con piano», «reggaetón romántico»...)."
                                     : "No he entendido el estilo «" + trimmed(rest) + "»: la hago pop. Prueba con un género («trap triste», «balada con piano»...).";
    } else {
        text = q.summary();
    }
    if (summary) {
        for (const std::string& s : said) text += (text.empty() ? "" : "\n") + s + ".";
        *summary = text;
    }
    return r;
}

std::vector<SongRequest> proposals(const SongRequest& r, int count) {
    std::vector<SongRequest> out;
    const std::vector<beat::BeatRequest> beats = beat::proposals(r.beat, count);
    for (size_t i = 0; i < beats.size(); ++i) {
        SongRequest x = r;
        x.beat = beats[i];
        if (i > 0) {
            x.heldVerse = x.heldChorus = Delivery::Auto;
            x.seeds.rhythm = mixSeed(r.seeds.rhythm, 0x700 + uint32_t(i));
            x.seeds.melody = mixSeed(r.seeds.melody, 0x710 + uint32_t(i));
            x.seeds.parts = mixSeed(r.seeds.parts, 0x720 + uint32_t(i));
        }
        out.push_back(std::move(x));
    }
    return out;
}

bool needsNewVoice(const beat::BeatRequest& before, const beat::BeatRequest& after) {
    const beat::BeatPlan a = beat::compose(before), b = beat::compose(after);
    if (a.bpm != b.bpm || a.num != b.num || a.den != b.den || a.key != b.key || a.scale != b.scale || a.chordTicks != b.chordTicks) return true;
    if (a.chords.size() != b.chords.size() || a.sections.size() != b.sections.size()) return true;
    for (size_t i = 0; i < a.chords.size(); ++i)
        if (a.chords[i].root != b.chords[i].root || a.chords[i].quality != b.chords[i].quality) return true;
    for (size_t i = 0; i < a.sections.size(); ++i)
        if (a.sections[i].kind != b.sections[i].kind || a.sections[i].bars != b.sections[i].bars) return true;
    return false;
}

}  // namespace surge::song
