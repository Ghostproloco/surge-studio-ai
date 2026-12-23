#include "dsp/pitch/pitch.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <numeric>

namespace surge::pitch {

int maxPeriodFor(int sampleRate) { return int(std::ceil(double(sampleRate) / kMinHz)); }
int hopFor(int sampleRate) { return std::max(1, int(std::lround(sampleRate * 0.005))); }

// ---------------------------------------------------------------------------
// Detector YIN
// ---------------------------------------------------------------------------
Detector::Detector(int sampleRate) : sr_(std::max(8000, sampleRate)) {
    dec_ = std::max(1, int(std::lround(sr_ / 11025.0)));
    maxP_ = maxPeriodFor(sr_);
    minP_ = std::max(2, int(std::floor(double(sr_) / kMaxHz)));
    tauMaxD_ = (maxP_ + dec_ - 1) / dec_ + 1;
    tauMinD_ = std::max(2, minP_ / dec_);
    integD_ = tauMaxD_;
    wd_ = integD_ + tauMaxD_ + 2;
    win_ = wd_ * dec_;
    xd_.assign(size_t(wd_), 0.0f);
    d_.assign(size_t(tauMaxD_ + 2), 0.0f);
}

Detector::Result Detector::detect(const float* x) {
    Result r;
    double ss = 0.0;
    for (int i = 0; i < win_; ++i) ss += double(x[i]) * x[i];
    r.rms = float(std::sqrt(ss / win_));
    if (r.rms < 1e-7f) return r;

    // Diezmado con media de 'dec_' muestras.
    const float inv = 1.0f / float(dec_);
    for (int i = 0; i < wd_; ++i) {
        float s = 0.0f;
        for (int k = 0; k < dec_; ++k) s += x[i * dec_ + k];
        xd_[size_t(i)] = s * inv;
    }
    // Funcion diferencia y diferencia normalizada acumulada (CMND).
    float* d = d_.data();
    d[0] = 1.0f;
    double run = 0.0;
    for (int tau = 1; tau <= tauMaxD_; ++tau) {
        double acc = 0.0;
        const float* a = xd_.data();
        const float* b = xd_.data() + tau;
        for (int j = 0; j < integD_; ++j) {
            const float df = a[j] - b[j];
            acc += double(df) * df;
        }
        run += acc;
        d[tau] = run > 0.0 ? float(acc * tau / run) : 1.0f;
    }
    int best = -1;
    for (int tau = tauMinD_; tau <= tauMaxD_; ++tau) {
        if (d[tau] < kYinThreshold) {
            while (tau + 1 <= tauMaxD_ && d[tau + 1] < d[tau]) ++tau;
            best = tau;
            break;
        }
    }
    if (best < 0) {
        float mn = 1e9f;
        for (int tau = tauMinD_; tau <= tauMaxD_; ++tau)
            if (d[tau] < mn) {
                mn = d[tau];
                best = tau;
            }
    }
    if (best < 0) return r;
    r.clarity = std::clamp(1.0f - d[best], 0.0f, 1.0f);
    if (best >= tauMaxD_) return r;  // en el borde: no hay periodo dentro del rango
    double tauD = best;
    if (best > 1) {
        const double a = d[best - 1], b = d[best], c = d[best + 1];
        const double den = a - 2.0 * b + c;
        if (den > 1e-12) tauD += std::clamp(0.5 * (a - c) / den, -0.5, 0.5);
    }

    // Refinado a la frecuencia original alrededor de la estimacion.
    const int lf = win_ - maxP_ - 4 * dec_ - 2;
    const int center = int(std::lround(tauD * dec_));
    const int lo = std::max(2, center - dec_), hi = std::min(win_ - lf - 1, center + dec_);
    double bestD = 1e300;
    int bestL = center;
    // D(L) en el rango; se guardan los tres alrededor del minimo para interpolar.
    double vals[64];
    const int span = std::min(63, hi - lo);
    for (int i = 0; i <= span; ++i) {
        const int L = lo + i;
        double acc = 0.0;
        for (int j = 0; j < lf; ++j) {
            const float df = x[j] - x[j + L];
            acc += double(df) * df;
        }
        vals[i] = acc;
        if (acc < bestD) {
            bestD = acc;
            bestL = L;
        }
    }
    double period = bestL;
    const int bi = bestL - lo;
    if (bi > 0 && bi < span) {
        const double a = vals[bi - 1], b = vals[bi], c = vals[bi + 1];
        const double den = a - 2.0 * b + c;
        if (den > 1e-18) period += std::clamp(0.5 * (a - c) / den, -0.5, 0.5);
    }
    if (span <= 0) period = tauD * dec_;
    r.period = float(period);
    r.hz = float(sr_ / period);
    r.voiced = r.clarity >= kVoicedClarity && r.rms >= kGateRms && r.hz >= kMinHz * 0.97f && r.hz <= kMaxHz * 1.03f;
    if (!r.voiced) r.period = 0.0f, r.hz = 0.0f;
    return r;
}

// ---------------------------------------------------------------------------
// Pista completa
// ---------------------------------------------------------------------------
Track analyze(const float* mono, int64_t frames, int sampleRate, const std::function<bool(float)>& progress) {
    Track t;
    t.sampleRate = sampleRate;
    t.hop = hopFor(sampleRate);
    if (!mono || frames <= 0) return t;
    Detector det(sampleRate);
    const int W = det.windowSize();
    std::vector<float> buf(size_t(W), 0.0f);
    const int64_t n = (frames + t.hop - 1) / t.hop;
    t.midi.assign(size_t(n), 0.0f);
    t.clarity.assign(size_t(n), 0.0f);
    t.rms.assign(size_t(n), 0.0f);
    for (int64_t k = 0; k < n; ++k) {
        const int64_t start = k * t.hop - W / 2;
        if (start >= 0 && start + W <= frames) {
            std::copy(mono + start, mono + start + W, buf.begin());
        } else {
            for (int i = 0; i < W; ++i) {
                const int64_t s = start + i;
                buf[size_t(i)] = (s >= 0 && s < frames) ? mono[s] : 0.0f;
            }
        }
        const Detector::Result r = det.detect(buf.data());
        t.midi[size_t(k)] = r.voiced ? float(hzToMidi(r.hz)) : 0.0f;
        t.clarity[size_t(k)] = r.clarity;
        t.rms[size_t(k)] = r.rms;
        if (progress && (k % 256) == 0 && !progress(float(k) / float(n))) return Track{sampleRate, t.hop, {}, {}, {}};
    }
    cleanTrack(t);
    if (progress) progress(1.0f);
    return t;
}

static float medianOf(std::vector<float>& v) {
    if (v.empty()) return 0.0f;
    const size_t m = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + long(m), v.end());
    float hi = v[m];
    if (v.size() % 2) return hi;
    const float lo = *std::max_element(v.begin(), v.begin() + long(m));
    return 0.5f * (lo + hi);
}

