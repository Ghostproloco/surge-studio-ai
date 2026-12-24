// «Que suene más natural»: qué se le pide a la IA para que repase la voz cantada, quién decide verso a verso si lo que devuelve vale (con voces de mentira a las que se les
// hace de todo) y cómo entra en la canción sin perder la de antes. La red tiene sus pruebas en ai/worker/tests/test_music.py.
#include <algorithm>
#include <cmath>
#include <numbers>

#include "engine/timeline/clip_stretch.h"
#include "services/projects/project_io.h"
#include "services/settings/settings.h"
#include "services/song/song_internal.h"
#include "services/song/song_polish.h"
#include "song_letras.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surge::song;
using namespace surgetest;

namespace {

const char* const kAna = "/voces/Ana.surgevoice";
const char* const kBeto = "/voces/Beto.surgevoice";
constexpr int kRate = 24000;   // basta para una voz de mentira, y se tarda la mitad en oírla

bool holds(const std::string& text, const std::string& what) { return text.find(what) != std::string::npos; }

// ---- Una voz de mentira: una nota por sílaba, con sus armónicos y una erre de ruido delante de cada una ----
struct Sings {
    double up = 0;            // semitonos
    double late = 0;          // segundos
    double wave = 0.12;       // vibrato, en semitonos
    double bright = 1.0;      // cuánto caen los armónicos: otra boca
    double loud = 1.0;
    bool silent = false;
};
const std::vector<double> kNotes = {57, 60, 62, 60, 64, 62};   // La2, Do3...: donde canta un hombre
constexpr double kSyllable = 0.3;

void sing(AudioBuffer& b, double at, const Sings& how, uint32_t seed) {
    if (how.silent) return;
    std::vector<float>& x = b.channels[0];
    double phase = 0;
    uint32_t r = seed;
    for (size_t n = 0; n < kNotes.size(); ++n) {
        const int64_t a = int64_t((at + how.late + double(n) * kSyllable) * b.sampleRate), m = int64_t(kSyllable * b.sampleRate);
        for (int64_t i = 0; i < m; ++i) {
            const double t = double(i) / b.sampleRate, midi = kNotes[n] + how.up + how.wave * std::sin(2 * std::numbers::pi * 5.5 * (t + double(n) * kSyllable));
            phase += 440 * std::pow(2.0, (midi - 69) / 12) / b.sampleRate;
            const double in = std::min({1.0, t / 0.03, (kSyllable - t) / 0.04});
            double v = 0;
            for (int h = 1; h <= 24; ++h) v += std::sin(2 * std::numbers::pi * h * phase) / std::pow(h, how.bright) * (1 + 0.8 * std::cos(0.9 * h + 0.5 * double(n)));   // cada sílaba, su vocal
            r = r * 1664525u + 1013904223u;
            const double noise = t < 0.03 ? 0.04 * double(int32_t(r)) / 2147483648.0 : 0;
            if (const int64_t k = a + i; k >= 0 && k < b.frames) x[size_t(k)] += float(how.loud * (0.09 * in * v + noise));
        }
    }
}
constexpr double kEvery = 2.6, kLong = 6 * kSyllable;

PolishPlan planOf(int verses) {
    PolishPlan p;
    for (int i = 0; i < verses; ++i) {
        PolishLine l;
        l.id = "v1-" + std::to_string(i + 1), l.text = "verso número " + std::to_string(i + 1);
        l.media = "cantada", l.from = l.at = 1.0 + kEvery * i, l.to = l.from + kLong;
        l.lo = i ? l.from - (kEvery - kLong) : 0, l.hi = l.to + (kEvery - kLong);
        p.lines.push_back(l);
    }
    p.seconds = 1.0 + kEvery * verses + 0.5;
    return p;
}
std::shared_ptr<AudioBuffer> voiceOf(const PolishPlan& p, const std::vector<Sings>& how, double hum = 0) {
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(1, int64_t(p.seconds * kRate), kRate);
    for (size_t i = 0; i < p.lines.size(); ++i) sing(*b, p.lines[i].at, how[std::min(i, how.size() - 1)], uint32_t(i + 1));
    for (int64_t i = 0; hum > 0 && i < b->frames; ++i) b->channels[0][size_t(i)] += float(hum * std::sin(2 * std::numbers::pi * 98 * double(i) / kRate));
    return b;
}
double rms(const AudioBuffer& b, double from, double to) {
    double s = 0;
    const int64_t a = std::max<int64_t>(0, int64_t(from * b.sampleRate)), e = std::min(b.frames, int64_t(to * b.sampleRate));
    for (int64_t i = a; i < e; ++i) s += double(b.channels[0][size_t(i)]) * b.channels[0][size_t(i)];
    return std::sqrt(s / double(std::max<int64_t>(1, e - a)));
}
bool same(const AudioBuffer& a, const AudioBuffer& b, double from, double to) {
    for (int64_t i = int64_t(from * a.sampleRate); i < int64_t(to * a.sampleRate); ++i)
        if (a.channels[0][size_t(i)] != b.channels[0][size_t(i)]) return false;
    return true;
}

// ---- Una canción en su proyecto, cantada con audios de mentira ----
struct Studio {
    Project p;
    MediaPool pool;

