// Cantar: qué líneas faltan, la petición «sing» para el trabajador y cómo se mezclan las voces que devuelve.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>

#include "services/song/song_internal.h"
#include "services/vocal/vocal_analysis.h"

namespace surge::song {

namespace {

using nlohmann::json;

// Qué toma de una línea se quiere. La llevan la principal y las líneas que solo cantan los coros: las demás voces se
// escriben de nuevo con cada cambio.
int takeOf(const Song& s, const std::string& id) {
    int take = 0;
    for (const VoicePart& p : s.parts)
        if (p.id == "principal" || p.id == "coros")
            for (const SungLine& l : p.lines)
                if (l.id == id) take = std::max(take, l.take);
    return take;
}

// Huella de lo que se oye en una línea: sonidos, notas y manera de cantar, en la principal y en las voces que la acompañan.
std::string printOf(const Song& s, const std::string& id) {
    uint64_t h = 1469598103934665603ull;
    const auto add = [&](int64_t v) {
        for (int i = 0; i < 8; ++i) h = (h ^ uint64_t((v >> (8 * i)) & 0xFF)) * 1099511628211ull;
    };
    const auto text = [&](const std::string& t) {
        for (char c : t) h = (h ^ uint64_t((unsigned char)c)) * 1099511628211ull;
        add(int64_t(t.size()));
    };
    const auto ms = [&](int tick) { return std::llround(s.secondsOf(tick) * 1000.0); };
    text(accentKey(s.request.accent));
    for (float v : {s.style.glide, s.style.vibrato, s.style.tune, s.style.energy, s.style.breath, s.style.loose}) add(std::lround(v * 100.0f));
    if (const int take = takeOf(s, id)) add(-take);
    if (!s.request.ownWay) text("como el estilo");
    for (const VoicePart& p : s.parts)
        for (const SungLine& l : p.lines) {
            if (l.id != id) continue;
            text(p.id);
            add(int(l.delivery));
            for (const Syllable& y : l.line.syllables) {
                for (const std::string& f : y.phones) text(f);
                add(y.stress);
            }
            for (const auto& v : l.notes) {
                add(int64_t(v.size()));
                for (const SungNote& n : v) add(ms(n.start)), add(ms(n.end())), add(n.pitch), add(n.velocity);
            }
        }
    char out[20];
    std::snprintf(out, sizeof out, "%016llx", static_cast<unsigned long long>(h));
    return out;
}

constexpr size_t kPrint = 16;   // letras de la huella
// Detrás de la huella va quién la cantó: "@" y ocho cifras que salen del archivo de su voz. En las canciones de antes no está.
std::string tagOf(const std::string& voice) {
    if (voice.empty()) return {};
    uint32_t h = 2166136261u;
    for (char c : voice) h = (h ^ uint32_t((unsigned char)c)) * 16777619u;
    char t[12];
    std::snprintf(t, sizeof t, "@%08x", h);
    return t;
}
std::string tagIn(const std::string& sung) { return sung.size() > kPrint && sung[kPrint] == '@' ? sung.substr(kPrint, 9) : std::string(); }
// ¿Hay versos suyos, además de esos?
bool sangMore(const Song& s, const std::string& voice, const std::set<std::string>& but) {
    const std::string tag = tagOf(voice);
    return std::any_of(s.parts.begin(), s.parts.end(), [&](const VoicePart& p) {
        return std::any_of(p.lines.begin(), p.lines.end(), [&](const SungLine& l) {
            return !but.count(l.id) && l.sung.size() > kPrint && (tagIn(l.sung).empty() ? s.sungBy == voice : tagIn(l.sung) == tag);
        });
    });
}

// La voz, un poco por encima o por debajo de la música según lo que se lleva en cada género (LU).
float aboveMusic(Genre g) {
    switch (g) {
        case Genre::Ballad: return 2.0f;
        case Genre::BoomBap: case Genre::Corrido: return 1.5f;
        case Genre::Trap: case Genre::Drill: case Genre::RnB: return 1.0f;
        case Genre::House: case Genre::LoFi: return -1.0f;
        default: return 0.5f;
    }
}
vocal::Style chainStyle(Genre g) {
    switch (g) {
        case Genre::BoomBap: return vocal::Style::Rap;
        case Genre::RnB: case Genre::LoFi: return vocal::Style::RnB;
        case Genre::Pop: case Genre::Ballad: case Genre::House: case Genre::Corrido: return vocal::Style::Pop;
        default: return vocal::Style::Urban;
    }
}
// Pico habitual de una voz mientras canta (dB): la mediana de los bloques de 10 ms que no son silencio.
double usualPeak(const AudioBuffer& b) {
    const int64_t block = std::max(1, b.sampleRate / 100);
    std::vector<float> peaks;
    for (int64_t at = 0; at + block <= b.frames; at += block) {
        float v = 0;
        for (const auto& ch : b.channels)
            for (int64_t i = at; i < at + block; ++i) v = std::max(v, std::fabs(ch[size_t(i)]));
        if (v >= 1e-4f) peaks.push_back(v);
    }
    if (peaks.empty()) return -200;
    // Lo flojo no cuenta, pero respecto a lo fuerte de siempre y no a un golpe suelto: con el, no quedaria nada mas.
    const auto at = [&](double q) {
        const auto i = peaks.begin() + long(double(peaks.size() - 1) * q);
        std::nth_element(peaks.begin(), i, peaks.end());
        return *i;
    };
    const float loud = at(0.9);
    std::erase_if(peaks, [&](float v) { return v < loud * 0.05f; });
    return 20.0 * std::log10(double(at(0.5)));
}
// Los dobles y los coros son otras tomas, no copias: entran unas milésimas por detrás de la principal, que es la que marca
// la palabra. Dos dobles con los mismos tiempos y la misma semilla saldrían idénticos y no abrirían la voz a los lados.
double lateness(const VoicePart& p, size_t part, size_t line, uint32_t seed) {
    compose::Rng rng(beat::mixSeed(seed, uint32_t(part * 1000 + line)));
    switch (p.role) {
        case VoiceRole::Double: return (p.pan < 0 ? 6 : 15) / 1000.0 + rng.below(9) / 1000.0;
        case VoiceRole::Harmony: return (4 + rng.below(9)) / 1000.0;
        default: return 0;
    }
}
// Las voces de apoyo no llevan cuerpo: se quedan detrás y no tapan a la principal. Y las que cantan a la vez que ella tampoco
// llevan brillo: con otra toma encima, cada consonante sonaría dos o tres veces y la letra se entendería peor. Los adornos sí
// lo llevan, porque suenan en los huecos.
void sitBehind(vocal::ChainPlan& plan, bool adlib) {
    using namespace fxp;
    Effect *first = nullptr, *tone = nullptr;
    for (Effect& e : plan.chain)
        if (e.type == FxType::Eq) {
            if (!first) first = &e;
            tone = &e;
        }
    if (!first) return;
    first->params[EqHpf] = std::max(first->params[EqHpf], adlib ? 230.0f : 170.0f);
    if (adlib || tone == first) return;
    tone->params[EqP3G] = -4.0f;
    tone->params[EqHsG] = -6.0f;
    plan.notes.erase(std::remove_if(plan.notes.begin(), plan.notes.end(), [](const std::string& n) { return n.rfind("EQ de tono", 0) == 0; }), plan.notes.end());
    plan.notes.push_back("EQ de tono: -4 dB de presencia y -6 dB de aire. Las consonantes las pone la voz principal.");
}
struct Space {
    float reverb, delay;
};
Space spaceOf(Genre g) {
    switch (g) {
        case Genre::Ballad: return {-11, -22};
        case Genre::RnB: return {-12, -18};
        case Genre::LoFi: return {-13, -20};
        case Genre::House: return {-14, -17};
        case Genre::Pop: return {-15, -21};
        case Genre::Trap: case Genre::Afrobeat: return {-17, -19};
        case Genre::Corrido: return {-18, -60};
        case Genre::BoomBap: return {-21, -26};
        case Genre::Drill: return {-19, -22};
        default: return {-17, -20};
    }
}

}  // namespace

bool sungAlike(const Song& a, const std::string& lineA, const Song& b, const std::string& lineB, int& shift) {
    if (a.bpm != b.bpm || !(a.style == b.style) || a.request.accent != b.request.accent || a.request.ownWay != b.request.ownWay || takeOf(a, lineA) != takeOf(b, lineB)) return false;
    const auto voices = [](const Song& s, const std::string& id) {
        std::vector<std::pair<std::string, const SungLine*>> v;
        for (const VoicePart& p : s.parts)
            for (const SungLine& l : p.lines)
                if (l.id == id && !l.empty()) v.push_back({p.id, &l});
        return v;
    };
    const auto x = voices(a, lineA), y = voices(b, lineB);
    if (x.empty() || x.size() != y.size()) return false;
    shift = y[0].second->from - x[0].second->from;
    for (size_t i = 0; i < x.size(); ++i) {
        const SungLine &p = *x[i].second, &q = *y[i].second;
        if (x[i].first != y[i].first || p.delivery != q.delivery || p.notes.size() != q.notes.size() || p.line.syllables.size() != q.line.syllables.size()) return false;
        for (size_t k = 0; k < p.line.syllables.size(); ++k)
            if (p.line.syllables[k].phones != q.line.syllables[k].phones || p.line.syllables[k].stress != q.line.syllables[k].stress) return false;
        for (size_t k = 0; k < p.notes.size(); ++k) {
            if (p.notes[k].size() != q.notes[k].size()) return false;
            for (size_t n = 0; n < p.notes[k].size(); ++n) {
                SungNote m = p.notes[k][n];
                m.start += shift;
                if (!(m == q.notes[k][n])) return false;
            }
        }
    }
    return true;
}

bool sungOwnWay(const Song& s, const std::string& voice) { return s.sungOwn.count(tagOf(voice)) != 0; }

std::vector<std::string> pendingLines(const Song& s, const std::string& voice) {
    std::vector<std::string> out;
    if (!s.ok || s.parts.empty()) return out;
    const std::string tag = tagOf(voice);
    const auto others = [&](const SungLine& l) {   // la cantó otra voz: puede ser solo un verso
        const std::string had = tagIn(l.sung);
        return !voice.empty() && (had.empty() ? !s.sungBy.empty() && s.sungBy != voice : had != tag);
    };
    std::set<std::string> seen;
    const auto look = [&](const VoicePart& p) {
        for (const SungLine& l : p.lines)
            if (!l.empty() && seen.insert(l.id).second && (l.sung.compare(0, kPrint, printOf(s, l.id)) != 0 || others(l))) out.push_back(l.id);
    };
    look(s.parts[0]);
    // Líneas que solo cantan los coros (las que van entre paréntesis en la letra).
    for (const VoicePart& p : s.parts)
        if (p.id == "coros") look(p);
    return out;
}

void markSung(Song& s, const std::vector<std::string>& lines, const std::string& voice, bool own) {
    // En las canciones de antes la voz solo consta en 'sungBy': se apunta en cada línea antes de que la cambie otra.
    if (!voice.empty() && !s.sungBy.empty() && voice != s.sungBy)
        for (VoicePart& p : s.parts)
            for (SungLine& l : p.lines)
                if (l.sung.size() > kPrint && tagIn(l.sung).empty()) l.sung.insert(kPrint, tagOf(s.sungBy));
    if (own) s.sungOwn.insert(tagOf(voice));
    else if (!voice.empty() && !sangMore(s, voice, {lines.begin(), lines.end()})) s.sungOwn.erase(tagOf(voice));
    if (!voice.empty()) s.sungBy = voice;
    for (const std::string& id : lines) {
        // Detrás de la huella, las pistas que la cantaron: si luego sobra una, se sabe cuál hay que callar.
        const std::string print = printOf(s, id);
        std::string tracks = ",";
        for (const VoicePart& p : s.parts)
            if (std::any_of(p.lines.begin(), p.lines.end(), [&](const SungLine& l) { return l.id == id && !l.empty(); })) tracks += p.id + ",";
        for (VoicePart& p : s.parts)
            if (p.id == "principal" || p.id == "coros")
                for (SungLine& l : p.lines)
                    if (l.id == id) l.sung = print + (voice.empty() ? tagIn(l.sung) : tagOf(voice)) + tracks;
    }
}

std::vector<std::string> landSung(Song& now, const Song& base, const Song& sent, const std::vector<std::string>& rewritten, SingJob& job) {
    const Song was = now;
    bool changed = false;
    for (const std::string& id : rewritten) {
        const SungLine *b = base.find(id), *x = sent.find(id);
        SungLine* n = now.find(id);
        if (!b || !x || !n || n->from != b->from || n->to != b->to || n->notes != b->notes || !(n->line == b->line)) continue;
        *n = *x;
        changed = true;
    }
    if (changed) refreshBackings(now, was);
    const auto setTake = [&](const std::string& id, int take) {
        for (VoicePart& p : now.parts)
            for (SungLine& l : p.lines)
                if (l.id == id) l.take = take;
    };
    std::vector<std::string> lost;
    std::erase_if(job.lines, [&](const std::string& id) {
        const int had = takeOf(now, id);
        setTake(id, takeOf(sent, id));
        if (printOf(now, id) == printOf(sent, id)) return false;
        setTake(id, had);
        lost.push_back(id);
        return true;
    });
    return lost;
}

bool dropFailed(Song& s, SingJob& job, const std::vector<std::string>& failed) {
    for (const std::string& id : failed) {
        std::erase(job.lines, id);
        for (VoicePart& p : s.parts)
            for (SungLine& l : p.lines)   // la huella deja de casar, pero se sigue sabiendo qué voces la tenían
                if (l.id == id && l.sung.size() > kPrint) l.sung.replace(0, kPrint, kPrint, '-');
    }
    return !job.lines.empty();
}

bool makeSingJob(const Song& s, const voice::VoiceCard& voice, const SingOptions& o, SingJob& out, std::string& error) {
    out = SingJob{};
    if (!s.ok || s.parts.empty()) {
        error = "No hay ninguna canción que cantar. Créala antes desde la letra.";
        return false;
    }
    if (voice.path.empty()) {
        error = "Elige la voz entrenada que va a cantar.";
        return false;
    }
    if (const std::string why = voice.rights.missing(); !why.empty()) {
        error = "Falta el permiso de esta voz: " + why + ". Complétalo en la ficha de la voz y vuelve a intentarlo.";
        return false;
    }
    if (o.outDir.empty()) {
        error = "Falta la carpeta donde guardar las voces. Guarda el proyecto y vuelve a intentarlo.";
        return false;
    }
    const std::set<std::string> only(o.lines.begin(), o.lines.end());
    const auto wanted = [&](const SungLine& l) { return !l.empty() && (only.empty() || only.count(l.id)); };
    // Si solo se cantan unas líneas, el WAV empieza poco antes de la primera: cantar una no cuesta como cantarlas todas.
    double from = 1e18, to = 0;
    for (const VoicePart& p : s.parts)
        for (const SungLine& l : p.lines)
            if (wanted(l)) from = std::min(from, s.secondsOf(l.start())), to = std::max(to, s.secondsOf(l.end()));
    if (to <= 0) {
        error = only.empty() ? "Esta canción no tiene ninguna línea que cantar." : "Esas líneas ya no están en la canción. Vuelve a elegirlas.";
        return false;
    }
    out.origin = only.empty() ? 0.0 : std::max(0.0, std::floor((from - 1.0) * 10.0) / 10.0);
    out.seconds = only.empty() ? s.seconds() : std::min(s.seconds() - out.origin, to - out.origin + 2.0);
    out.voice = voice.path;
    const auto sec = [&](int tick, double late) { return std::round((s.secondsOf(tick) - out.origin + late) * 1e5) / 1e5; };
    const auto r3 = [](double v) { return std::round(v * 1000.0) / 1000.0; };
    json parts = json::array();
    std::set<std::string> lines;
    for (size_t k = 0; k < s.parts.size(); ++k) {
        const VoicePart& p = s.parts[k];
        if (o.skip.count(p.id)) continue;
        json jl = json::array();
        std::vector<const SungLine*> order;
        for (const SungLine& l : p.lines)
            if (!l.empty()) order.push_back(&l);
        std::stable_sort(order.begin(), order.end(), [](const SungLine* a, const SungLine* b) { return a->start() < b->start(); });
        double before = 0;
        for (const SungLine* l : order) {
            // Lo que hay de silencio delante, en la canción entera: cantada suelta, la línea respira igual que en su sitio.
            const double gap = std::max(0.0, s.secondsOf(l->start()) - before);
            before = std::max(before, s.secondsOf(l->end()));
            if (!wanted(*l)) continue;
            json syl = json::array();
            const double late = lateness(p, k, size_t(l - p.lines.data()), o.seed);
            for (size_t i = 0; i < l->notes.size(); ++i) {
                const Syllable& y = l->line.syllables[i];
                json notes = json::array();
                for (const SungNote& n : l->notes[i]) notes.push_back({{"t", sec(n.start, late)}, {"d", std::round(s.secondsOf(n.length) * 1e5) / 1e5}, {"midi", n.pitch}, {"vel", r3(n.velocity / 127.0)}});
                if (notes.empty()) continue;
                syl.push_back({{"text", y.text}, {"word", y.word}, {"phones", y.phones}, {"stress", y.stress}, {"core", y.core}, {"notes", std::move(notes)}});
            }
            if (syl.empty()) continue;
            // 'delivery', 'core', 'take' y 'gap' son añadidos opcionales al contrato: cómo se dice la línea, qué sonido se
            // sostiene, qué toma es y el silencio que tiene delante.
            jl.push_back({{"id", l->id}, {"text", l->line.text}, {"delivery", l->delivery == Delivery::Spoken ? "spoken" : l->delivery == Delivery::Melodic ? "melodic" : "sung"},
                          {"take", takeOf(s, l->id)}, {"gap", r3(gap)}, {"syllables", std::move(syl)}});
            lines.insert(l->id);
        }
        if (jl.empty()) continue;
        const std::string file = p.id + ".wav";
        // 'seed' por parte es otro añadido opcional: cada voz, su toma.
        parts.push_back({{"id", p.id}, {"role", voiceRoleKey(p.role)}, {"output", file}, {"seed", k == 0 ? o.seed : beat::mixSeed(o.seed, uint32_t(k)) % 1000000u}, {"lines", std::move(jl)}});
        const bool slash = o.outDir.back() == '/' || o.outDir.back() == '\\';
        out.outputs.push_back({p.id, o.outDir + (slash ? "" : "/") + file});
        parts.back()["output"] = out.outputs.back().path;
    }
    for (const VoicePart& p : s.parts)
        for (const SungLine& l : p.lines)
            if (lines.erase(l.id)) out.lines.push_back(l.id);
    if (out.outputs.empty()) {
        error = "En esos versos no hay ninguna nota que cantar. Pide otra melodía para ellos.";
        return false;
    }
    json& j = out.request;
    j = {{"model", voice.path},
         {"index", voice.index},
         {"base_dir", o.baseDir},
         {"guide_dir", o.guideDir},
         {"output", out.outputs.front().path},
         {"out_sr", o.sampleRate},
         {"seconds", r3(out.seconds)},
         {"accent", accentKey(s.request.accent)},
         {"guide_voice", o.guideVoice},
         {"seed", o.seed},
         {"device", o.device},
         {"precision", o.precision},
         {"threads", o.threads},
         {"cancel_file", o.cancelFile},
         {"bpm", s.bpm},
         {"style", {{"glide", r3(s.style.glide)}, {"vibrato", r3(s.style.vibrato)}, {"tune", r3(s.style.tune)}, {"energy", r3(s.style.energy)}, {"breath", r3(s.style.breath)}, {"loose", r3(s.style.loose)}}},
         {"parts", std::move(parts)}};
    if (const voice::VoiceRange range = voice.range(); range.known()) j["voice_range"] = voice::rangeToJson(range);
    // Cómo canta ella, para que quien canta lo haga a su manera. Lo que se ha pedido con palabras o botones manda sobre eso. Unos versos sueltos, como los que ya
    // cantó: retocar uno en una canción de antes de saberlo no puede desentonar del resto.
    if (json m = voice.manner(); m.is_object() && s.request.ownWay && (only.empty() || sungOwnWay(s, voice.path) || !sangMore(s, voice.path, only))) {
        out.own = true;
        j["manner"] = std::move(m);
        j["asked"] = s.request.tune >= 0 ? json::array({"tune"}) : json::array();
    }
    return true;
}

voice::SungRange fitTo(const Song& s, const voice::VoiceRange& v) {
    voice::SungRange r;
    if (!v.known()) return r;
    // Cantar más agudo que hablando es lo normal: solo se avisa si va tan lejos que la voz se estropea.
    constexpr double kUnder = 4, kOver = 12, kForced = 0.03;
    const double low = pitch::hzToMidi(v.low), high = pitch::hzToMidi(v.high);
    std::map<int, double> length;  // cuánto se canta de cada nota
    double total = 0;
    for (const VoicePart& p : s.parts)
        for (const SungLine& l : p.lines)
            for (const auto& syllable : l.notes)
                for (const SungNote& n : syllable) length[n.pitch] += n.length, total += n.length;
    if (total <= 0) return r;
    const auto below = [&](double edge, int step) { double t = 0; for (const auto& [m, d] : length) if (m + step < edge) t += d; return t / total; };
    const auto above = [&](double edge, int step) { double t = 0; for (const auto& [m, d] : length) if (m + step > edge) t += d; return t / total; };
    const auto outside = [&](int step) { return below(low - kUnder, step) + above(high + kOver, step); };
    r.known = true;
    r.below = below(low, 0);
    r.above = above(high, 0);
    const double now = outside(0);
    if (now < kForced) return r;
    int best = 0;
    double least = std::round(now * 100);
    for (int k = 1; k <= SongRequest::kMaxTranspose; ++k)
        for (int step : {-k, k})
            if (const double o = std::round(outside(step) * 100); o < least) least = o, best = step;
    if (outside(best) <= 0.5 * now) r.suggest = best;  // si abarca más que la voz, moverla no arregla nada
    return r;
}

std::vector<VoiceMix> planVoices(const Song& s, const std::vector<SungFile>& files, double musicLufs, const std::atomic<bool>* cancel, std::atomic<double>* progress) {
    using namespace fxp;
    std::vector<VoiceMix> out;
    const Genre g = s.beat.genre;
    const Space space = spaceOf(g);
    const double target = musicLufs + aboveMusic(g);
    double done = 0;
    const auto tell = [&](double part) {  // cada voz se oye tres veces: medirla, con su cadena y el nivel que queda
        if (progress) progress->store((done + part) / double(std::max<size_t>(1, files.size())));
    };
    for (const SungFile& f : files) {
        if (cancel && cancel->load()) return {};
        tell(0);
        const auto part = std::find_if(s.parts.begin(), s.parts.end(), [&](const VoicePart& p) { return p.id == f.part; });
        ++done;
        if (part == s.parts.end() || !f.media || !f.media->buffer) continue;
        VoiceMix m;
        m.part = f.part;
        m.pan = part->pan;
        const bool lead = part->role == VoiceRole::Lead, adlib = part->role == VoiceRole::Adlib;
        m.reverbDb = space.reverb + (lead ? 0.0f : 4.0f);
        m.delayDb = space.delay <= -60 ? -60.0f : space.delay + (adlib ? 7.0f : 0.0f);
        const vocal::Report r = vocal::analyze(*f.media->buffer, cancel);
        tell(-0.6);
        vocal::ChainOptions o;
        o.style = chainStyle(g);
        o.gate = false;   // la voz sale del trabajador sin ruido de sala; una puerta solo se comería finales
        vocal::ChainPlan plan = vocal::planChain(r, o);
        if (!plan.ok || !r.ok) {
            m.volumeDb = part->volumeDb;
            m.notes.push_back("No se ha podido medir «" + part->name + "»: se queda sin efectos. Revisa que el audio no esté en silencio.");
            out.push_back(std::move(m));
            continue;
        }
        if (!lead) sitBehind(plan, adlib);
        vocal::simulate(*f.media->buffer, r, s.bpm, plan, cancel);
        if (cancel && cancel->load()) return {};
        const double have = plan.simulated && plan.lufsAfter > -70 ? plan.lufsAfter : r.lufs;
        if (lead)
            if (const auto done = applyChain(*f.media->buffer, plan.chain, s.bpm, nullptr, cancel)) m.peakDb = usualPeak(*done);
        m.volumeDb = float(target - have) + (lead ? 0.0f : part->volumeDb);
        m.chain = std::move(plan.chain);
        m.notes = std::move(plan.notes);
        out.push_back(std::move(m));
    }
    // Con una música muy fuerte no hay volumen que llegue: en vez de dejar la voz enterrada, y los coros tan altos como ella, baja la música.
    const auto lead = std::find_if(out.begin(), out.end(), [](const VoiceMix& m) { return m.part == "principal"; });
    const float over = lead == out.end() ? 0.0f : std::max(0.0f, lead->volumeDb - 6.0f);
    if (over > 0) lead->musicDb = -over;
    for (VoiceMix& m : out) {
        if (m.chain.empty()) continue;
        m.volumeDb = std::clamp(m.volumeDb - over, -40.0f, 6.0f);
        char t[120];
        std::snprintf(t, sizeof t, "Volumen %+.1f dB, con la música a %.1f LUFS.", double(m.volumeDb), musicLufs - double(over));
        m.notes.push_back(t);
    }
    return out;
}

}  // namespace surge::song
