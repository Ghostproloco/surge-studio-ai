// Medidas de una canción ya compuesta: si los acentos caen donde deben, si las notas son del acorde, si se puede cantar.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>

#include "services/song/song_internal.h"

namespace surge::song {

std::string noteName(int midi) {
    static const char* const k[] = {"Do", "Do#", "Re", "Mib", "Mi", "Fa", "Fa#", "Sol", "Lab", "La", "Sib", "Si"};
    return std::string(k[((midi % 12) + 12) % 12]) + std::to_string(midi / 12 - 1);
}

std::pair<int, int> sungRange(const Song& s) {
    int low = 127, high = 0;
    for (const SungLine& l : s.parts.empty() ? std::vector<SungLine>() : s.parts[0].lines)
        for (const auto& v : l.notes)
            for (const SungNote& q : v)
                if (l.delivery != Delivery::Spoken) low = std::min(low, q.pitch), high = std::max(high, q.pitch);   // al que rapea el tono le da igual
    return {low, high};
}

std::string reach(const Song& s) {
    // Hasta dónde canta cómoda una persona sin entrenar: desde dónde, hasta dónde y a partir de qué nota hay que apretar o irse al falsete.
    struct Limits {
        int low, high, strain;
    };
    static constexpr Limits k[] = {{55, 71, 74}, {52, 68, 71}, {47, 64, 67}, {42, 60, 63}};   // en el orden de singers()
    const SungLine* top = nullptr;
    const auto [low, high] = sungRange(s);
    if (high == 0) return "Va rapeada: no hay notas a las que llegar.";
    for (const SungLine& l : s.parts[0].lines)   // el primero en el que sale
        for (const auto& v : l.notes)
            for (const SungNote& q : v)
                if (!top && l.delivery != Delivery::Spoken && q.pitch == high) top = &l;
    const auto verdict = [&](size_t i) -> std::string {
        const std::string who = singers()[i].who;
        const Limits& x = k[i];
        if (high > x.strain) return "A " + who + " se le va demasiado arriba. ";
        if (high > x.high) return "A " + who + " le queda alta: en lo de arriba hay que apretar. ";
        if (low < x.low - 3) return "A " + who + " se le va demasiado abajo. ";
        return "U" + who.substr(1) + " llega con comodidad. ";
    };
    const int who = singerOf(s.request.voice);
    return (who >= 0 ? verdict(size_t(who)) : verdict(0) + verdict(2)) + "La nota más alta es un " + noteName(high) + (top ? ", en «" + shortText(top->line) + "»." : ".");
}

SongStats measure(const Song& s) {
    SongStats m;
    if (!s.ok || s.parts.empty()) return m;
    const Stage st(s);
    const std::vector<SungLine>& lines = s.parts[0].lines;
    const int beat = beat::kTicksPerBeat;
    double stressed = 0, strong = 0, onBeat = 0, weak = 0, weakDown = 0, anchors = 0, chord = 0, color = 0;
    double moves = 0, steps = 0, big = 0, sungTime = 0, ornaments = 0, rests = 0, restSum = 0;
    double vWeight = 0, vSum = 0, cWeight = 0, cSum = 0, vCount = 0, cCount = 0;
    m.low = 127;
    m.restMin = 1e9;
    std::map<int, const SungLine*> model;
    double same = 0, compared = 0, chorusLines = 0, chorusKnown = 0;
    std::set<std::pair<int, int>> heard;   // melodías ya oídas en ese mismo estribillo o en otro
    for (size_t i = 0; i < lines.size(); ++i) {
        const SungLine& l = lines[i];
        if (l.empty()) continue;
        ++m.lines;
        const SectionKind kind = s.sections[size_t(l.section)].kind;
        const int from = st.sectionStart(l.section);
        int before = -1, still = 0, longest = 0;
        for (size_t k = 0; k < l.notes.size(); ++k) {
            const Syllable& y = l.line.syllables[k];
            ++m.syllables;
            if (l.notes[k].empty()) continue;
            if (l.notes[k].size() > 1) ++ornaments;
            const SungNote& q = l.notes[k][0];
            int length = 0;
            for (const SungNote& x : l.notes[k]) length += x.length;
            const float power = st.strongAt(l.section, q.start, l.triplet);
            const int phase = ((q.start - from) % beat + beat) % beat, inBar = ((q.start - from) % st.bar + st.bar) % st.bar;
            const bool pulse = phase < 100 || phase > beat - 60, down = inBar < 100 || inBar > st.bar - 60;
            if (y.stress) {
                ++stressed;
                strong += power >= kStrong ? 1 : 0;
                onBeat += pulse ? 1 : 0;
            } else if (y.weight < 0.25f) {
                ++weak;
                weakDown += down ? 1 : 0;
            }
            if (l.delivery != Delivery::Spoken && (pulse || length >= beat)) {
                ++anchors;
                const float fit = fitOf(st.chordFor(l.section, q.start, length), q.pitch, st.h.major);
                chord += fit > 0.9f ? 1 : 0;
                color += fit > 0.1f ? 1 : 0;
            }
            longest = std::max(longest, length);
            still = q.pitch == before ? still + 1 : 1;
            if (l.delivery != Delivery::Spoken) m.stillRun = std::max(m.stillRun, still);
            for (const SungNote& x : l.notes[k]) {
                ++m.notes;
                m.low = std::min(m.low, x.pitch);
                m.high = std::max(m.high, x.pitch);
                if (before >= 0) {
                    const int iv = std::abs(x.pitch - before);
                    ++moves;
                    steps += iv <= 2 ? 1 : 0;
                    big += iv > 7 ? 1 : 0;
                    m.maxLeap = std::max(m.maxLeap, iv);
                }
                before = x.pitch;
                if (kind == SectionKind::Verse) vSum += double(x.pitch) * x.length, vWeight += x.length;
                if (kind == SectionKind::Chorus) cSum += double(x.pitch) * x.length, cWeight += x.length;
            }
        }
        if (kind == SectionKind::Verse) m.verseLong += s.secondsOf(longest), ++vCount;
        if (kind == SectionKind::Chorus) m.chorusLong += s.secondsOf(longest), ++cCount;
        const double t = s.secondsOf(l.end() - l.start());
        sungTime += t;
        if (l.notes.size() >= 3) m.rateMax = std::max(m.rateMax, double(l.notes.size()) / std::max(0.05, t));
        if (l.tune >= 0) {
            const auto it = model.find(l.tune);
            if (it == model.end()) model[l.tune] = &l;
            else {
                // Cuánto se parece a la primera vez que sonó esa melodía: misma nota en el mismo momento.
                for (const auto& v : l.notes) {
                    if (v.empty()) continue;
                    int near = -1, dist = 1 << 30;
                    for (const auto& w : it->second->notes)
                        if (!w.empty() && std::abs((w[0].start - it->second->from) - (v[0].start - l.from)) < dist) {
                            dist = std::abs((w[0].start - it->second->from) - (v[0].start - l.from));
                            near = w[0].pitch;
                        }
                    ++compared;
                    same += near == v[0].pitch ? 1 : 0;
                }
            }
            if (kind == SectionKind::Chorus) {
                ++chorusLines;
                chorusKnown += heard.count({l.tune, 0}) ? 1 : 0;
                heard.insert({l.tune, 0});
            }
        }
        if (i + 1 < lines.size() && !lines[i + 1].empty()) {
            const double r = s.secondsOf(lines[i + 1].start() - l.end());
            m.restMin = std::min(m.restMin, r);
            restSum += r;
            ++rests;
        }
    }
    const auto percent = [](double a, double b) { return b > 0 ? 100.0 * a / b : 0.0; };
    m.stressStrong = percent(strong, stressed);
    m.stressBeat = percent(onBeat, stressed);
    m.weakDown = percent(weakDown, weak);
    m.chordStrong = percent(chord, anchors);
    m.chordOrColor = percent(color, anchors);
    m.rateMean = sungTime > 0 ? m.syllables / sungTime : 0;
    m.stepwise = percent(steps, moves);
    m.bigLeaps = percent(big, moves);
    m.verseCenter = vWeight > 0 ? vSum / vWeight : 0;
    m.chorusCenter = cWeight > 0 ? cSum / cWeight : 0;
    if (vCount > 0) m.verseLong /= vCount;
    if (cCount > 0) m.chorusLong /= cCount;
    m.tuneRepeat = percent(same, compared);
    m.chorusRepeat = percent(chorusKnown, chorusLines);
    m.restMean = rests > 0 ? restSum / rests : 0;
    if (rests == 0) m.restMin = 0;
    m.melisma = percent(ornaments, m.syllables);
    if (m.notes == 0) m.low = 0;
    return m;
}

Clash countClashes(const Song& s, const beat::BeatPlan& plan) {
    Clash c;
    if (!s.ok || s.parts.empty()) return c;
    const Stage st(s);
    const int bar = plan.barTicks();
    for (const SungLine& l : s.parts[0].lines) {
        if (l.empty()) continue;
        for (const auto& v : l.notes)
            for (const SungNote& q : v) {
                // Rozar medio tono al pasar es normal; quedarse 0,3 s, no. Las tensiones del acorde (la séptima mayor con su
                // tónica) son color y no cuentan.
                double worst = 0;
                for (const beat::PartPlan& p : plan.parts) {
                    if (p.part != beat::Part::Chords && p.part != beat::Part::Pad && p.part != beat::Part::Lead && p.part != beat::Part::Counter) continue;
                    for (size_t i = 0; i < p.notes.size(); ++i) {
                        const int base = plan.sections[i].firstBar * bar;
                        for (const beat::Note& n : p.notes[i]) {
                            const int a = std::max(q.start, base + n.start), b = std::min(q.end(), base + n.start + n.length), d = std::abs(n.pitch - q.pitch) % 12;
                            if (b > a && (d == 1 || d == 11) && fitOf(st.chordAt(l.section, (a + b) / 2), q.pitch, st.h.major) < 0.1f) worst = std::max(worst, st.secondsOf(b - a));
                        }
                    }
                }
                c.semitones += worst >= 0.3 ? 1 : 0;
            }
        for (const beat::PartPlan& p : plan.parts) {
            if (p.part != beat::Part::Lead && !(p.part == beat::Part::Counter && !beat::rangeOf(p.preset).holds)) continue;
            for (size_t i = 0; i < p.notes.size(); ++i) {
                const int base = plan.sections[i].firstBar * bar;
                for (const beat::Note& n : p.notes[i])
                    if (base + n.start >= l.start() - 60 && base + n.start < l.end() - 60) ++c.leadOver;
            }
        }
    }
    return c;
}

}  // namespace surge::song
