// La voz que graba o trae la persona encima de una canción desde la letra: al cambiar la canción, cada frase se va con su verso, entera y al tempo nuevo.
// Cada verso «grabado» es un audio que vale otra cosa: así se sabe cuál suena en cada momento, también después de estirarlo.
#include <algorithm>
#include <cmath>

#include "engine/timeline/clip_stretch.h"
#include "engine/timeline/edit_time.h"
#include "services/producer/ear.h"
#include "services/producer/replies.h"
#include "services/projects/project_io.h"
#include "services/song/song_internal.h"
#include "song_letras.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surge::song;
using namespace surgetest;

namespace {

// Lo que hace la aplicación al abrirse: quitar o mover partes pasa por aquí. Con 'pool' se oye la voz.
struct Hooks {
    explicit Hooks(const MediaPool* pool = nullptr) {
        edit::beforeTimeEdit = [=](Project& x, const std::vector<int64_t>& at) { cutByParts(x, at, pool); };
        edit::afterTimeEdit = [=, this](Project& x, const std::vector<int64_t>& at) { said += joinByParts(x, at, pool); };
        edit::beforeTimeDelete = [=, this](Project& x, const std::vector<std::pair<std::string, Clip>>& gone) { said += keepCut(x, gone, pool); };
    }
    ~Hooks() {
        edit::beforeTimeEdit = edit::afterTimeEdit = nullptr;
        edit::beforeTimeDelete = nullptr;
    }
    std::string said;   // lo que se le contaría a la persona
};

struct Booth {
    Project p;
    MediaPool pool;
    std::string voice;                          // su pista
    std::map<std::string, float> says;          // qué vale cada verso, por lo que dice

    explicit Booth(const std::string& style) : Booth(request(style)) {}
    explicit Booth(const SongRequest& q) {
        Song s = song::compose(q);
        CHECK(s.ok);
        PutOptions o;
        o.fresh = true;
        PutResult r;
        std::string error;
        const beat::BeatBuild b = music(s);
        CHECK(putSong(p, s, &b, pool, o, r, error));
    }

    static SongRequest request(const std::string& style) {
        for (const auto& l : songtest::letras())
            if (style == l.key) {
                SongRequest q = requestFrom(l.text, l.style, 1);
                q.voice = {l.low, l.mid, l.high};
                return q;
            }
        return {};
    }
    static beat::BeatBuild music(const Song& s) {
        beat::BuildOptions o;
        o.balance = o.master = false;
        return beat::build(s.beat, o);
    }
    Song song() const {
        Song s;
        CHECK(currentSong(p, s));
        return s;
    }
    float valueOf(const std::string& text) {
        const auto it = says.find(text);
        return it != says.end() ? it->second : says[text] = 0.02f * float(says.size() + 1);
    }
    // Un trozo de voz suelto: de qué segundo a cuál de la canción, y qué vale.
    struct Shout {
        double from = 0, to = 0;
        float value = 0;
    };
    // Una grabación entera, con lo que valga cada verso (0: ese no) y lo que se diga entre medias. Devuelve su clip.
    std::string recordAs(const std::string& name, const std::function<float(const SungLine&)>& value, const std::vector<Shout>& shouts = {}, const std::string& on = {}) {
        const Song s = song();
        auto b = std::make_shared<AudioBuffer>();
        b->allocate(1, int64_t((s.seconds() + 2) * p.sampleRate), p.sampleRate);
        const auto put = [&](double from, double to, float v) {
            for (int64_t i = int64_t(from * p.sampleRate); i < std::min(b->frames, int64_t(to * p.sampleRate)); ++i) b->channels[0][size_t(i)] = v;
        };
        for (const SungLine& l : s.parts[0].lines)
            if (!l.empty()) put(s.secondsOf(l.start()), s.secondsOf(l.end()), value(l));
        for (const Shout& x : shouts) put(x.from, x.to, x.value);
        const auto m = mediaFrom(b, name + ".wav");
        pool.add(m);
        const std::string track = on.empty() ? edit::addTrack(p, name, TrackRole::LeadVocal).id : on;
        return edit::addClip(p, track, *m, p.song.start);
    }
    // Cuánto suena de cada valor en esa pista, en segundos. 'muted': contando también lo callado.
    std::map<float, double> heard(const std::string& track, bool muted = false) const {
        std::map<float, double> out;
        const Track* const t = p.findTrack(track);
        for (const Clip& c : t ? t->clips : std::vector<Clip>()) {
            if (c.midi || (c.muted && !muted)) continue;
            const auto m = pool.get(edit::stretchSource(c));
            for (int64_t i = 0; i < c.length; i += 480)
                if (const edit::SourceRange r = edit::sourceRange(c, c.start + i, c.start + i + 1); r.start < m->buffer->frames)
                    if (const float v = m->buffer->channels[0][size_t(r.start)]; v != 0) out[v] += 0.01;
        }
        return out;
    }
    // Graba de un tirón los versos que diga 'which' (vacío: todos), 'late' segundos más tarde que la guía.
    void record(const std::function<bool(const SungLine&)>& which = nullptr, double late = 0) {
        const Song s = song();
        auto b = std::make_shared<AudioBuffer>();
        b->allocate(1, int64_t((s.seconds() + 2) * p.sampleRate), p.sampleRate);
        for (const SungLine& l : s.parts[0].lines) {
            if (l.empty() || (which && !which(l))) continue;
            const float v = valueOf(l.line.text);
            for (int64_t i = int64_t((s.secondsOf(l.start()) + late) * p.sampleRate); i < std::min(b->frames, int64_t((s.secondsOf(l.end()) + late) * p.sampleRate)); ++i) b->channels[0][size_t(i)] = v;
        }
        const auto m = mediaFrom(b, "Mi voz.wav");
        pool.add(m);
        voice = edit::addTrack(p, "Mi voz", TrackRole::LeadVocal).id;
        edit::addClip(p, voice, *m, p.song.start);
    }
    // Lo que vale la voz en ese momento (0: calla). Vale también si el clip está estirado, que su audio aún no se ha calculado.
    float at(const std::string& track, double seconds) const {
        const int64_t pos = int64_t(seconds * p.sampleRate);
        float v = 0;
        for (const Clip& c : p.findTrack(track)->clips) {
            if (c.muted || c.midi || pos < c.start || pos >= c.end()) continue;
            const auto m = pool.get(edit::stretchSource(c));
            const edit::SourceRange r = edit::sourceRange(c, pos, pos + 1);
            if (m && r.start >= 0 && r.start < m->buffer->frames) v = std::max(v, m->buffer->channels[0][size_t(r.start)]);
        }
        return v;
    }
    // Los versos que no tienen debajo su voz, entera, o que tienen la de otro. 'where': cuánto se ha movido su parte, en segundos (vacío: ya no está).
    int wrong(const std::function<std::vector<double>(const SungLine&)>& where = nullptr, const std::set<std::string>& without = {}) const {
        const Song s = song();
        const double origin = double(songStart(p, s)) / p.sampleRate;
        int bad = 0;
        for (const SungLine& l : s.parts[0].lines) {
            if (l.empty()) continue;
            const auto it = says.find(l.line.text);
            const float want = it == says.end() || without.count(l.id) ? 0 : it->second;
            for (const double by : where ? where(l) : std::vector<double>{0}) {
                const double a = origin + by + s.secondsOf(l.start()), b = origin + by + s.secondsOf(l.end());
                bool ok = true;
                for (const double t : {a + 0.015, a + 0.1, (a + b) / 2, b - 0.015}) ok = ok && std::fabs(at(voice, t) - want) < 0.004f;
                bad += !ok;
            }
        }
        return bad;
    }
    // Lo que hace la ventana: vuelve a componer y lo pone con su música.
    PutResult change(const std::function<void(SongRequest&)>& f, PutOptions o = {}) {
        const Song was = song();
        SongRequest q = was.request;
        f(q);
        Song next = recompose(q, was);
        CHECK(next.ok);
        PutResult r;
        std::string error;
        const beat::BeatBuild b = music(next);
        CHECK(putSong(p, next, &b, pool, o, r, error));
        return r;
    }
    int64_t sectionAt(const Song& s, size_t k) const { return p.song.start + int64_t(std::llround((k < s.sections.size() ? s.sections[k].firstBar : s.bars()) * p.samplesPerBar())); }
};

// La letra sin las líneas de una parte, contando desde su marca.
std::string without(const std::string& lyrics, const std::string& mark) {
    std::vector<std::string> rows = rowsOf(lyrics);
    const auto a = std::find(rows.begin(), rows.end(), mark);
    CHECK(a != rows.end());
    const auto b = std::find_if(a + 1, rows.end(), [](const std::string& x) { return !x.empty() && x[0] == '['; });
    rows.erase(a, b);
    std::string out;
    for (const std::string& r : rows) out += r + "\n";
    return out;
}

}  // namespace