    Studio() {
        const auto& l = songtest::letras().front();
        SongRequest q = requestFrom(l.text, l.style, 1);
        q.voice = {l.low, l.mid, l.high};
        const Song s = song::compose(q);
        CHECK(s.ok);
        beat::BuildOptions o;
        o.balance = o.master = false;
        p = beat::build(s.beat, o).project;
        ApplyResult r;
        std::string error;
        CHECK(song::apply(p, s, {}, r, error));
    }
    Song song() const {
        Song s;
        CHECK(currentSong(p, s));
        return s;
    }
    std::shared_ptr<MediaItem> audio(int64_t frames, float value) {
        const auto b = std::make_shared<AudioBuffer>();
        b->allocate(1, std::max<int64_t>(1, frames), p.sampleRate);
        std::fill(b->channels[0].begin(), b->channels[0].end(), value);
        const auto m = mediaFrom(b, "voz.wav");
        pool.add(m);
        return m;
    }
    // Canta esos versos (vacío: todos) y devuelve los audios, por voz.
    std::map<std::string, std::string> sing(const std::vector<std::string>& lines = {}, const std::string& voice = kAna, float value = 0.5f) {
        voice::VoiceCard c;
        c.path = voice, c.name = "yo", c.rights = {"own", "", "2026-12-22", "", "", true};
        SingOptions o;
        o.outDir = "/salida", o.lines = lines;
        SingJob job;
        Song s = song();
        for (const std::string& id : lines) anotherTake(s, id);
        std::string error;
        CHECK(makeSingJob(s, c, o, job, error));
        std::vector<SungFile> files;
        std::map<std::string, std::string> out;
        for (const SingOutput& x : job.outputs) files.push_back({x.part, audio(int64_t(job.seconds * p.sampleRate), value)}), out[x.part] = files.back().media->id;
        PlaceResult r;
        CHECK(placeVoices(p, s, job, files, {}, r, error));
        return out;
    }
    // Lo que hace la ventana cuando acaba la IA: vale todo menos esos versos.
    std::string polish(const std::set<std::string>& bad = {}, PolishScope scope = PolishScope::New) {
        const Song s = song();
        const PolishPlan plan = polishPlan(p, s, scope);
        CHECK(!plan.empty());
        PolishResult r;
        for (const PolishLine& l : plan.lines) {
            PolishVerdict v;
            v.id = l.id, v.why = bad.count(l.id) ? PolishWhy::Tune : PolishWhy::Good;
            r.verdicts.push_back(v);
        }
        std::map<std::string, std::shared_ptr<MediaItem>> made;
        for (const PolishLine& l : plan.lines)
            if (!made.count(l.media)) made[l.media] = audio(pool.get(l.media)->buffer->frames, 0.9f);
        std::vector<PolishedVoice> voices;
        for (const auto& [from, m] : made) voices.push_back({from, m});
        CHECK(putPolish(p, plan, r, voices) > 0);
        return voices[0].audio->id;
    }
    const Track& lead() const {
        for (const auto& [part, id] : p.song.tracks)
            if (part == "principal") return *p.findTrack(id);
        CHECK(false);
        return p.tracks[0];
    }
    // Segundos en los que suena ese audio en la voz principal.
    double sounds(const std::string& media) const {
        int64_t n = 0;
        for (const Clip& c : lead().clips)
            if (!c.muted && (c.mediaId == media || c.stretch.sourceMediaId == media)) n += c.length;
        return double(n) / p.sampleRate;
    }
    int withState(PolishWhy w) const {
        int n = 0;
        for (const auto& [id, why] : polishedLines(p, song())) n += why == w;
        return n;
    }
};
int verses(const Song& s) {
    return int(std::count_if(s.parts[0].lines.begin(), s.parts[0].lines.end(), [](const SungLine& l) { return !l.empty(); }));
}

}  // namespace