void cleanTrack(Track& t) {
    auto& m = t.midi;
    const int n = int(m.size());
    if (n == 0) return;
    std::vector<float> win;
    // 1) Saltos de octava aislados.
    std::vector<float> fixed = m;
    for (int k = 0; k < n; ++k) {
        if (m[size_t(k)] <= 0.0f) continue;
        win.clear();
        for (int j = std::max(0, k - 7); j <= std::min(n - 1, k + 7); ++j)
            if (j != k && m[size_t(j)] > 0.0f) win.push_back(m[size_t(j)]);
        if (win.size() < 4) continue;
        const float med = medianOf(win);
        const float v = m[size_t(k)];
        if (std::fabs(v - med) > 9.0f) {
            const float alt = v > med ? v - 12.0f : v + 12.0f;
            if (std::fabs(alt - med) < 3.0f) fixed[size_t(k)] = alt;
        }
    }
    m = fixed;
    // 2) Huecos de 1-2 analisis entre tramos con tono parecido: se rellenan.
    for (int k = 1; k < n - 1; ++k) {
        if (m[size_t(k)] > 0.0f || m[size_t(k - 1)] <= 0.0f) continue;
        int e = k;
        while (e < n && m[size_t(e)] <= 0.0f && e - k < 3) ++e;
        if (e < n && e - k <= 2 && m[size_t(e)] > 0.0f && std::fabs(m[size_t(e)] - m[size_t(k - 1)]) < 1.0f) {
            const float a = m[size_t(k - 1)], b = m[size_t(e)];
            for (int j = k; j < e; ++j) m[size_t(j)] = a + (b - a) * float(j - k + 1) / float(e - k + 1);
        }
        k = e;
    }
    // 3) Islas con tono de menos de 3 analisis (15 ms): ruido.
    for (int k = 0; k < n;) {
        if (m[size_t(k)] <= 0.0f) {
            ++k;
            continue;
        }
        int e = k;
        while (e < n && m[size_t(e)] > 0.0f) ++e;
        if (e - k < 3)
            for (int j = k; j < e; ++j) m[size_t(j)] = 0.0f;
        k = e;
    }
    // 4) Mediana de 3 dentro de cada tramo.
    fixed = m;
    for (int k = 1; k < n - 1; ++k) {
        if (m[size_t(k - 1)] <= 0.0f || m[size_t(k)] <= 0.0f || m[size_t(k + 1)] <= 0.0f) continue;
        float a = m[size_t(k - 1)], b = m[size_t(k)], c = m[size_t(k + 1)];
        fixed[size_t(k)] = std::max(std::min(a, b), std::min(std::max(a, b), c));
    }
    m = fixed;
}