TEST(cancion_con_otro_tempo_tu_voz_va_con_ella) {
    for (const char* style : {"balada", "reggaeton", "trap"}) {
        Booth b(style);
        b.record();
        CHECK(b.wrong() == 0);
        const Song was = b.song();
        // Solo el tempo: ni una nota se mueve de su compás, y la voz se estira.
        for (const double k : {0.9, 1.1}) {
            Booth t = b;
            int stuck = -1;
            CHECK(retime(t.p, t.pool, std::round(was.bpm * k), &stuck) && stuck == 0);
            const Song now = t.song();
            CHECK_NEAR(std::round(was.bpm * k), t.p.bpm, 1e-9);
            CHECK(now.bpm == t.p.bpm && now.sections == was.sections && now.parts[0].lines.size() == was.parts[0].lines.size());
            for (size_t i = 0; i < now.parts[0].lines.size(); ++i) CHECK(now.parts[0].lines[i].notes == was.parts[0].lines[i].notes);
            CHECK(t.wrong() == 0);
            CHECK_NEAR(double(b.p.contentEnd()) * was.bpm / now.bpm, double(t.p.contentEnd()), double(t.p.sampleRate) * 0.6);
            CHECK(!reshaped(t.p));
            beat::BeatRequest q;
            CHECK(beat::currentRequest(t.p, q) && q == now.beat);   // y lo siguiente que se pida parte de aquí
        }
        // Y si además cambia otra cosa, igual.
        const PutResult r = b.change([&](SongRequest& q) { q.beat = musicOf(was), q.beat.bpm = std::round(was.bpm * 0.88), q.beat.want.push_back(beat::Sound::Strings); });
        CHECK(b.p.bpm < was.bpm * 0.9 && b.wrong() == 0);
        CHECK(r.own.stretched && r.own.redo.empty() && r.own.aside.empty() && r.own.text().find("tempo nuevo") != std::string::npos);
    }
}

TEST(cancion_sin_una_estrofa_cada_frase_sigue_en_su_verso) {
    int apart = 0;
    for (const char* style : {"trap", "reggaeton", "pop"}) {
        for (const char* mark : {"[Verso 1]", "[Verso 2]"}) {
            Booth b(style);
            b.record();
            const Song was = b.song();
            const std::string text = was.request.lyrics;
            if (text.find(mark) == std::string::npos) continue;
            const PutResult r = b.change([&](SongRequest& q) { q.lyrics = without(q.lyrics, mark); });
            const Song now = b.song();
            CHECK(now.parts[0].lines.size() < was.parts[0].lines.size() && now.bars() < was.bars());
            CHECK(b.wrong(nullptr, {}) == 0);
            CHECK(b.p.findTrack(b.voice)->clips.back().end() <= int64_t((now.seconds() + 3) * b.p.sampleRate));   // no sigue sonando detrás
            // Lo de la estrofa que ya no está queda aparte: callado, entero y a la vista.
            const Track* const aside = b.p.findTrack(b.p.song.asideId);
            CHECK(aside && aside->mute && !aside->clips.empty() && !r.own.aside.empty());
            if (!aside) continue;
            std::set<float> kept;
            for (const Clip& c : aside->clips)
                for (int64_t i = 0; i < c.length; i += 480) kept.insert(b.pool.get(c.mediaId)->buffer->channels[0][size_t(c.offset + i)]);
            for (const SungLine& l : was.parts[0].lines)
                if (was.sections[size_t(l.section)].name == std::string(mark).substr(1, std::string(mark).size() - 2)) {
                    CHECK(kept.count(b.says[l.line.text]));
                    ++apart;
                }
            CHECK(r.own.text().find("«Versos quitados»") != std::string::npos);
            // Se guarda y vuelve igual.
            const auto dir = tempDir("voz_aparte");
            std::string error;
            Project back;
            std::vector<MediaRef> media;
            CHECK(saveProjectFile(dir / "a.surge", b.p, b.pool, error) && loadProjectFile(dir / "a.surge", back, media, error) && back.song == b.p.song);
            // Quitar o repetir partes después no se lleva por delante lo que se guardó.
            const std::vector<Clip> safe = aside->clips;
            CHECK(edit::deleteTime(b.p, 0, b.p.contentEnd() / 2) && !edit::duplicateTime(b.p, 0, 96000, 96000).empty());
            const std::vector<Clip>& after = b.p.findTrack(b.p.song.asideId)->clips;
            CHECK(after.size() == safe.size() && std::equal(after.begin(), after.end(), safe.begin(), [](const Clip& x, const Clip& y) { return x.start == y.start && x.length == y.length && x.offset == y.offset; }));
        }
    }
    CHECK(apart > 12);
}

TEST(cancion_con_una_estrofa_mas_tu_voz_se_va_con_sus_versos) {
    for (const char* style : {"reggaeton", "balada"}) {
        Booth b(style);
        b.record();
        const Song was = b.song();
        const PutResult r = b.change([](SongRequest& q) { q.lyrics = "[Verso]\nHoy empiezo otra vez de cero\nHoy no miro para atrás\nHoy me quito este sombrero\nHoy no vuelvo a preguntar\n\n" + q.lyrics; });
        CHECK(b.song().bars() > was.bars() && b.wrong() == 0);
        CHECK(r.own.moved && r.own.aside.empty() && r.own.redo.empty() && b.p.song.asideId.empty());
    }
}

// Quitar, repetir o mover partes en la línea de tiempo: la frase se va entera con su parte, también la que entra antes de su compás.
TEST(cancion_mover_partes_no_corta_tu_voz) {
    const Hooks hooks;
    int early = 0;
    for (const char* style : {"pop", "reggaeton", "balada"}) {
        Booth b(style);
        b.record();
        const Song cur = b.song();
        const double rate = b.p.sampleRate;
        for (const SungLine& l : cur.parts[0].lines) early += !l.empty() && l.start() < cur.sections[size_t(l.section)].firstBar * cur.barTicks();
        const std::string voice = b.voice;
        const auto check = [&](const Project& p, const std::function<std::vector<double>(int section)>& where) {
            int bad = 0;
            Booth t = b;
            t.p = p;
            const double origin = double(b.p.song.start) / rate;
            // Al juntarse dos partes, el final de una frase puede caer encima de la siguiente, también en la guía: entonces cede el final.
            std::vector<double> starts;
            for (const SungLine& l : cur.parts[0].lines)
                for (const double by : l.empty() ? std::vector<double>() : where(l.section)) starts.push_back(origin + by + cur.secondsOf(l.start()));
            for (const SungLine& l : cur.parts[0].lines) {
                if (l.empty()) continue;
                for (const double by : where(l.section)) {
                    const double a = origin + by + cur.secondsOf(l.start());
                    double z = origin + by + cur.secondsOf(l.end());
                    for (const double s : starts)
                        if (s > a) z = std::min(z, s - 0.05);
                    for (const double x : {a + 0.015, a + 0.12, (a + z) / 2, z - 0.015})
                        if (std::fabs(t.at(voice, x) - b.says[l.line.text]) > 0.004f) {
                            ++bad;
                            break;
                        }
                }
            }
            // Y donde se juntan dos trozos no se apaga la primera sílaba: se cruzan en un instante, y no de punta a punta.
            const auto& clips = p.findTrack(voice)->clips;
            for (size_t i = 0; i + 1 < clips.size(); ++i) bad += clips[i].end() - clips[i + 1].start > int64_t(0.02 * rate);
            return bad;
        };
        CHECK(check(b.p, [](int) { return std::vector<double>{0}; }) == 0);
        for (size_t k = 1; k + 1 < cur.sections.size(); ++k) {
            const int64_t x = b.sectionAt(cur, k), y = b.sectionAt(cur, k + 1);
            const double len = double(y - x) / rate;
            Project cut = b.p, twice = b.p, first = b.p;
            CHECK(edit::deleteTime(cut, x, y));
            CHECK(check(cut, [&](int s) { return s == int(k) ? std::vector<double>{} : std::vector<double>{s > int(k) ? -len : 0}; }) == 0);
            CHECK(!edit::duplicateTime(twice, x, y, y).empty());
            CHECK(check(twice, [&](int s) { return s == int(k) ? std::vector<double>{0, len} : std::vector<double>{s > int(k) ? len : 0}; }) == 0);
            if (k < 2) continue;
            CHECK(edit::moveTime(first, x, y, b.sectionAt(cur, 1)));
            CHECK(check(first, [&](int s) { return std::vector<double>{s == int(k) ? double(b.sectionAt(cur, 1) - x) / rate : s >= 1 && s < int(k) ? len : 0}; }) == 0);
        }
    }
    CHECK(early > 4);
}