TEST(repasar_que_se_le_pide) {
    Studio x;
    x.sing();
    const Song s = x.song();
    const PolishPlan plan = polishPlan(x.p, s);
    CHECK(int(plan.lines.size()) == verses(s));
    CHECK_NEAR(plan.bpm, s.bpm, 1e-6);
    for (size_t i = 0; i < plan.lines.size(); ++i) {
        const PolishLine& l = plan.lines[i];
        CHECK(l.to > l.from && l.lo <= l.from && l.hi >= l.to);
        CHECK(!holds(l.text, "("));   // lo de los paréntesis lo cantan los coros
        if (!i) continue;
        const PolishLine& a = plan.lines[i - 1];
        CHECK(l.at >= a.time(a.to));                                             // uno detrás de otro
        CHECK(l.at - a.time(a.to) < 6);                                          // y sin huecos largos
        if (l.from - a.to < 4) CHECK_NEAR(l.at - a.at, l.from - a.from, 1e-6);   // los cortos, como en su audio
    }
    CHECK(plan.seconds > plan.lines.back().at && plan.seconds < s.seconds() + 5);
    const musicai::Order o = polishOrder(s, plan, 116, "/tmp/voz.wav");
    CHECK(holds(o.caption, "A cappella solo male vocal singing in Spanish"));
    CHECK(holds(o.caption, "trap lead vocal") && holds(o.caption, "sad and emotional") && holds(o.caption, "no instruments"));
    for (const unsigned char c : o.caption) CHECK(c < 128);
    CHECK(holds(o.tags, "[Verse 1]\nOtra madrugada mirando el techo\nGuardo tus promesas debajo del pecho"));
    CHECK(holds(o.tags, "[Pre-Chorus]\n") && holds(o.tags, "[Chorus]\nTe llamo y no estás") && holds(o.tags, "[Verse 2]\n"));
    CHECK(o.tags.size() > 9 && o.tags.substr(o.tags.size() - 9) == "\n\n[Outro]");
    CHECK(o.key.size() > 6 && holds(o.key, " minor") && o.meter == "4");
    const auto j = musicai::makeRequest(musicai::makePaths("/datos", "/app"), o, "/sale", "repasada");
    CHECK(j["language"] == "es" && j["model"] == "normal");
    CHECK(j["base"]["path"] == "/tmp/voz.wav" && j["base"]["follow"] == true && !j["base"].contains("lead"));
    CHECK_NEAR(j["base"]["strength"].get<double>(), 0.65, 1e-9);
    CHECK(!j.contains("write") && !j.contains("fix") && !j.contains("part"));
    CHECK_NEAR(j["seconds"].get<double>(), plan.seconds, 1e-9);
    // Quien toca no lleva idioma: a las instrumentales no les cambia nada.
    CHECK(!musicai::makeRequest(musicai::makePaths("/datos", "/app"), musicai::Order(), "/sale", "x").contains("language"));
}