// ---------------------------------------------------------------------------
// Notas
// ---------------------------------------------------------------------------
std::vector<Note> segmentNotes(const Track& t) {
    std::vector<Note> out;
    const auto& m = t.midi;
    const int n = int(m.size());
    constexpr float kSplit = 0.6f;   // semitonos (sobre la curva suavizada)
    constexpr int kConfirm = 3;      // analisis seguidos fuera de la nota
    constexpr int kMinFrames = 8;    // 40 ms
    std::vector<float> tmp;
    for (int k = 0; k < n;) {
        if (m[size_t(k)] <= 0.0f) {
            ++k;
            continue;
        }
        int e = k;
        while (e < n && m[size_t(e)] > 0.0f) ++e;
        // Tramo con tono [k, e). Altura suavizada (mediana de 5).
        std::vector<float> s(size_t(e - k));
        for (int i = k; i < e; ++i) {
            tmp.clear();
            for (int j = std::max(k, i - 2); j <= std::min(e - 1, i + 2); ++j) tmp.push_back(m[size_t(j)]);
            s[size_t(i - k)] = medianOf(tmp);
        }
        // Curva muy suavizada (media de +-75 ms): el vibrato se cancela y los cambios de nota quedan.
        const int len = e - k;
        std::vector<float> sm(static_cast<size_t>(len), 0.0f);
        for (int i = 0; i < len; ++i) {
            double acc = 0.0;
            int cnt = 0;
            for (int j = std::max(0, i - 15); j <= std::min(len - 1, i + 15); ++j, ++cnt) acc += s[size_t(j)];
            sm[size_t(i)] = float(acc / cnt);
        }
        std::vector<Note> run;
        int start = k;
        auto refOf = [&](int a0, int b0) {  // mediana de la nota en curso (hasta 1 s atras)
            tmp.clear();
            for (int j = std::max(a0, b0 - 200); j < b0; ++j) tmp.push_back(sm[size_t(j - k)]);
            return medianOf(tmp);
        };
        for (int i = k + 1; i < e; ++i) {
            if (i - start < 2) continue;
            const float ref = refOf(start, i);
            int c = 0;
            int sign = 0;
            for (int j = i; j < std::min(e, i + kConfirm); ++j) {
                const float dv = sm[size_t(j - k)] - ref;
                const int sg = dv > kSplit ? 1 : (dv < -kSplit ? -1 : 0);
                if (sg == 0 || (sign != 0 && sg != sign)) break;
                sign = sg;
                ++c;
            }
            if (c == kConfirm) {
                // Limite exacto: el mayor salto de la curva poco suavizada cerca de ahi.
                int best = i;
                float bestJump = -1.0f;
                for (int j = std::max(start + 2, i - 15); j <= std::min(e - 1, i + 20); ++j) {
                    const float jump = std::fabs(s[size_t(j - k)] - s[size_t(j - 1 - k)]);
                    if (jump > bestJump) {
                        bestJump = jump;
                        best = j;
                    }
                }
                run.push_back(Note{start, best - 1, 0.0f, 0.0f});
                start = best;
                i = std::max(i, best);
            }
        }
        run.push_back(Note{start, e - 1, 0.0f, 0.0f});
        auto centerOf = [&](const Note& nt) {
            tmp.clear();
            for (int j = nt.first; j <= nt.last; ++j) tmp.push_back(m[size_t(j)]);
            return medianOf(tmp);
        };
        for (auto& nt : run) nt.center = centerOf(nt);
        // Notas demasiado cortas: se unen a la vecina de altura mas parecida.
        bool merged = true;
        while (merged && run.size() > 1) {
            merged = false;
            for (size_t i = 0; i < run.size(); ++i) {
                if (run[i].frames() >= kMinFrames) continue;
                size_t into;
                if (i == 0)
                    into = 1;
                else if (i + 1 == run.size())
                    into = i - 1;
                else
                    into = std::fabs(run[i - 1].center - run[i].center) <= std::fabs(run[i + 1].center - run[i].center)
                               ? i - 1
                               : i + 1;
                Note& d = run[into];
                d.first = std::min(d.first, run[i].first);
                d.last = std::max(d.last, run[i].last);
                d.center = centerOf(d);
                run.erase(run.begin() + long(i));
                merged = true;
                break;
            }
        }
        for (auto& nt : run) {
            nt.target = nt.center;
            out.push_back(nt);
        }
        k = e;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Escalas y tonalidad
// ---------------------------------------------------------------------------
const char* scaleName(Scale s) {
    switch (s) {
        case Scale::Chromatic: return "Cromática";
        case Scale::Major: return "Mayor";
        case Scale::Minor: return "Menor";
        case Scale::HarmonicMinor: return "Menor armónica";
        case Scale::MajorPentatonic: return "Pentatónica mayor";
        case Scale::MinorPentatonic: return "Pentatónica menor";
        default: return "";
    }
}

uint16_t scaleMask(Scale s, int key) {
    static const std::array<std::vector<int>, size_t(Scale::Count)> iv = {{
        {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11},
        {0, 2, 4, 5, 7, 9, 11},
        {0, 2, 3, 5, 7, 8, 10},
        {0, 2, 3, 5, 7, 8, 11},
        {0, 2, 4, 7, 9},
        {0, 3, 5, 7, 10},
    }};
    if (int(s) < 0 || s >= Scale::Count) return 0;
    uint16_t mask = 0;
    const int k = ((key % 12) + 12) % 12;
    for (int i : iv[size_t(s)]) mask |= uint16_t(1u << ((i + k) % 12));
    return mask;
}

float nearestInScale(float midi, int key, Scale s) {
    const uint16_t mask = scaleMask(s, key);
    const int r = int(std::lround(midi));
    if (mask == 0) return float(r);
    auto in = [&](int v) { return (mask >> (((v % 12) + 12) % 12)) & 1u; };
    for (int d = 0; d <= 6; ++d) {
        const int a = r - d, b = r + d;
        const bool ia = in(a), ib = in(b);
        if (ia && ib) return std::fabs(float(a) - midi) <= std::fabs(float(b) - midi) ? float(a) : float(b);
        if (ia) return float(a);
        if (ib) return float(b);
    }
    return float(r);
}

const char* pitchClassName(int pc) {
    static const char* names[12] = {"Do", "Do#", "Re", "Re#", "Mi", "Fa", "Fa#", "Sol", "Sol#", "La", "La#", "Si"};
    return names[((pc % 12) + 12) % 12];
}

std::string noteName(float midi) {
    const int r = int(std::lround(midi));
    const int oct = (r >= 0 ? r / 12 : (r - 11) / 12) - 1;
    return std::string(pitchClassName(r)) + std::to_string(oct);
}

std::string keyName(int key, Scale s) {
    std::string n = pitchClassName(key);
    switch (s) {
        case Scale::Major: return n + " mayor";
        case Scale::Minor: return n + " menor";
        case Scale::HarmonicMinor: return n + " menor armónica";
        case Scale::MajorPentatonic: return n + " pentatónica mayor";
        case Scale::MinorPentatonic: return n + " pentatónica menor";
        default: return n + " (cromatica)";
    }
}

bool parseKey(const std::string& text, int& key, Scale& scale) {
    std::string s;
    for (unsigned char c : text) s += char(std::tolower(c));
    // "♯" (UTF-8 E2 99 AF) y "♭" (E2 99 AD)
    auto replaceAll = [&](const std::string& a, const std::string& b) {
        for (size_t p = s.find(a); p != std::string::npos; p = s.find(a, p + b.size())) s.replace(p, a.size(), b);
    };
    replaceAll("\xE2\x99\xAF", "#");
    replaceAll("\xE2\x99\xAD", "b");
    size_t i = s.find_first_not_of(" \t");
    if (i == std::string::npos) return false;
    struct Nm {
        const char* t;
        int pc;
    };
    static const Nm names[] = {{"sol", 7}, {"do", 0}, {"re", 2}, {"mi", 4}, {"fa", 5}, {"la", 9}, {"si", 11},
                               {"c", 0},   {"d", 2},  {"e", 4},  {"f", 5},  {"g", 7},  {"a", 9},  {"b", 11}};
    int pc = -1;
    for (const Nm& nm : names) {
        const size_t L = std::char_traits<char>::length(nm.t);
        if (s.compare(i, L, nm.t) == 0) {
            pc = nm.pc;
            i += L;
            break;
        }
    }
    if (pc < 0) return false;
    while (i < s.size() && s[i] == ' ') ++i;
    if (i < s.size() && s[i] == '#') {
        ++pc;
        ++i;
    } else if (i < s.size() && s[i] == 'b' && (i + 1 >= s.size() || s[i + 1] == ' ' || s[i + 1] == 'm')) {
        --pc;
        ++i;
    } else if (s.compare(i, 5, "bemol") == 0) {
        --pc;
        i += 5;
    } else if (s.compare(i, 8, "sostenid") == 0) {
        ++pc;
        i += 8;
        while (i < s.size() && std::isalpha((unsigned char)s[i])) ++i;
    }
    std::string rest = s.substr(i);
    rest.erase(0, rest.find_first_not_of(" "));
    bool minor = false;
    if (rest.rfind("men", 0) == 0 || rest.rfind("min", 0) == 0 || rest == "m" || rest.rfind("m ", 0) == 0) minor = true;
    key = ((pc % 12) + 12) % 12;
    scale = minor ? Scale::Minor : Scale::Major;
    return true;
}

KeyGuess detectKey(const Track& t, const std::vector<Note>& notes) {
    KeyGuess g;
    std::array<double, 12> h{};
    double total = 0.0;
    for (const Note& n : notes) {
        const int pc = ((int(std::lround(n.center)) % 12) + 12) % 12;
        h[size_t(pc)] += n.frames();
        total += n.frames();
    }
    int distinct = 0;
    for (double v : h) distinct += v > 0.0 ? 1 : 0;
    if (total < 100.0 || distinct < 3) return g;
    static const double maj[12] = {6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88};
    static const double mnr[12] = {6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17};
    auto corr = [&](const double* prof, int key) {
        double mx = 0, my = 0;
        for (int i = 0; i < 12; ++i) {
            mx += h[size_t(i)];
            my += prof[(i - key + 12) % 12];
        }
        mx /= 12;
        my /= 12;
        double sxy = 0, sxx = 0, syy = 0;
        for (int i = 0; i < 12; ++i) {
            const double a = h[size_t(i)] - mx, b = prof[(i - key + 12) % 12] - my;
            sxy += a * b;
            sxx += a * a;
            syy += b * b;
        }
        return (sxx > 0 && syy > 0) ? sxy / std::sqrt(sxx * syy) : 0.0;
    };
    // Dos tonalidades vecinas se parecen mucho por el perfil. Lo que se canta fuera de la escala las separa: cuenta en contra.
    const auto outside = [&](Scale s, int key) {
        const uint16_t mask = uint16_t(scaleMask(s, key) | (s == Scale::Minor ? 1u << ((key + 11) % 12) : 0u));   // la sensible del menor es suya
        double out = 0;
        for (int i = 0; i < 12; ++i)
            if (!(mask >> i & 1)) out += h[size_t(i)] / total;
        return out;
    };
    double best = -9.0;
    for (int k = 0; k < 12; ++k)
        for (const Scale s : {Scale::Major, Scale::Minor}) {
            const double like = corr(s == Scale::Major ? maj : mnr, k), v = like - 1.5 * outside(s, k);
            if (v > best) best = v, g.key = k, g.scale = s, g.score = float(like);
        }
    g.ok = true;
    return g;
}

void snapNotes(std::vector<Note>& notes, int key, Scale s) {
    for (Note& n : notes) n.target = nearestInScale(n.center, key, s);
}

// ---------------------------------------------------------------------------
// Curva de correccion
// ---------------------------------------------------------------------------
std::vector<float> correctionCurve(const Track& t, const std::vector<Note>& notes, const Correction& c) {
    const int n = int(t.size());
    std::vector<float> shift(size_t(n), 0.0f);
    if (n == 0 || notes.empty()) return shift;
    const float amount = std::clamp(c.amount, 0.0f, 1.0f);
    const float flatten = std::clamp(c.flatten, 0.0f, 1.0f);
    // Desplazamiento de cada nota, en escalon, interpolado entre notas.
    std::vector<float> off(size_t(n), 0.0f);
    std::vector<int> owner(size_t(n), -1);
    for (size_t i = 0; i < notes.size(); ++i) {
        const Note& nt = notes[i];
        const float o = (nt.target - nt.center) * amount;
        for (int k = std::max(0, nt.first); k <= std::min(n - 1, nt.last); ++k) {
            off[size_t(k)] = o;
            owner[size_t(k)] = int(i);
        }
    }
    {
        int prevEnd = -1;
        float prevOff = (notes.front().target - notes.front().center) * amount;
        for (size_t i = 0; i <= notes.size(); ++i) {
            const int a = prevEnd + 1;
            const int b = i < notes.size() ? std::max(0, notes[i].first) : n;
            const float nextOff = i < notes.size() ? (notes[i].target - notes[i].center) * amount : prevOff;
            for (int k = a; k < std::min(b, n); ++k) {
                if (owner[size_t(k)] >= 0) continue;
                if (prevEnd < 0)
                    off[size_t(k)] = nextOff;
                else if (i == notes.size())
                    off[size_t(k)] = prevOff;
                else
                    off[size_t(k)] = prevOff + (nextOff - prevOff) * float(k - prevEnd) / float(b - prevEnd);
            }
            if (i < notes.size()) {
                prevEnd = std::min(n - 1, notes[i].last);
                prevOff = nextOff;
            }
        }
    }
    // Suavizado sin desfase (ida y vuelta) del cambio entre notas.
    if (c.transitionMs > 0.0f) {
        const double hopS = double(t.hop) / t.sampleRate;
        const float a = float(1.0 - std::exp(-hopS / (c.transitionMs * 0.001)));
        float y = off[0];
        for (int k = 0; k < n; ++k) off[size_t(k)] = y += (off[size_t(k)] - y) * a;
        y = off[size_t(n - 1)];
        for (int k = n - 1; k >= 0; --k) off[size_t(k)] = y += (off[size_t(k)] - y) * a;
    }
    for (int k = 0; k < n; ++k) {
        if (!t.voiced(size_t(k))) continue;
        float s = off[size_t(k)];
        if (owner[size_t(k)] >= 0) s -= flatten * (t.midi[size_t(k)] - notes[size_t(owner[size_t(k)])].center);
        shift[size_t(k)] = std::clamp(s, -12.0f, 12.0f);
    }
    return shift;
}

}  // namespace surge::pitch