// Nadie canta clavado a la guía: si va tarde, se corta donde calla y no donde debería callar.
TEST(cancion_si_cantas_tarde_se_corta_donde_callas) {
    Booth b("pop");
    b.record(nullptr, 0.24);
    const Song cur = b.song();
    const double rate = b.p.sampleRate;
    int plain = 0, heard = 0;
    for (const bool hear : {false, true}) {
        for (size_t k = 1; k + 1 < cur.sections.size(); ++k) {
            Booth t = b;
            const int64_t x = b.sectionAt(cur, k), y = b.sectionAt(cur, k + 1);
            const Hooks hooks(hear ? &b.pool : nullptr);
            CHECK(edit::deleteTime(t.p, x, y));
            for (const SungLine& l : cur.parts[0].lines) {
                if (l.empty() || l.section == int(k)) continue;
                const double by = 0.24 + (l.section > int(k) ? -double(y - x) / rate : 0) + double(b.p.song.start) / rate;
                double z = by + cur.secondsOf(l.end());
                for (const SungLine& o : cur.parts[0].lines)   // la que se le echa encima al juntarse las partes va entera
                    if (const double s = 0.24 + (o.section > int(k) ? -double(y - x) / rate : 0) + double(b.p.song.start) / rate + cur.secondsOf(o.start()); !o.empty() && o.section != int(k) && s > by + cur.secondsOf(l.start())) z = std::min(z, s - 0.05);
                for (const double q : {by + cur.secondsOf(l.start()) + 0.015, z - 0.015}) (hear ? heard : plain) += std::fabs(t.at(b.voice, q) - b.says[l.line.text]) > 0.004f;
            }
        }
    }
    std::printf("  sílabas cortadas: %d sin oírla, %d oyéndola\n", plain, heard);
    CHECK(heard == 0);
}

TEST(cancion_vuelve_a_la_forma_de_la_letra_con_tu_voz) {
    const Hooks hooks;
    int extra = 0;
    for (const char* style : {"pop", "reggaeton", "trap"}) {
        Booth b(style);
        const Song cur = b.song();
        size_t chorus = 0, verse = 0;
        for (size_t k = 1; k < cur.sections.size(); ++k) {
            if (cur.sections[k].kind == beat::SectionKind::Chorus && !chorus) chorus = k;
            if (cur.sections[k].kind == beat::SectionKind::Verse && !verse) verse = k;
        }
        for (const bool after : {false, true}) {   // grabada antes de tocar las partes, o cuando ya no estaban en su sitio
            Booth t = b;
            if (!after) t.record();
            // Se repite un estribillo, se quita la entrada y se lleva la primera estrofa al final.
            CHECK(!edit::duplicateTime(t.p, t.sectionAt(cur, chorus), t.sectionAt(cur, chorus + 1), t.sectionAt(cur, chorus + 1)).empty());
            const int64_t v0 = t.sectionAt(cur, verse), v1 = t.sectionAt(cur, verse + 1);
            CHECK(edit::moveTime(t.p, v0, v1, t.p.contentEnd() / 2 > v1 ? t.sectionAt(cur, chorus + 1) : v0 - 1));
            if (cur.sections[0].lyric < 0) CHECK(edit::deleteTime(t.p, 0, t.sectionAt(cur, 1) - int64_t(t.p.samplesPerBar())));
            CHECK(reshaped(t.p));
            if (after) {   // canta lo que oye, donde está
                auto a = std::make_shared<AudioBuffer>();
                a->allocate(1, t.p.contentEnd(), t.p.sampleRate);
                for (const SungSpan& f : phrasesNow(t.p, t.song())) {
                    const float v = t.valueOf(cur.find(f.lines[0])->line.text);
                    for (int64_t i = std::max<int64_t>(0, f.from); i < std::min(a->frames, f.to); ++i) a->channels[0][size_t(i)] = v;
                }
                const auto m = mediaFrom(a, "Mi voz.wav");
                t.pool.add(m);
                t.voice = edit::addTrack(t.p, "Mi voz", TrackRole::LeadVocal).id;
                edit::addClip(t.p, t.voice, *m, 0);
            }
            PutOptions o;
            o.back = true;
            const PutResult r = t.change([](SongRequest&) {}, o);
            CHECK(!reshaped(t.p) && t.song().sections == cur.sections);
            CHECK(t.wrong() == 0);
            // Lo repetido, si es una copia, no hay por qué guardarlo; si se cantó otra vez, sí.
            CHECK(r.own.moved && r.own.redo.empty() && r.own.aside.empty() == !after);
            ++extra;
        }
    }
    CHECK(extra == 6);
}

TEST(cancion_dice_que_versos_hay_que_volver_a_grabar) {
    Booth b("reggaeton");
    b.record();
    const Song was = b.song();
    const SungLine l = *was.find("v1-2");
    {   // otras palabras: solo ese
        Booth t = b;
        const PutResult r = t.change([&](SongRequest& q) { q.lyrics = withLyricLine(q.lyrics, l.line.source, "Con esa mirada paraste el salón"); });
        CHECK(r.own.redo == std::vector<std::string>{"v1-2"} && r.own.words.size() == 1 && r.own.tune.empty());
        CHECK(r.own.text().find("volver a grabarlo") != std::string::npos);
        CHECK(t.wrong(nullptr, {}) == 1);   // en su sitio sigue lo de antes; los demás, bien
    }
    {   // otra melodía para un estribillo: se nombra una vez, aunque se cante tres
        Booth t = b;
        Song s = t.song();
        CHECK(rewriteLine(s, "c1-1", 77, true));
        PutResult r;
        std::string error;
        CHECK(putSong(t.p, s, nullptr, t.pool, {}, r, error));
        CHECK(r.own.redo.size() > 1 && r.own.tune.size() == 1 && r.own.words.empty() && t.p.findTrack(t.voice)->clips.size() == 1);
        // Si se va a grabar otra vez, lo de antes calla, y solo eso.
        Booth q = b;
        Song x = q.song();
        CHECK(rewriteLine(x, "c1-1", 77, true));
        PutOptions o;
        o.silence = true;
        CHECK(putSong(q.p, x, nullptr, q.pool, o, r, error) && r.own.silenced);
        CHECK(q.wrong(nullptr, std::set<std::string>(r.own.redo.begin(), r.own.redo.end())) == 0);
        CHECK(!q.p.findTrack(q.p.song.melodyId)->mute);
    }
    // Lo que se pregunta antes de tocar nada.
    std::set<std::string> all;
    for (const SungLine& x : was.parts[0].lines)
        if (!x.empty()) all.insert(x.id);
    CHECK(ownVoice(b.p, was, &b.pool).lines == all);
    const auto ask = [&](const std::function<void(SongRequest&)>& f) {
        SongRequest q = was.request;
        f(q);
        return against(was, recompose(q, was), all);
    };
    const Against up = ask([](SongRequest& q) { q.transpose += 2; }), other = ask([](SongRequest& q) { q.seeds = SongSeeds::from(99); }), none = ask([](SongRequest& q) { q.beat.want.push_back(beat::Sound::Piano); });
    CHECK(up.semitones == 2 && up.tune == 0 && up.lost == 0);
    CHECK(other.tune * 2 > other.recorded);
    CHECK(none.semitones == 0 && none.tune == 0 && none.words == 0 && none.lost == 0 && none.recorded == int(all.size()));
    {   // en otro tono y sin subirla con ella, lo grabado desafina: calla entero, y vuelve la guía para grabarlo otra vez
        Booth t = b;
        PutOptions o;
        o.silence = true;
        t.p.findTrack(t.p.song.melodyId)->mute = true;
        const PutResult r = t.change([](SongRequest& q) { q.transpose += 2; }, o);
        CHECK(r.own.silenced && r.own.redo.size() == all.size() && t.wrong(nullptr, all) == 0 && !t.p.findTrack(t.p.song.melodyId)->mute);
    }
    // Subir también la voz: el mismo audio, dos semitonos más arriba.
    PutOptions o;
    o.semitones = 2;
    b.change([](SongRequest& q) { q.transpose += 2; }, o);
    CHECK(b.wrong() == 0 && edit::stretchSettings(b.p.findTrack(b.voice)->clips[0]).semitones == 2);
}