TEST(repasar_solo_si_se_pide) {
    // De serie, no: hasta que se oiga en más voces, lo decide la persona.
    Settings s;
    CHECK(!s.polishVoice && holds(settingsText(s), "\"polishVoice\": false"));
    s.polishVoice = true, s.polishPerSecond = 5.5;
    CHECK(holds(settingsText(s), "\"polishVoice\": true") && holds(settingsText(s), "\"polishPerSecond\": 5.5"));
}

TEST(repasar_describe_a_quien_canta) {
    Song s;
    s.beat.genre = beat::Genre::Ballad;
    PolishPlan p = planOf(3);
    CHECK(holds(polishOrder(s, p, 0, "").caption, "A cappella solo vocal singing"));
    CHECK(holds(polishOrder(s, p, 196, "").caption, "male tenor vocal singing"));
    CHECK(holds(polishOrder(s, p, 240, "").caption, "female vocal singing"));
    p.lines[0].delivery = p.lines[1].delivery = Delivery::Spoken;
    CHECK(holds(polishOrder(s, p, 120, "").caption, "male vocal rapping in Spanish, rhythmic ballad lead vocal"));
    // La altura se le oye a ella: aquí, entre La2 y Mi3.
    const double hz = voiceHeight(*voiceOf(planOf(2), {{}}));
    CHECK(hz > 215 && hz < 300);
    AudioBuffer quiet;
    quiet.allocate(1, kRate, kRate);
    CHECK(voiceHeight(quiet) == 0);
}

TEST(repasar_lee_donde_canta_cada_verso) {
    std::vector<musicai::Made> made;
    CHECK(musicai::parseMade(nlohmann::json::parse(R"({"files":[{"path":"a.wav","seed":7,"verses":[{"text":"uno","from":1.5,"to":2.25,"seen":0.8},{"text":"dos","from":3,"to":4,"seen":0.1}]},{"path":"b.wav","seed":8}]})"), made));
    CHECK(made.size() == 2 && made[0].verses.size() == 2 && made[1].verses.empty());
    CHECK(made[0].verses[1].text == "dos");
    CHECK_NEAR(made[0].verses[0].seen, 0.8, 1e-9);
    // Los que se repiten se reparten lo que mira la red: cuentan juntos. Si no casan con la letra, no se sabe.
    PolishPlan p = planOf(4);
    p.lines[1].text = "Vuelve conmigo, no tardes", p.lines[3].text = "vuelve conmigo no tardes";
    const auto seen = polishSeen(p, {{"", 0, 0, 0.8}, {"", 0, 0, 0.2}, {"", 0, 0, 0.1}, {"", 0, 0, 0.25}});
    CHECK(seen.size() == 4);
    CHECK_NEAR(seen[1], 0.45, 1e-9);
    CHECK_NEAR(seen[3], 0.45, 1e-9);
    CHECK_NEAR(seen[2], 0.1, 1e-9);
    CHECK(polishSeen(p, {{"", 0, 0, 0.8}}).empty());
}