TEST(cancion_un_ambiente_no_cambia_lo_que_ya_has_cantado) {
    int moods = 0;
    for (const char* style : {"reggaeton", "pop", "balada"}) {
        Booth b(style);
        b.record();
        const Song was = b.song();
        for (const char* phrase : {"más triste", "hazla más alegre", "más oscura", "con más energía", "con piano", "sin batería"}) {
            const beat::BeatRequest now = musicOf(was);
            beat::ParsedRequest q = beat::parseRequest(phrase, &now, 5);
            CHECK(q.kind == beat::RequestKind::Change);
            moods += holdMusic(was, q, q.request);
            const Song next = recompose(withMusic(was, q.request), was);
            const Against x = against(was, next, ownVoice(b.p, was, &b.pool).lines);
            CHECK(next.ok && next.bpm == was.bpm && next.chords == was.chords);
            CHECK(x.tune == 0 && x.semitones == 0 && x.lost == 0);
            double bpm = 0;
            CHECK(!onlyTempo(was, withMusic(was, q.request), bpm));
        }
        for (const char* phrase : {"más lenta", "un poco más rápida", "a 100"}) {   // y el tempo, sí, que se ha pedido
            const beat::BeatRequest now = musicOf(was);
            const beat::ParsedRequest q = beat::parseRequest(phrase, &now, 5);
            double bpm = 0;
            CHECK(onlyTempo(was, withMusic(was, q.request), bpm) && bpm != was.bpm);
        }
    }
    CHECK(moods >= 6);
}

TEST(cancion_la_guia_encima_de_tu_voz_se_dice) {
    Booth b("pop");
    const Song s = b.song();
    CHECK(guideOver(b.p).empty());                       // sin voz, la guía es la que canta
    {   // una pista de voz vacía, o con un audio en silencio, no es una voz
        Booth t = b;
        const auto m = mediaFrom(constant(1, t.p.contentEnd(), t.p.sampleRate, 0), "nada.wav");
        t.pool.add(m);
        edit::addClip(t.p, edit::addTrack(t.p, "Mi voz", TrackRole::LeadVocal).id, *m, 0);
        CHECK(guideOver(t.p, &t.pool).empty() && ownVoice(t.p, s, &t.pool).lines.empty());
    }
    b.record([](const SungLine& l) { return l.id[0] == 'c'; });   // solo el estribillo, en un audio que dura toda la canción
    const OwnVoice v = ownVoice(b.p, s, &b.pool);
    CHECK(!v.lines.empty() && v.tracks == std::vector<std::string>{b.voice});
    for (const std::string& id : v.lines) CHECK(id[0] == 'c');
    CHECK(guideOver(b.p, &b.pool).size() == v.lines.size());
    // La escucha la nombra, dice dónde y la calla con un botón; y si está callada, no.
    ear::Song heard;
    heard.sung = true;
    heard.level.silent = false, heard.level.integratedLufs = -14, heard.level.samplePeakDb = heard.level.truePeakDb = -1;
    const size_t tenths = size_t(double(b.p.contentEnd()) / b.p.sampleRate * 10);
    heard.mix.power.assign(tenths, 0.01f), heard.mix.mono = heard.mix.power;
    heard.voice.power.assign(tenths, 0.0f);
    for (const auto& [from, to] : guideOver(b.p, &b.pool))
        for (size_t i = size_t(from * 10); i < size_t(to * 10); ++i) heard.voice.power[i] = 0.01f;
    const auto finding = [&] {
        const ear::Opinion o = ear::judge(b.p, heard, {}, {});
        for (const ear::Finding& f : o.findings)
            if (f.code == "guide") return f;
        return ear::Finding();
    };
    const ear::Finding f = finding();
    CHECK(f.level == ear::Level::Warn && f.where.size() > 0 && f.steps.size() == 2 && f.steps[0].arg == b.p.song.melodyId && f.steps[1].command == "track.mute" && f.steps[1].arg == "on" && f.fix == "Callar la melodía de guía");
    b.p.findTrack(b.p.song.melodyId)->mute = true;
    CHECK(finding().code.empty() && guideOver(b.p, &b.pool).empty());
    // Un cambio en la canción no la vuelve a encender.
    b.change([](SongRequest& q) { q.beat.want.push_back(beat::Sound::Piano); });
    CHECK(b.p.findTrack(b.p.song.melodyId)->mute);
}

// Con «La canto yo», los coros tienen su melodía en una pista callada: para oírlos y grabarlos.
TEST(cancion_los_coros_para_quien_la_canta) {
    for (const char* style : {"reggaeton", "pop"}) {
        SongRequest q = Booth::request(style);
        q.doubles = q.harmonies = q.adlibs = 2;
        Song s = song::compose(q);
        Project p;
        MediaPool pool;
        PutOptions o;
        PutResult r;
        std::string error;
        o.fresh = o.choirs = true;
        CHECK(putSong(p, s, nullptr, pool, o, r, error));
        const auto heard = [&](const Project& x) {   // cuándo y qué, de esa pista
            std::multiset<std::pair<int64_t, int>> v;
            for (const Clip& c : x.findTrack(x.song.choirId)->clips)
                for (const MidiNote& n : c.notes) {
                    v.insert({(c.start + n.start) / 480, n.pitch});
                    CHECK(!n.text.empty() && n.start >= 0 && n.start < c.length);
                }
            return v;
        };
        const auto written = [&](const Song& x, const Project& in) {
            std::multiset<std::pair<int64_t, int>> v;
            for (const VoicePart& part : x.parts)
                if (&part != &x.parts[0] && part.role != VoiceRole::Double)
                    for (const SungLine& l : part.lines)
                        for (const auto& y : l.notes)
                            for (const SungNote& n : y) v.insert({(in.song.start + int64_t(x.secondsOf(n.start) * in.sampleRate)) / 480, n.pitch});
            return v;
        };
        const Track* const c = p.findTrack(p.song.choirId);
        CHECK(c && c->mute && c->isInstrument() && c->id != p.song.melodyId && c->clips.size() > 1);
        if (!c) continue;
        CHECK(heard(p).size() == written(s, p).size() && heard(p).size() > 20);
        int off = 0;
        for (auto a = heard(p), b = written(s, p); const auto& x : a) off += !b.count(x) && !b.count({x.first - 1, x.second}) && !b.count({x.first + 1, x.second});   // el redondeo a muestras
        CHECK(off == 0);
        const Song back = [&] { Song x; CHECK(currentSong(p, x)); return x; }();
        CHECK(back == s);   // no se lee como si fueran cambios de la melodía
        // Va al día con la canción, con el tempo y con lo que se pida de los coros.
        const std::string id = p.song.choirId;
        CHECK(retime(p, pool, 100) && p.findTrack(id)->mute);
        Song slow;
        CHECK(currentSong(p, slow));
        SongRequest none = slow.request;
        none.doubles = none.harmonies = none.adlibs = 0;
        Song bare = recompose(none, slow);
        std::erase_if(bare.parts, [](const VoicePart& v) { return v.id == "coros"; });
        o = {};
        CHECK(putSong(p, bare, nullptr, pool, o, r, error) && !p.findTrack(id) && p.song.choirId.empty());
        // Si la canta el programa, ni se ponen.
        Project other;
        o.fresh = true;
        CHECK(putSong(other, s, nullptr, pool, o, r, error) && other.song.choirId.empty() && other.tracks.size() == 1);
    }
}

// Todas las notas de una pista, en su sitio.
static std::vector<std::pair<int64_t, int>> notesOf(const Project& p, const std::string& id) {
    std::vector<std::pair<int64_t, int>> v;
    for (const Clip& c : p.findTrack(id)->clips)
        for (const MidiNote& n : c.notes) v.push_back({c.start - c.offset + n.start, n.pitch});
    return v;
}
static size_t sectionOf(const Song& s, beat::SectionKind k, int nth = 0) {
    for (size_t i = 0; i < s.sections.size(); ++i)
        if (s.sections[i].kind == k && nth-- == 0) return i;
    return s.sections.size();
}

// Pedir otro tono mueve las notas que hay, con lo retocado a mano: ni se compone nada ni hay que volver a grabar.
TEST(cancion_otro_tono_mueve_lo_que_hay) {
    int touched = 0;
    for (const char* style : {"pop", "reggaeton", "balada"}) {
        Booth b(style);
        b.record();
        // Retocada a mano: el bajo del primer estribillo, y un compás de acordes que se borra.
        const Song cur = b.song();
        const int64_t c0 = b.sectionAt(cur, sectionOf(cur, beat::SectionKind::Chorus)), v0 = b.sectionAt(cur, sectionOf(cur, beat::SectionKind::Verse));
        for (const auto& [part, id] : b.p.beat.tracks) {
            Track* const t = b.p.findTrack(id);
            for (Clip& c : t->clips) {
                if (part == beat::partKey(beat::Part::Bass) && c.start == c0)
                    for (MidiNote& n : c.notes) n.pitch += 3, n.start += 700, ++touched;
                if ((part == beat::partKey(beat::Part::Chords) || part == beat::partKey(beat::Part::Pad)) && c.start == v0) touched += int(std::erase_if(c.notes, [&](const MidiNote& n) { return n.start < b.p.samplesPerBar(); }));
            }
        }
        edit::addEffect(b.p.findTrack(b.voice)->inserts, FxType::Tune);   // con autotune en el tono de la canción
        const auto tuned = [](Booth& t) -> float& { return t.p.findTrack(t.voice)->inserts[0].params[fxp::TuneKey]; };
        tuned(b) = float(cur.key);
        const Project was = b.p;
        for (const char* phrase : {"súbela un tono", "bájala un tono"}) {
            Booth t = b;
            const int by = phrase[0] == 's' ? 2 : -2;
            const beat::BeatRequest now = musicOf(cur);
            const beat::ParsedRequest q = beat::parseRequest(phrase, &now, 5);
            SongRequest r = withMusic(cur, q.request);
            const KeyMove k = otherKey(cur, r, q.semitones);
            CHECK(k.by == by && !k.turn && sameRequest(inKey(cur, k), r));
            std::vector<std::string> redo{"?"};
            CHECK(rekey(t.p, t.pool, k, {by, false}, &redo) && redo.empty());
            for (const Track& x : was.tracks) {
                if (!x.isInstrument()) continue;
                const bool drums = isDrumMap(x.instrument.type) || x.role == TrackRole::Drums || x.instrument.type == InstrumentType::Fx, bass = x.role == TrackRole::Bass;
                auto a = notesOf(was, x.id), z = notesOf(t.p, x.id);
                const int up = drums ? 0 : a.empty() ? by : z[0].second - a[0].second;
                CHECK(drums || a.empty() || up == by || (bass && up == by + 12));
                for (auto& n : a) n.second += up;
                CHECK(a == z);
            }
            const Song after = t.song(), want = inKey(cur, k);
            CHECK(after.key == ((cur.key + by) % 12 + 12) % 12 && after.parts == want.parts && after.sections == cur.sections && after.request.transpose == by);
            CHECK(t.wrong() == 0 && edit::stretchSettings(t.p.findTrack(t.voice)->clips[0]).semitones == by && !reshaped(t.p) && int(tuned(t)) == after.key);
            beat::BeatRequest m;
            CHECK(beat::currentRequest(t.p, m) && m == after.beat);   // y lo siguiente que se pida parte de aquí
            // Pedir después otra cosa no lo devuelve a su sitio de antes.
            const PutResult more = t.change([](SongRequest& x) { x.beat.want.push_back(beat::Sound::Strings); });
            CHECK(more.own.redo.empty() && t.song().key == after.key && t.wrong() == 0 && t.song().parts[0].lines == after.parts[0].lines);
        }
        // Y con algo más: primero el tono, y lo demás sobre eso.
        Booth t = b;
        SongRequest r = cur.request;
        r.transpose += 2, r.beat.want.push_back(beat::Sound::Strings);
        PutOptions o;
        o.key = otherKey(cur, r);
        o.semitones = 2;
        Song next = recompose(r, inKey(cur, o.key));
        const beat::BeatBuild music = Booth::music(next);
        PutResult out;
        std::string error;
        CHECK(o.key.by == 2 && putSong(t.p, next, &music, t.pool, o, out, error) && out.own.redo.empty() && t.wrong() == 0);
        CHECK(t.song().parts[0].lines == inKey(cur, o.key).parts[0].lines);
        // De menor a mayor, o al revés: lo que suena y lo que está apuntado es lo mismo.
        t = b;
        const bool major = cur.scale == pitch::Scale::Major;
        const KeyMove turn{0, cur.key, !major, true, true};
        CHECK(rekey(t.p, t.pool, turn) && t.song().parts == inKey(cur, turn).parts && (t.song().scale == pitch::Scale::Major) != major);
        // Y si se va a grabar otra vez, lo de antes calla.
        t = b;
        std::vector<std::string> redo;
        CHECK(rekey(t.p, t.pool, {2, (cur.key + 2) % 12, major, false, true}, {0, true}, &redo) && redo.size() > 4 && t.heard(t.voice).empty() && int(tuned(t)) == (cur.key + 2) % 12);
    }
    CHECK(touched > 20);
}

// Con partes repetidas o movidas, otro tono no las devuelve a la forma de la letra.
TEST(cancion_otro_tono_no_deshace_las_partes_movidas) {
    for (const char* style : {"pop", "reggaeton"}) {
        Booth b(style);
        b.record();
        const Hooks hooks(&b.pool);
        const Song cur = b.song();
        const size_t c = sectionOf(cur, beat::SectionKind::Chorus), v = sectionOf(cur, beat::SectionKind::Verse, 1);
        CHECK(!edit::duplicateTime(b.p, b.sectionAt(cur, c), b.sectionAt(cur, c + 1), b.sectionAt(cur, c + 1)).empty());
        const int64_t len = b.sectionAt(cur, c + 1) - b.sectionAt(cur, c);
        CHECK(edit::moveTime(b.p, b.sectionAt(cur, v) + len, b.sectionAt(cur, v + 1) + len, b.sectionAt(cur, c)));
        CHECK(reshaped(b.p));
        const Project was = b.p;
        const auto before = phrasesNow(b.p, b.song());
        CHECK(rekey(b.p, b.pool, {-2, ((cur.key - 2) % 12 + 12) % 12, cur.scale == pitch::Scale::Major, false, true}, {-2, false}));
        CHECK(reshaped(b.p) && b.p.markers.size() == was.markers.size() && b.p.contentEnd() == was.contentEnd());
        auto a = notesOf(was, was.song.melodyId);
        for (auto& n : a) n.second -= 2;
        CHECK(a == notesOf(b.p, b.p.song.melodyId));
        const auto after = phrasesNow(b.p, b.song());
        CHECK(after.size() == before.size() && std::equal(after.begin(), after.end(), before.begin(), [](const SungSpan& x, const SungSpan& y) { return x.lines == y.lines && std::llabs(x.from - y.from) < 100; }));
        for (const SungSpan& f : after) CHECK_NEAR(b.says[cur.find(f.lines[0])->line.text], b.at(b.voice, double(f.from) / b.p.sampleRate + 0.1), 0.004);
        // Y luego se puede volver a su forma, en el tono nuevo.
        PutOptions o;
        o.back = true;
        const PutResult r = b.change([](SongRequest&) {}, o);
        CHECK(b.wrong() == 0 && r.own.redo.empty() && b.song().key == ((cur.key - 2) % 12 + 12) % 12);
    }
}