TEST(repasar_juzga_verso_a_verso) {
    const PolishPlan p = planOf(7);
    const auto base = voiceOf(p, {{}});
    std::vector<Sings> how(7);
    for (Sings& s : how) s.wave = 0.25, s.loud = 0.3;   // canta parecido, con otro vibrato y mucho más flojo
    how[1].up = 2;                                      // otra melodía
    how[2].late = 0.09;                                 // tarde
    how[3].bright = 2.3;                                // otra voz
    how[4].silent = true;                               // se lo salta
    const auto take = voiceOf(p, how, 0.0001);          // y con un zumbido de fondo donde no canta nadie
    const PolishResult r = polishJudge(p, *base, {take}, {});
    CHECK(r.audio && r.audio->frames == base->frames && r.verdicts.size() == 7);
    const PolishWhy want[] = {PolishWhy::Good, PolishWhy::Tune, PolishWhy::Late, PolishWhy::Voice, PolishWhy::Missing, PolishWhy::Good, PolishWhy::Good};
    for (size_t i = 0; i < 7; ++i) CHECK(r.verdicts[i].why == want[i]);
    CHECK(r.good() == 3);
    CHECK_NEAR(r.verdicts[2].lateMs, 90, 12);
    CHECK_NEAR(r.verdicts[0].lateMs, 0, 4);
    CHECK(r.verdicts[0].tune > 0.95 && r.verdicts[1].tune < 0.1 && r.verdicts[0].voiceDb < 2);
    // Los que no valen se quedan tal cual, muestra a muestra. Los demás, al nivel de antes.
    for (const size_t i : {1u, 2u, 3u, 4u}) CHECK(same(*r.audio, *base, p.lines[i].at, p.lines[i].time(p.lines[i].to)));
    for (const size_t i : {0u, 5u, 6u}) {
        const double a = p.lines[i].at, b = p.lines[i].time(p.lines[i].to);
        CHECK(!same(*r.audio, *base, a, b));
        CHECK_NEAR(20 * std::log10(rms(*r.audio, a, b) / rms(*base, a, b)), 0, 0.7);
    }
    // Donde la voz callaba no suena nada, ni al principio, ni entre versos, ni al final.
    CHECK(rms(*r.audio, 0, 0.7) < 1e-5);
    CHECK(rms(*r.audio, p.lines[5].time(p.lines[5].to) + 0.25, p.lines[6].at - 0.25) < 1e-5);
    CHECK(rms(*r.audio, p.lines[6].time(p.lines[6].to) + 0.3, p.seconds) < 1e-5);
    // Y si la red dice que un verso no lo ha cantado, no vale aunque suene.
    std::vector<double> seen(7, 0.8);
    seen[5] = 0.1;
    CHECK(polishJudge(p, *base, {take}, {seen}).verdicts[5].why == PolishWhy::Missing);
    CHECK(!polishJudge(p, *base, {take}, {}, [](double) { return false; }).audio);   // cancelado
}

TEST(repasar_otra_voz_no_vale_aunque_cada_verso_se_parezca) {
    // En un solo verso la forma del sonido baila; con todos juntos se sabe si es la misma persona.
    const PolishPlan p = planOf(6);
    const auto base = voiceOf(p, {{}});
    Sings other;
    other.bright = 1.85;
    const PolishResult r = polishJudge(p, *base, {voiceOf(p, {other})}, {});
    for (const PolishVerdict& v : r.verdicts) CHECK(v.voiceDb < 5 && v.why == PolishWhy::Voice);   // ninguno llega al tope suelto
    CHECK(same(*r.audio, *base, 0, p.seconds - 0.1));
}

TEST(repasar_con_dos_versiones_coge_la_buena_de_cada_verso) {
    const PolishPlan p = planOf(4);
    const auto base = voiceOf(p, {{}});
    std::vector<Sings> a(4), b(4);
    a[1].up = 3, a[2].up = 3;
    b[0].up = 3, b[1].wave = 0.2, b[2].up = -4;
    const PolishResult r = polishJudge(p, *base, {voiceOf(p, a), voiceOf(p, b)}, {});
    CHECK(r.good() == 3);
    CHECK(r.verdicts[0].take == 0 && r.verdicts[3].take == r.verdicts[0].take);   // manda una, para que suene a una sola toma
    CHECK(r.verdicts[1].good() && r.verdicts[1].take == 1);
    CHECK(!r.verdicts[2].good());
}

TEST(repasar_vuelve_a_poner_el_autotune) {
    const PolishPlan p = planOf(5);
    Sings flat, loose;
    flat.wave = 0;        // clavada a cada nota: el autotune marcado
    loose.wave = 0.35;    // la red la canta suelta
    const auto base = voiceOf(p, {flat}), take = voiceOf(p, {loose});
    const PolishResult r = polishJudge(p, *base, {take}, {});
    CHECK(r.good() == 5);
    CHECK(r.tuned > 0.8);
    CHECK(polishJudge(p, *r.audio, {r.audio}, {}).tuned > 0.6);        // y sale otra vez clavada
    CHECK(polishJudge(p, *take, {take}, {}).tuned < 0.5);              // que suelta no lo estaba
    CHECK(polishJudge(p, *take, {base}, {}).tuned == 0);               // a quien canta natural no se le pone
}