// Una estrofa quitada en la línea de tiempo deja su voz guardada, y si vuelve la canción a su forma, vuelve con ella.
TEST(cancion_la_estrofa_que_vuelve_trae_tu_voz) {
    for (const char* style : {"reggaeton", "pop", "trap"}) {
        Booth b(style);
        b.record();
        const Song cur = b.song();
        for (size_t k = 1; k < cur.sections.size(); ++k) {
            if (cur.sections[k].lyric < 0) continue;
            Booth t = b;
            Hooks hooks(&t.pool);
            CHECK(edit::deleteTime(t.p, t.sectionAt(cur, k), t.sectionAt(cur, k + 1)));
            const std::map<float, double> safe = t.heard(t.p.song.asideId);
            for (const SungLine& l : cur.parts[0].lines)
                if (l.section == int(k) && !l.empty()) CHECK(safe.count(b.says[l.line.text]));
            CHECK(hooks.said.find("Versos quitados") != std::string::npos && t.p.findTrack(t.p.song.asideId)->mute);
            // Se guarda, se abre y vuelve.
            const auto dir = tempDir("voz_guardada");
            std::string error;
            Project back;
            std::vector<MediaRef> media;
            CHECK(saveProjectFile(dir / "a.surge", t.p, t.pool, error) && loadProjectFile(dir / "a.surge", back, media, error) && back.song == t.p.song);
            PutOptions o;
            o.back = true;
            const PutResult r = t.change([](SongRequest& q) { q.beat.want.push_back(beat::Sound::Piano); }, o);
            CHECK(t.wrong() == 0 && t.p.song.asideId.empty() && t.song().kept.empty());
            CHECK(r.own.back.size() == 1 && r.own.bare.empty() && r.own.redo.empty() && r.own.text().find("con tu voz") != std::string::npos);
            // Si lo guardado se ha borrado, se dice.
            Booth q = b;
            CHECK(edit::deleteTime(q.p, q.sectionAt(cur, k), q.sectionAt(cur, k + 1)));
            q.p.findTrack(q.p.song.asideId)->clips.clear();
            const PutResult bare = q.change([](SongRequest&) {}, o);
            CHECK(bare.own.back.empty() && bare.own.bare.size() == 1 && bare.own.text().find("sin tu voz") != std::string::npos);
        }
    }
}

// Mover una parte y devolverla a su sitio lo deja todo como estaba, también el final que se montaba con ella.
TEST(cancion_mover_una_parte_y_devolverla_no_corta_nada) {
    int joined = 0;
    for (const char* style : {"reggaeton", "pop", "balada"}) {
        Booth b(style);
        b.record();
        const Song cur = b.song();
        for (size_t k = 2; k + 1 < cur.sections.size(); ++k) {
            Booth t = b;
            Hooks hooks(&t.pool);
            const int64_t x = t.sectionAt(cur, k), y = t.sectionAt(cur, k + 1), to = t.sectionAt(cur, k - 1);
            CHECK(edit::moveTime(t.p, x, y, to));
            const std::string said = hooks.said;
            const Track* const aside = t.p.findTrack(t.p.song.asideId);
            CHECK(said.empty() == !aside);   // lo que no cabe se guarda y se dice
            joined += aside != nullptr;
            if (aside) CHECK(said.find("se monta con") != std::string::npos && !t.song().cuts.empty());
            CHECK(edit::moveTime(t.p, to, to + (y - x), y));
            CHECK(!reshaped(t.p) && t.wrong() == 0);
            CHECK(t.p.song.asideId.empty() && t.song().cuts.empty());
        }
    }
    CHECK(joined > 1);
}

// De un estribillo repetido a mano sobra la copia, y no el que se cantó aparte.
TEST(cancion_al_volver_a_su_forma_sobra_la_copia) {
    const std::string plain = "[Verso 1]\nCierro la persiana y se cuela la mañana\nPongo dos cafés aunque no estés en casa\nMiro la escalera por si oigo tus pasos\nY me sabe a poco lo que queda en el vaso\n\n"
                              "[Estribillo]\nQuédate un ratito más\nQue la noche es de los dos\nSi la luna quiere hablar\nQue nos cuente su canción\n\n"
                              "[Verso 2]\nTengo en el bolsillo tu primera nota\nCon la letra torcida y la tinta rota\nPaso por la plaza donde nos reímos\nY parece que el banco pregunta qué hicimos\n\n"
                              "[Estribillo]\nQuédate un ratito más\nQue la noche es de los dos\nSi la luna quiere hablar\nQue nos cuente su canción\n";
    for (const char* style : {"reggaeton", "pop", "sin preestribillo"}) {
        Booth b(style[0] == 's' ? requestFrom(plain, "reggaetón romántico con piano", 3) : Booth::request(style));
        const Song cur = b.song();
        float v = 0.01f;
        std::map<std::string, float> of;   // cada vuelta, con su voz
        for (const SungLine& l : cur.parts[0].lines) of[l.id] = v += 0.012f;
        b.recordAs("Mi voz", [&](const SungLine& l) { return of[l.id]; });
        const std::string voice = b.p.tracks.back().id;
        Hooks hooks(&b.pool);
        const size_t c = sectionOf(cur, beat::SectionKind::Chorus), verse = sectionOf(cur, beat::SectionKind::Verse, 1);
        const int64_t len = b.sectionAt(cur, c + 1) - b.sectionAt(cur, c);
        CHECK(!edit::duplicateTime(b.p, b.sectionAt(cur, c), b.sectionAt(cur, c + 1), b.sectionAt(cur, c + 1)).empty());
        CHECK(edit::moveTime(b.p, b.sectionAt(cur, verse) + len, b.sectionAt(cur, verse + 1) + len, b.sectionAt(cur, c)));
        PutOptions o;
        o.back = true;
        const PutResult r = b.change([](SongRequest& q) { q.beat.want.push_back(beat::Sound::NylonGuitar); }, o);
        const Song now = b.song();
        int bad = 0;
        for (const SungLine& l : now.parts[0].lines)
            for (const double x : {now.secondsOf(l.start()) + 0.02, (now.secondsOf(l.start()) + now.secondsOf(l.end())) / 2, now.secondsOf(l.end()) - 0.02})
                bad += std::fabs(b.at(voice, x + double(b.p.song.start) / b.p.sampleRate) - of[l.id]) > 0.004f;
        CHECK(bad == 0 && b.p.song.asideId.empty() && r.own.aside.empty());
        // La guía es la de antes: ni un verso se queda con notas de otro.
        CHECK(now.parts[0].lines.size() == cur.parts[0].lines.size());
        for (size_t i = 0; i < now.parts[0].lines.size(); ++i) CHECK(now.parts[0].lines[i].notes == cur.parts[0].lines[i].notes && !now.parts[0].lines[i].edited);
    }
}

// Al mover partes, el principio de una frase puede caer en el hueco de otra: no por eso es suyo.
TEST(cancion_un_verso_no_se_queda_con_notas_de_otro) {
    int close = 0;
    for (const char* style : {"reggaeton", "pop", "balada", "trap"}) {
        Booth b(style);
        const Song cur = b.song();
        for (size_t k = 1; k + 1 < cur.sections.size(); ++k)
            for (const bool twice : {false, true}) {
                Project p = b.p;
                const int64_t x = b.sectionAt(cur, k), y = b.sectionAt(cur, k + 1);
                if (twice) CHECK(!edit::duplicateTime(p, x, y, y).empty());
                else if (k < 2 || !edit::moveTime(p, x, y, b.sectionAt(cur, k - 1))) continue;
                Song now;
                CHECK(currentSong(p, now));
                int other = 0;
                for (size_t i = 0; i < now.parts[0].lines.size(); ++i) other += !(now.parts[0].lines[i].notes == cur.parts[0].lines[i].notes);
                CHECK(other == 0);
                ++close;
            }
    }
    CHECK(close > 20);
}

// Lo que se dice en la intro o al final es de la intro y del final, y no del primer o el último verso.
TEST(cancion_lo_que_dices_en_la_intro_se_queda_en_la_intro) {
    for (const char* style : {"reggaeton", "trap", "pop"}) {
        Booth b(style);
        const Song cur = b.song();
        const size_t last = cur.sections.size() - 1;
        if (cur.sections[0].lyric >= 0 || cur.sections[last].lyric >= 0) continue;
        const auto secondsAt = [&](const Song& s, size_t k) { return s.secondsOf((k < s.sections.size() ? s.sections[k].firstBar : s.bars()) * s.barTicks()); };
        const double in = secondsAt(cur, 1), out = secondsAt(cur, last);
        for (const SungLine& l : cur.parts[0].lines) b.valueOf(l.line.text);
        b.recordAs("Mi voz", [&](const SungLine& l) { return b.valueOf(l.line.text); }, {{in - 2.6, in - 2.2, 0.8f}, {in - 1.8, in - 1.4, 0.85f}, {out + 1.0, out + 1.5, 0.9f}});
        b.voice = b.p.tracks.back().id;
        const std::map<float, double> all = b.heard(b.voice);
        const auto check = [&](const Booth& t) {
            const Song s = t.song();
            const double origin = double(t.p.song.start) / t.p.sampleRate, i = origin + secondsAt(s, 1), o = origin + secondsAt(s, s.sections.size() - 1);
            CHECK_NEAR(0.8, t.at(t.voice, i - 2.4), 0.01);
            CHECK_NEAR(0.85, t.at(t.voice, i - 1.6), 0.01);
            CHECK_NEAR(0.9, t.at(t.voice, o + 1.25), 0.01);
            CHECK(t.wrong() == 0);
            std::map<float, double> now = t.heard(t.voice);
            for (const float v : {0.8f, 0.85f, 0.9f}) CHECK_NEAR(all.at(v), now[v], 0.03);
        };
        const char* const mark = cur.request.lyrics.find("[Verso 1]") != std::string::npos ? "[Verso 1]" : "[Verso]";
        {   // quitando la primera estrofa de la letra
            Booth t = b;
            t.change([&](SongRequest& q) { q.lyrics = without(q.lyrics, mark); });
            check(t);
        }
        {   // quitándola en la línea de tiempo y volviendo luego a la forma de la letra
            Booth t = b;
            const Hooks hooks(&t.pool);
            const size_t v = sectionOf(cur, beat::SectionKind::Verse), c = sectionOf(cur, beat::SectionKind::Chorus);
            CHECK(!edit::duplicateTime(t.p, t.sectionAt(cur, c), t.sectionAt(cur, c + 1), t.sectionAt(cur, c + 1)).empty());
            CHECK(edit::deleteTime(t.p, t.sectionAt(cur, v), t.sectionAt(cur, v + 1)));
            PutOptions o;
            o.back = true;
            t.change([](SongRequest& q) { q.beat.want.push_back(beat::Sound::NylonGuitar); }, o);
            check(t);
        }
        {   // todo seguido: repetir, mover, acelerar, cambiar de tono, quitar una estrofa y volver a la forma de la letra
            Booth t = b;
            const Hooks hooks(&t.pool);
            const size_t v = sectionOf(cur, beat::SectionKind::Verse), v2 = sectionOf(cur, beat::SectionKind::Verse, 1), c = sectionOf(cur, beat::SectionKind::Chorus);
            const int64_t len = t.sectionAt(cur, c + 1) - t.sectionAt(cur, c);
            CHECK(!edit::duplicateTime(t.p, t.sectionAt(cur, c), t.sectionAt(cur, c + 1), t.sectionAt(cur, c + 1)).empty());
            CHECK(edit::moveTime(t.p, t.sectionAt(cur, v2) + len, t.sectionAt(cur, v2 + 1) + len, t.sectionAt(cur, c)));
            const double bpm = std::round(cur.bpm * 1.06), fast = cur.bpm / bpm;
            CHECK(retime(t.p, t.pool, bpm) && rekey(t.p, t.pool, {1, (cur.key + 1) % 12, cur.scale == pitch::Scale::Major, false, true}, {1, false}));
            CHECK(edit::deleteTime(t.p, t.sectionAt(cur, v), t.sectionAt(cur, v + 1)));   // sus compases, al tempo de ahora
            PutOptions o;
            o.back = true;
            t.change([](SongRequest& q) { q.beat.want.push_back(beat::Sound::NylonGuitar); }, o);
            const Song s = t.song();
            const double origin = double(t.p.song.start) / t.p.sampleRate, i = origin + secondsAt(s, 1), z = origin + secondsAt(s, s.sections.size() - 1);
            CHECK_NEAR(0.8, t.at(t.voice, i - 2.4 * fast), 0.01);
            CHECK_NEAR(0.85, t.at(t.voice, i - 1.6 * fast), 0.01);
            CHECK_NEAR(0.9, t.at(t.voice, z + 1.25 * fast), 0.01);
            CHECK(t.wrong() == 0 && s.key == (cur.key + 1) % 12 && t.p.song.asideId.empty());
        }
        {   // y si se quita la propia intro, lo que decía vuelve con ella
            Booth t = b;
            Hooks hooks(&t.pool);
            CHECK(edit::deleteTime(t.p, 0, t.sectionAt(cur, 1) - int64_t(t.p.samplesPerBar() * 0.6)));
            CHECK(hooks.said.find("la Intro") != std::string::npos);
            PutOptions o;
            o.back = true;
            const PutResult r = t.change([](SongRequest&) {}, o);
            check(t);
            CHECK(std::find(r.own.back.begin(), r.own.back.end(), "Intro") != r.own.back.end());
        }
    }
}