TEST(repasar_entra_en_la_cancion_y_se_puede_volver) {
    Studio x;
    const std::string sung = x.sing()["principal"];
    const Project before = x.p;
    CHECK(polishState(x.p) == PolishState::None);
    const int all = verses(x.song());
    const std::string bad = x.song().parts[0].lines[2].id;
    const std::string done = x.polish({bad});
    CHECK(polishState(x.p) == PolishState::Polished);
    CHECK(x.sounds(done) > 30 && x.sounds(sung) == 0);
    CHECK(x.withState(PolishWhy::Good) == all - 1 && x.withState(PolishWhy::Tune) == 1);
    CHECK(polishPlan(x.p, x.song()).empty());                          // no queda nada por repasar
    const PolishPlan missing = polishPlan(x.p, x.song(), PolishScope::Missing);   // salvo el que no ha mejorado, si se pide
    CHECK(missing.lines.size() == 1 && missing.lines[0].id == bad);
    CHECK(int(polishPlan(x.p, x.song(), PolishScope::All).lines.size()) == all);   // o todos, para otra pasada
    CHECK(polishPlan(x.p, x.song(), PolishScope::All).lines[0].media == sung);     // que parte de la cantada, no de la repasada
    CHECK(pendingLines(x.song(), kAna).empty());                       // sigue estando cantada
    // Las dos se guardan con la canción.
    const auto used = mediaInUse(x.p);
    CHECK(std::count(used.begin(), used.end(), sung) == 1 && std::count(used.begin(), used.end(), done) == 1);
    Project back;
    std::vector<MediaRef> refs;
    std::string error;
    CHECK(deserializeProject(serializeProject(x.p, x.pool, "/x"), "/x", back, refs, error));
    CHECK(back.song.polish == x.p.song.polish && !back.song.polish.empty());
    CHECK(std::count_if(refs.begin(), refs.end(), [&](const MediaRef& r) { return r.id == sung || r.id == done; }) == 2);
    // Oír la de antes y volver: cambia el audio y nada más.
    const std::vector<Clip> with = x.lead().clips;
    soundPolish(x.p, false);
    CHECK(polishState(x.p) == PolishState::Before && x.sounds(sung) > 30 && x.sounds(done) == 0);
    CHECK(x.lead().clips.size() == with.size() && x.lead().clips[0].start == with[0].start && x.lead().clips[0].length == with[0].length);
    CHECK(x.withState(PolishWhy::Good) == all - 1);
    CHECK(mediaInUse(x.p).size() == used.size());                      // la repasada no se pierde al guardar
    soundPolish(x.p, true);
    CHECK(x.lead().clips[0].mediaId == with[0].mediaId);
    // Los coros y los dobles no se tocan.
    for (const auto& [part, id] : before.song.tracks)
        if (part != "principal") CHECK(x.p.findTrack(id)->clips[0].mediaId == before.findTrack(id)->clips[0].mediaId);
}

TEST(repasar_va_con_la_cancion_cuando_se_cambia) {
    Studio x;
    const std::string sung = x.sing()["principal"], done = x.polish();
    const int all = verses(x.song());
    // Otra toma de un verso: ese hay que repasarlo otra vez, y solo ese.
    const std::string id = x.song().parts[0].lines[4].id;
    const std::string fresh = x.sing({id})["principal"];
    CHECK(x.withState(PolishWhy::Good) == all - 1);
    CHECK(polishedLines(x.p, x.song()).count(id) == 0);
    const PolishPlan one = polishPlan(x.p, x.song());
    CHECK(one.lines.size() == 1 && one.lines[0].id == id && one.lines[0].media == fresh);
    CHECK(one.seconds >= 5 && one.seconds < 12);
    // La de antes vuelve a sonar donde estaba, y el verso nuevo sigue siendo el nuevo.
    CHECK(soundPolish(x.p, false) > 0 && soundPolish(x.p, false) == 0);
    CHECK(x.sounds(sung) > 20 && x.sounds(fresh) > 1 && x.sounds(done) == 0);
    x.polish();   // se repasa lo que falta con la de antes puesta: suena todo lo repasado, y no mitad y mitad
    CHECK(x.withState(PolishWhy::Good) == all && x.p.song.polish.size() == 2);
    CHECK(x.sounds(fresh) == 0 && x.sounds(sung) == 0 && x.sounds(done) > 20);
    // Otro tempo, con las partes como estén: el repasado se estira igual que el cantado, y se puede volver a él.
    CHECK(retime(x.p, x.pool, x.song().bpm * 1.1));
    CHECK(polishState(x.p) == PolishState::Polished && x.withState(PolishWhy::Good) == all);
    const Clip fast = x.lead().clips[0];
    CHECK(!fast.stretch.empty() && fast.stretch.sourceMediaId == done);
    soundPolish(x.p, false);
    CHECK(x.lead().clips[0].stretch.sourceMediaId == sung && x.lead().clips[0].stretch.ratio == fast.stretch.ratio && x.lead().clips[0].start == fast.start);
    CHECK(x.lead().clips[0].mediaId != fast.mediaId);
    // Si se repasa ahora, se le da como está cantada: a su tempo de antes.
    CHECK_NEAR(polishPlan(x.p, x.song(), PolishScope::All).bpm, x.song().bpm / 1.1, 0.01);
    CHECK(polishPlan(x.p, x.song(), PolishScope::All).key == x.song().key);
    // Y en su tono de antes, si la canción se ha subido con las partes movidas: el audio es el mismo, y se sube al sonar.
    for (Clip& c : x.p.findTrack(x.lead().id)->clips) {
        edit::StretchSettings up = edit::stretchSettings(c);
        up.semitones = 2;
        CHECK(edit::stretchClip(c, up, 0, 128));
    }
    CHECK(polishPlan(x.p, x.song(), PolishScope::All).key == (x.song().key + 10) % 12);
    soundPolish(x.p, true);
    CHECK(polishState(x.p) == PolishState::Polished && x.lead().clips[0].stretch.sourceMediaId == done && x.lead().clips[0].stretch.semitones == 2);
}

TEST(repasar_se_va_con_la_voz_que_lo_canto) {
    Studio x;
    x.sing();
    const std::string done = x.polish();
    // La canta otra persona: lo repasado de la primera no se queda puesto.
    const std::string other = x.sing({}, kBeto, 0.3f)["principal"];
    CHECK(x.sounds(done) == 0 && x.sounds(other) > 30);
    CHECK(polishState(x.p) == PolishState::None && polishedLines(x.p, x.song()).empty());
    CHECK(int(polishPlan(x.p, x.song()).lines.size()) == verses(x.song()));
    soundPolish(x.p, true);
    CHECK(x.sounds(done) == 0);
    x.polish();
    CHECK(x.p.song.polish.size() == 1);   // de la de antes ya no hace falta acordarse
    // Lo que se estaba repasando ya no está en la canción: no entra.
    const PolishPlan old = polishPlan(x.p, x.song(), PolishScope::All);
    PolishResult r;
    for (const PolishLine& l : old.lines) r.verdicts.push_back({l.id});
    x.sing({}, kAna, 0.4f);
    const Project now = x.p;
    CHECK(putPolish(x.p, old, r, {{old.lines[0].media, x.audio(1000, 0.9f)}}) == 0);
    CHECK(x.p.song.polish == now.song.polish && x.lead().clips[0].mediaId == now.findTrack(x.lead().id)->clips[0].mediaId);
}