// Las tomas calladas de un verso se guardan con él, con su número, y dos voces no quedan una encima de otra.
TEST(cancion_quitar_un_verso_guarda_tambien_las_tomas_calladas) {
    for (const char* style : {"reggaeton", "pop"}) {
        for (const bool line : {false, true}) {   // por la letra y en la línea de tiempo
            Booth b(style);
            const Song cur = b.song();
            const size_t v = sectionOf(cur, beat::SectionKind::Verse, 1);
            // Tres tomas en su pista, con la tercera elegida, y otra voz callada en otra.
            const std::string one = b.recordAs("Mi voz", [](const SungLine&) { return 0.1f; });
            b.voice = b.p.tracks.back().id;
            const std::string two = b.recordAs("Toma 2", [](const SungLine&) { return 0.2f; }, {}, b.voice), three = b.recordAs("Toma 3", [](const SungLine&) { return 0.3f; }, {}, b.voice);
            int n = 0;
            for (const std::string& id : {one, two, three}) {
                Clip* const c = b.p.findClip(id);
                c->takeGroup = "tomas", c->takeNo = ++n, c->muted = n < 3;
            }
            const std::string guest = b.recordAs("Otra voz", [](const SungLine&) { return 0.4f; });
            b.p.findClip(guest)->muted = true;
            const std::string other = b.p.tracks.back().id;
            const std::map<float, double> before = b.heard(b.voice, true), before2 = b.heard(other, true);
            const Hooks hooks(&b.pool);
            if (line) CHECK(edit::deleteTime(b.p, b.sectionAt(cur, v), b.sectionAt(cur, v + 1)));
            else b.change([&](SongRequest& q) { q.lyrics = without(q.lyrics, "[Verso 2]"); });
            const Track* const aside = b.p.findTrack(b.p.song.asideId);
            CHECK(aside);
            if (!aside) continue;
            const std::map<float, double> safe = b.heard(aside->id, true), left = b.heard(b.voice, true), left2 = b.heard(other, true);
            for (const float x : {0.1f, 0.2f, 0.3f}) {
                CHECK(safe.count(x));
                CHECK_NEAR(before.at(x), safe.at(x) + left.at(x), 0.1);
            }
            CHECK_NEAR(before2.at(0.4f), safe.at(0.4f) + left2.at(0.4f), 0.1);
            std::set<int> takes;
            for (const Clip& x : aside->clips) {
                if (!x.takeGroup.empty()) takes.insert(x.takeNo);
                for (const Clip& y : aside->clips)   // encima, solo las tomas del mismo sitio, y una sola que suene
                    if (&x != &y && x.start < y.end() && y.start < x.end()) CHECK(!x.takeGroup.empty() && x.takeGroup == y.takeGroup && (x.muted || y.muted));
            }
            CHECK(takes == std::set<int>({1, 2, 3}));
            // Y vuelven todas.
            PutOptions o;
            o.back = line;
            b.change([&](SongRequest& q) { q.lyrics = cur.request.lyrics; }, o);
            CHECK(b.p.song.asideId.empty());
            for (const auto& [x, s] : before) CHECK_NEAR(s, b.heard(b.voice, true)[x], 0.1);
            CHECK_NEAR(before2.at(0.4f), b.heard(other, true)[0.4f], 0.1);
            CHECK(b.heard(b.voice).size() == 1 && b.heard(other).empty());
        }
    }
}

// Una estrofa que se quitó de la letra, si vuelve con las mismas palabras, vuelve con su melodía y con su voz.
TEST(cancion_una_estrofa_que_vuelve_trae_su_melodia) {
    for (const char* style : {"pop", "reggaeton", "trap"}) {
        for (const char* mark : {"[Verso 1]", "[Verso 2]"}) {
            Booth b(style);
            const Song first = b.song();
            const std::string text = first.request.lyrics;
            if (text.find(mark) == std::string::npos) continue;
            // Con un verso retocado y otro con otra melodía, que tampoco se pierden.
            Song s = first;
            CHECK(rewriteLine(s, "v1-2", 91) && rewriteLine(s, "v2-1", 92));
            PutResult r;
            std::string error;
            CHECK(putSong(b.p, s, nullptr, b.pool, {}, r, error));
            b.record();
            const Song was = b.song();
            b.change([&](SongRequest& q) { q.lyrics = without(q.lyrics, mark); });
            CHECK(!b.song().gone.empty() && !b.p.song.asideId.empty());
            b.change([](SongRequest& q) { q.beat.want.push_back(beat::Sound::Piano); });   // y aunque entre medias se cambie otra cosa
            CHECK(!b.p.song.asideId.empty());
            r = b.change([&](SongRequest& q) { q.lyrics = text; });
            const Song now = b.song();
            CHECK(now.sections == was.sections && now.parts[0].lines.size() == was.parts[0].lines.size());
            int other = 0;
            for (size_t i = 0; i < std::min(now.parts[0].lines.size(), was.parts[0].lines.size()); ++i) other += !(now.parts[0].lines[i].notes == was.parts[0].lines[i].notes);
            CHECK(other == 0 && b.wrong() == 0 && b.p.song.asideId.empty());
            CHECK(r.own.redo.empty() && r.own.back.size() == 1 && now.gone.empty() && now.kept.empty());
        }
    }
}

// La nota más alta que se dice es la misma en todas partes: la que se canta, y no hasta dónde podría llegar.
TEST(cancion_dice_las_notas_que_se_cantan) {
    for (const auto& l : songtest::letras()) {
        const Song s = song::compose(requestFrom(l.text, l.style, 1));
        const auto [low, high] = sungRange(s);
        bool any = false;
        for (const SungLine& x : s.parts[0].lines)
            for (const auto& v : x.notes)
                for (const SungNote& q : v)
                    if (x.delivery != Delivery::Spoken) {
                        any = true;
                        CHECK(q.pitch >= low && q.pitch <= high);
                    }
        CHECK(any == (high > 0));
        if (any) CHECK(reach(s).find("La nota más alta es un " + noteName(high)) != std::string::npos);
    }
}

// Con las partes movidas, a quien canta se le dice solo lo que le sirve.
TEST(cancion_partes_movidas_se_cuentan_segun_quien_canta) {
    Booth b("reggaeton");
    const Song cur = b.song();
    CHECK(handNotes(b.p, true).empty() && handNotes(b.p, false).empty());
    const size_t k = sectionOf(cur, beat::SectionKind::Verse, 1);
    CHECK(edit::moveTime(b.p, b.sectionAt(cur, k), b.sectionAt(cur, k + 1), b.sectionAt(cur, sectionOf(cur, beat::SectionKind::Chorus))));
    const std::vector<std::string> self = handNotes(b.p, true), sung = handNotes(b.p, false);
    CHECK(self.size() == 1 && self[0].find("en el orden de la letra") != std::string::npos);
    CHECK(sung.size() == 1);
    for (const std::string& x : sung) CHECK(x.find("dos notas a la vez") == std::string::npos);
}

TEST(cancion_dice_si_llegas_con_palabras) {
    const std::string text = Booth::request("balada").lyrics;
    CHECK(singers().size() == 4 && singerOf({}) == -1);
    int k = 0;
    for (const char* phrase : {"balada para voz de mujer", "balada con voz de mujer grave", "balada para voz de hombre", "balada con voz grave de hombre"}) {
        const SongRequest q = requestFrom(text, phrase, 1);   // el botón y la frase son lo mismo
        CHECK(singerOf(q.voice) == k++);
        const Song s = song::compose(q);
        const std::string t = reach(s);
        CHECK(t.find("llega con comodidad") != std::string::npos && t.find("La nota más alta es un ") != std::string::npos && t.find("«") != std::string::npos);
    }
    SongRequest q = requestFrom(text, "balada para voz de hombre", 1);
    q.transpose = 7;
    CHECK(reach(song::compose(q)).find("A un hombre") == 0);
    q.transpose = -9;
    CHECK(reach(song::compose(q)).find("demasiado abajo") != std::string::npos);
    q = requestFrom(text, "balada", 1);   // sin decir quién: de los dos
    const std::string both = reach(song::compose(q));
    CHECK(both.find("mujer") != std::string::npos && both.find("hombre") != std::string::npos);
    CHECK(noteName(60) == "Do4" && noteName(49) == "Do#3");
}

TEST(respuestas_a_una_pregunta_con_botones) {
    const std::vector<std::string> key = {"Subir también mi voz", "La grabo otra vez", "Dejarla como está"}, shape = {"Cambiarla así", "Dejarla como está"};
    struct Case {
        const std::vector<std::string>& labels;
        const char* said;
        int want;
    };
    const Case cases[] = {{key, "sí", 0}, {key, "vale, dale", 0}, {key, "súbela", 0}, {key, "sube mi voz", 0}, {key, "la grabo otra vez", 1}, {key, "grabarla", 1}, {key, "la segunda", 1}, {key, "no", 2}, {key, "déjala como está", 2}, {key, "dejarla", 2},
                          {key, "la última", 2}, {key, "sube el bajo", -1}, {key, "ponle eco a la voz", -1}, {shape, "sí, cámbiala", 0}, {shape, "cambiala asi", 0}, {shape, "no, déjala así", 1}, {shape, "mezcla la canción", -1}};
    for (const Case& c : cases) {
        const int got = replies::choice(c.said, c.labels);
        if (got != c.want) std::printf("  «%s» -> %d, y era %d\n", c.said, got, c.want);
        CHECK(got == c.want);
    }
}