TEST(repasar_deja_lo_que_ha_grabado_la_persona) {
    Studio x;
    x.sing();
    // Encima de un verso, en la misma pista, canta ella: ese no se repasa.
    const Song s = x.song();
    const SungLine& l = s.parts[0].lines[1];
    const double k = x.p.samplesPerBeat() / beat::kTicksPerBeat;
    const auto mine = x.audio(int64_t((l.end() - l.start()) * k) + 9000, 0.2f);
    Track& t = *x.p.findTrack(x.lead().id);
    for (const int64_t at : {x.p.song.start + int64_t(l.start() * k) - 3000, x.p.song.start + int64_t(l.end() * k) + 3000}) {
        std::vector<std::string> cross;
        for (const Clip& c : t.clips)
            if (c.start < at && c.end() > at) cross.push_back(c.id);
        for (const std::string& id : cross) edit::splitClip(x.p, id, at);
    }
    for (Clip& c : t.clips)
        if (c.start < x.p.song.start + int64_t(l.end() * k) && c.end() > x.p.song.start + int64_t(l.start() * k)) c.muted = true;
    edit::addClip(x.p, t.id, *mine, x.p.song.start + int64_t(l.start() * k) - 3000);
    const PolishPlan plan = polishPlan(x.p, x.song());
    CHECK(int(plan.lines.size()) == verses(s) - 1);
    CHECK(std::none_of(plan.lines.begin(), plan.lines.end(), [&](const PolishLine& q) { return q.id == l.id || q.media == mine->id; }));
    x.polish();
    CHECK(x.sounds(mine->id) > 0.5);
}

TEST(repasar_pone_cada_verso_en_su_audio) {
    // Dos audios cantados (la canción y un verso que se cantó después): a la red se le dan seguidos, y lo que vuelve va cada uno al suyo.
    PolishPlan p = planOf(3);
    p.lines[1].media = "suelta", p.lines[1].from = 1.0, p.lines[1].to = 1.0 + kLong, p.lines[1].lo = 0.2, p.lines[1].hi = 1.0 + kLong + 0.6;
    p.lines[2].from = 6.2, p.lines[2].to = 6.2 + kLong, p.lines[2].lo = 5.6, p.lines[2].hi = 6.2 + kLong + 0.6;
    const auto a = std::make_shared<AudioBuffer>(), b = std::make_shared<AudioBuffer>();
    a->allocate(1, int64_t(9 * kRate), kRate), b->allocate(1, int64_t(4 * kRate), kRate);
    sing(*a, 1.0, {}, 1), sing(*a, 3.6, {}, 9), sing(*a, 6.2, {}, 3), sing(*b, 1.0, {}, 2);   // en 3,6 está el verso viejo: no se le da
    const std::map<std::string, AudioBufferPtr> voices = {{"cantada", a}, {"suelta", b}};
    const auto base = polishBase(p, voices);
    CHECK(base && std::fabs(base->durationSeconds() - p.seconds) < 0.01);
    for (const PolishLine& l : p.lines) CHECK(rms(*base, l.at, l.time(l.to)) > 0.02);
    CHECK(rms(*base, p.lines[2].time(p.lines[2].hi) + 0.1, p.seconds) < 1e-6);
    CHECK(polishBase(p, {{"cantada", a}}) == nullptr);   // falta uno
    std::vector<Sings> how(3);
    for (Sings& s : how) s.wave = 0.3;
    how[2].up = 2;
    const PolishResult r = polishJudge(p, *base, {voiceOf(p, how)}, {});
    CHECK(r.good() == 2);
    const auto x = polishedVoice(p, r, "cantada", *a), y = polishedVoice(p, r, "suelta", *b);
    CHECK(x->frames == a->frames && y->frames == b->frames);
    CHECK(!same(*x, *a, 1.0, 1.0 + kLong) && !same(*y, *b, 1.0, 1.0 + kLong));
    CHECK(same(*x, *a, 3.4, 9.0 - 0.01));   // ni el verso que no valía ni el viejo se tocan
    CHECK_NEAR(20 * std::log10(rms(*x, 1.0, 1.0 + kLong) / rms(*a, 1.0, 1.0 + kLong)), 0, 0.7);
    // Otra pasada en la que falla el primero: se queda el que ya estaba repasado.
    std::vector<Sings> worse(3);
    worse[0].up = 5, worse[2].wave = 0.3;
    const PolishResult q = polishJudge(p, *base, {voiceOf(p, worse)}, {});
    CHECK(!q.verdicts[0].good() && q.verdicts[2].good());
    const auto z = polishedVoice(p, q, "cantada", *a, x.get());
    CHECK(same(*z, *x, 1.0, 1.0 + kLong) && !same(*z, *x, 6.2, 6.2 + kLong));
}
