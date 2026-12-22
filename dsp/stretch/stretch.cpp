#include "dsp/stretch/stretch.h"

#include <algorithm>
#include <cmath>

#include "dsp/util/fft.h"

namespace surge::stretch {

// Una etapa del trabajo: recibe el audio entero, avanza a pasos y entrega el audio entero.
struct Stretcher::Stage {
    virtual ~Stage() = default;
    virtual void begin(Channels in) = 0;
    virtual bool step() = 0;  // false = terminada
    virtual float progress() const = 0;
    virtual Channels finish() = 0;
};

namespace {

using cf = std::complex<float>;
constexpr double kPi = 3.14159265358979323846;

std::vector<float> hann(int n) {
    std::vector<float> w(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) w[size_t(i)] = float(0.5 - 0.5 * std::cos(2 * kPi * i / n));
    return w;
}

// ---------------------------------------------------------------------------
// Ritmo: vocoder de fase
// ---------------------------------------------------------------------------

class PhaseVocoder : public Stretcher::Stage {
public:
    PhaseVocoder(int sr, int64_t outFrames, std::vector<int64_t> transients)
        : sr_(sr),
          out_(outFrames),
          hits_(std::move(transients)),
          n_(sr > 70000 ? 8192 : 4096),
          hop_(n_ / 4),
          fft_(n_),
          window_(hann(n_)) {}

    void begin(Channels in) override {
        in_ = std::move(in);
        const size_t bins = size_t(n_ / 2) + 1;
        y_.assign(in_.size(), std::vector<float>(static_cast<size_t>(out_), 0.0f));
        weight_.assign(static_cast<size_t>(out_), 0.0f);
        now_.assign(in_.size(), std::vector<cf>(bins));
        before_ = lastOut_ = now_;
        power_.resize(bins);
        z_.resize(static_cast<size_t>(n_));
        for (auto* m : {&maskIn_, &maskOut_, &lastMask_}) m->assign(static_cast<size_t>(n_), 1.0f);
        fade_.resize(size_t(std::max(1, sr_ / 500)));  // 2 ms, de potencia constante
        for (size_t i = 0; i < fade_.size(); ++i)
            fade_[i] = float(std::sin(kPi / 2 * (double(i) + 0.5) / double(fade_.size())));
        cutAtHits();
    }

    // Una ventana. Las de cada tramo (de golpe a golpe) van de un extremo al otro, con la primera y la ultima centradas
    // justo en los golpes, y no oyen ni escriben nada del tramo vecino: asi un golpe nunca se adelanta ni se ablanda.
    bool step() override {
        if (segment_ + 1 >= cuts_.size()) return false;
        const Cut a = cuts_[segment_], b = cuts_[segment_ + 1];
        const int64_t length = b.out - a.out, count = std::max<int64_t>(1, (length + hop_ - 1) / hop_);
        const int64_t outCenter = a.out + length * frame_ / count, inCenter = inputAt(a, b, outCenter);
        const bool first = segment_ == 0 && frame_ == 0;
        std::swap(maskIn_, lastMask_);
        mask(maskIn_, inCenter - n_ / 2, a.in, b.in);
        mask(maskOut_, outCenter - n_ / 2, a.out, b.out);
        for (size_t c = 0; c < in_.size(); ++c) analyze(c, inCenter, first ? 0 : outCenter - lastCenter_);
        if (!first) lockPhases(frame_ == 0);
        for (size_t c = 0; c < in_.size(); ++c) lastOut_[c] = now_[c];
        for (size_t c = 0; c < in_.size(); c += 2) synthesize(c, outCenter - n_ / 2);
        lastCenter_ = outCenter;
        if (++frame_ > count) {
            frame_ = 0;
            ++segment_;
        }
        return true;
    }

    float progress() const override { return float(double(lastCenter_) / double(std::max<int64_t>(1, out_))); }

    Channels finish() override {
        for (auto& y : y_)
            for (size_t i = 0; i < y.size(); ++i) y[i] /= std::max(weight_[i], 0.05f);
        return std::move(y_);
    }

private:
    struct Cut {
        int64_t out, in;
    };

    void cutAtHits() {
        const int64_t frames = int64_t(in_[0].size()), apart = sr_ / 100;  // al menos 10 ms entre cortes
        cuts_ = {{0, 0}};
        for (int64_t t : hits_) {
            const int64_t at = std::llround(double(t) * double(out_) / double(frames));
            if (t < cuts_.back().in + apart || at < cuts_.back().out + apart) continue;
            if (t + apart > frames || at + apart > out_) break;
            cuts_.push_back({at, t});
        }
        cuts_.push_back({out_, frames});
    }

    // Tras cada golpe, 30 ms a velocidad 1 (el ataque sale calcado) y el resto del tramo a la que haga falta.
    int64_t inputAt(Cut a, Cut b, int64_t out) const {
        const double length = double(b.out - a.out), source = double(b.in - a.in), u = double(out - a.out);
        const double keep = segment_ == 0 ? 0 : std::min({0.030 * sr_, 0.4 * length, 0.4 * source});
        if (u <= keep) return a.in + std::llround(u);
        return a.in + std::llround(keep + (u - keep) / (length - keep) * (source - keep));
    }

    // Lo que esta ventana puede oir o escribir: su tramo, con el relevo entre 3 y 1 ms antes de cada golpe.
    void mask(std::vector<float>& m, int64_t start, int64_t from, int64_t to) const {
        const int64_t length = int64_t(fade_.size()), before = sr_ * 3 / 1000;
        std::fill(m.begin(), m.end(), 1.0f);
        if (segment_ > 0)
            for (int64_t i = 0; i < std::min<int64_t>(n_, from - before + length - start); ++i) {
                const int64_t k = start + i - (from - before);
                m[size_t(i)] = k < 0 ? 0.0f : fade_[size_t(k)];
            }
        if (segment_ + 2 < cuts_.size())
            for (int64_t i = std::max<int64_t>(0, to - before - start); i < n_; ++i) {
                const int64_t k = start + i - (to - before);
                m[size_t(i)] *= k >= length ? 0.0f : fade_[size_t(length - 1 - k)];
            }
    }

    // Espectro de esta ventana y, con la forma de la ventana anterior, el del original justo un salto antes: los dos
    // con una sola FFT.
    void analyze(size_t c, int64_t center, int64_t hop) {
        const std::vector<float>& x = in_[c];
        const int64_t frames = int64_t(x.size()), a = center - n_ / 2;
        auto at = [&](int64_t k) { return k >= 0 && k < frames ? x[size_t(k)] : 0.0f; };
        for (int i = 0; i < n_; ++i) {
            const size_t q = size_t(i);
            z_[q] = cf(at(a + i) * maskIn_[q], at(a + i - hop) * lastMask_[q]) * window_[q];
        }
        fft_.forward(z_.data());
        for (int k = 0; k <= n_ / 2; ++k) {
            const cf p = z_[size_t(k)], q = std::conj(z_[size_t((n_ - k) & (n_ - 1))]);
            now_[c][size_t(k)] = (p + q) * 0.5f;
            const cf d = (p - q) * 0.5f;
            before_[c][size_t(k)] = cf(d.imag(), -d.real());
        }
    }

    // En cada pico, la fase nueva es la que tenia la salida mas lo que ha avanzado el original en un salto. Como las
    // dos ventanas del original distan justo un salto, la rotacion es salida_anterior / original_anterior: sin
    // trigonometria. Toda la zona del pico gira con el, en todos los canales, asi no se desarma ni el timbre ni el
    // estereo. En un golpe, las zonas que suben de nivel 6 dB o mas vuelven a la fase del original (el ataque sale
    // calcado) y las demas, como un bajo o un acorde que ya sonaban, siguen sin salto.
    void lockPhases(bool hit) {
        const int top = n_ / 2;
        for (int k = 0; k <= top; ++k) {
            float p = 0;
            for (const auto& x : now_) p += std::norm(x[size_t(k)]);
            power_[size_t(k)] = p;
        }
        peaks_.clear();
        for (int k = 2; k < top - 2; ++k) {
            const float p = power_[size_t(k)];
            if (p > power_[size_t(k - 1)] && p >= power_[size_t(k + 1)] && p > power_[size_t(k - 2)] &&
                p >= power_[size_t(k + 2)])
                peaks_.push_back(k);
        }
        if (peaks_.empty()) peaks_.push_back(1);
        int from = 0;
        for (size_t i = 0; i < peaks_.size(); ++i) {
            const size_t k = size_t(peaks_[i]);
            const int to = i + 1 < peaks_.size() ? (peaks_[i] + peaks_[i + 1]) / 2 : top;
            float old = 0, fresh = 0;
            if (hit)
                for (int j = from; j <= to; ++j) {
                    fresh += power_[size_t(j)];
                    for (const auto& x : before_) old += std::norm(x[size_t(j)]);
                }
            if (!hit || fresh < 4 * old) {
                size_t loud = 0;
                for (size_t c = 1; c < now_.size(); ++c)
                    if (std::norm(now_[c][k]) > std::norm(now_[loud][k])) loud = c;
                const cf a = lastOut_[loud][k], b = before_[loud][k];
                const float re = a.real() * b.real() + a.imag() * b.imag(),
                            im = a.imag() * b.real() - a.real() * b.imag();
                const float m = std::sqrt(re * re + im * im);
                const float cr = m > 0 ? re / m : 1.0f, sr = m > 0 ? im / m : 0.0f;
                for (auto& x : now_)
                    for (int j = from; j <= to; ++j) {
                        const cf v = x[size_t(j)];
                        x[size_t(j)] = cf(v.real() * cr - v.imag() * sr, v.real() * sr + v.imag() * cr);
                    }
            }
            from = to + 1;
        }
    }

    // Dos canales con una sola FFT inversa (uno sale en la parte real y otro en la imaginaria).
    void synthesize(size_t c, int64_t start) {
        const std::vector<cf>& a = now_[c];
        const bool pair = c + 1 < now_.size();
        const std::vector<cf>& b = pair ? now_[c + 1] : a;
        const int top = n_ / 2;
        for (int k = 1; k < top; ++k) {
            const cf l = a[size_t(k)], r = pair ? b[size_t(k)] : cf(0, 0);
            z_[size_t(k)] = cf(l.real() - r.imag(), l.imag() + r.real());
            z_[size_t(n_ - k)] = cf(l.real() + r.imag(), r.real() - l.imag());
        }
        z_[0] = cf(a[0].real(), pair ? b[0].real() : 0.0f);
        z_[size_t(top)] = cf(a[size_t(top)].real(), pair ? b[size_t(top)].real() : 0.0f);
        fft_.inverse(z_.data());
        for (int64_t i = std::max<int64_t>(0, -start); i < std::min<int64_t>(n_, out_ - start); ++i) {
            const size_t q = size_t(i), t = size_t(start + i);
            const float g = window_[q] * maskOut_[q];
            y_[c][t] += z_[q].real() * g / float(n_);
            if (pair) y_[c + 1][t] += z_[q].imag() * g / float(n_);
            if (c == 0) weight_[t] += g * window_[q] * maskIn_[q];
        }
    }

    int sr_;
    int64_t out_;
    std::vector<int64_t> hits_;
    int n_, hop_;
    dsp::Fft fft_;
    std::vector<float> window_, fade_, maskIn_, maskOut_, lastMask_, power_, weight_;
    Channels in_, y_;
    std::vector<Cut> cuts_;
    std::vector<std::vector<cf>> now_, before_, lastOut_;
    std::vector<cf> z_;
    std::vector<int> peaks_;
    size_t segment_ = 0;
    int64_t frame_ = 0, lastCenter_ = 0;
};

// ---------------------------------------------------------------------------
// Voz: WSOLA
// ---------------------------------------------------------------------------

class Wsola : public Stretcher::Stage {
public:
    Wsola(int sr, int64_t outFrames)
        : out_(outFrames), len_(int(0.030 * sr) & ~1), tolerance_(int(0.010 * sr)), window_(hann(len_)) {}

    void begin(Channels in) override {
        in_ = std::move(in);
        y_.assign(in_.size(), std::vector<float>(static_cast<size_t>(out_), 0.0f));
        mono_.assign(in_[0].size(), 0.0f);
        for (const auto& c : in_)
            for (size_t i = 0; i < c.size(); ++i) mono_[i] += c[i] / float(in_.size());
        ratio_ = double(out_) / double(in_[0].size());
    }

    bool step() override {
        const int hop = len_ / 2;
        if (pos_ >= out_ + hop) return false;
        const int64_t target = std::llround(double(pos_) / ratio_) - hop, frames = int64_t(mono_.size());
        const int64_t best = pos_ == 0 ? target : bestJoin(target);
        for (size_t c = 0; c < in_.size(); ++c)
            for (int i = 0; i < len_; ++i) {
                const int64_t t = pos_ - hop + i, k = best + i;
                if (t >= 0 && t < out_ && k >= 0 && k < frames)
                    y_[c][size_t(t)] += in_[c][size_t(k)] * window_[size_t(i)];
            }
        previous_ = best;
        pos_ += hop;
        return true;
    }

    float progress() const override {
        return float(std::clamp(double(pos_) / double(std::max<int64_t>(1, out_)), 0.0, 1.0));
    }
    Channels finish() override { return std::move(y_); }

private:
    // El trozo (a +-10 ms del que tocaria) que mejor continua lo que ya ha sonado: correlacion normalizada con su
    // continuacion natural, con una pequena preferencia por no apartarse del sitio.
    int64_t bestJoin(int64_t target) const {
        const int64_t natural = previous_ + len_ / 2, frames = int64_t(mono_.size());
        auto at = [&](int64_t k) { return k >= 0 && k < frames ? mono_[size_t(k)] : 0.0f; };
        auto score = [&](int64_t c, int stride) {
            double xy = 0, xx = 1e-9, yy = 1e-9;
            for (int i = 0; i < len_; i += stride) {
                const double a = at(natural + i), b = at(c + i);
                xy += a * b;
                xx += a * a;
                yy += b * b;
            }
            return xy / std::sqrt(xx * yy) - 0.02 * std::fabs(double(c - target)) / tolerance_;
        };
        auto search = [&](int64_t from, int64_t to, int64_t stride, int sampleStride) {
            int64_t best = from;
            double top = -1e30;
            for (int64_t c = from; c <= to; c += stride)
                if (const double s = score(c, sampleStride); s > top) {
                    top = s;
                    best = c;
                }
            return best;
        };
        const int64_t coarse = search(target - tolerance_, target + tolerance_, 6, 4);
        return search(coarse - 6, coarse + 6, 1, 2);
    }

    int64_t out_;
    int len_, tolerance_;
    std::vector<float> window_, mono_;
    Channels in_, y_;
    double ratio_ = 1;
    int64_t pos_ = 0, previous_ = 0;
};

// ---------------------------------------------------------------------------
// Cinta (y segunda mitad del cambio de tono): remuestreo de banda limitada
// ---------------------------------------------------------------------------

class Resampler : public Stretcher::Stage {
public:
    explicit Resampler(int64_t outFrames) : out_(outFrames) {}

    void begin(Channels in) override {
        in_ = std::move(in);
        y_.assign(in_.size(), std::vector<float>(static_cast<size_t>(out_), 0.0f));
        step_ = double(in_[0].size()) / double(std::max<int64_t>(1, out_));
        // Seno cardinal con ventana de Kaiser (beta 9), 24 cruces por cero a cada lado, corte al 97 % de la banda.
        const double cutoff = std::min(1.0, 1.0 / step_) * 0.97;
        half_ = int(std::ceil(24 / cutoff));
        table_.resize(size_t(half_ + 1) * kSteps + 1);
        for (size_t i = 0; i < table_.size(); ++i) {
            const double u = double(i) / kSteps, a = kPi * cutoff * u, r = u / half_;
            const double w = r < 1 ? bessel(9.0 * std::sqrt(1 - r * r)) / bessel(9.0) : 0;
            table_[i] = float(cutoff * (a < 1e-9 ? 1.0 : std::sin(a) / a) * w);
        }
    }

    bool step() override {
        if (pos_ >= out_) return false;
        const int64_t end = std::min(out_, pos_ + 1024), frames = int64_t(in_[0].size());
        for (; pos_ < end; ++pos_) {
            const double p = double(pos_) * step_;
            const int64_t c = int64_t(p), first = std::max<int64_t>(0, c - half_ + 1),
                          last = std::min(frames - 1, c + half_);
            double sum[2] = {0, 0};
            for (size_t ch = 0; ch < in_.size(); ch += 2) {
                const float* a = in_[ch].data();
                const float* b = ch + 1 < in_.size() ? in_[ch + 1].data() : nullptr;
                sum[0] = sum[1] = 0;
                for (int64_t i = first; i <= last; ++i) {
                    const double u = std::fabs(p - double(i)) * kSteps;
                    const size_t q = size_t(u);
                    const float g = table_[q] + (table_[q + 1] - table_[q]) * float(u - double(q));
                    sum[0] += a[i] * g;
                    if (b) sum[1] += b[i] * g;
                }
                y_[ch][size_t(pos_)] = float(sum[0]);
                if (b) y_[ch + 1][size_t(pos_)] = float(sum[1]);
            }
        }
        return true;
    }

    float progress() const override { return float(double(pos_) / double(std::max<int64_t>(1, out_))); }
    Channels finish() override { return std::move(y_); }

private:
    static constexpr int kSteps = 512;
    static double bessel(double x) {  // Bessel modificada de orden 0
        double sum = 1, term = 1;
        for (int k = 1; k < 30; ++k) {
            term *= (x / (2 * k)) * (x / (2 * k));
            sum += term;
        }
        return sum;
    }
    int64_t out_, pos_ = 0;
    int half_ = 24;
    double step_ = 1;
    std::vector<float> table_;
    Channels in_, y_;
};

}  // namespace

Stretcher::Stretcher(Channels input, int sampleRate, Params p) : audio_(std::move(input)) {
    if (audio_.empty() || audio_[0].empty() || sampleRate <= 0) return;
    const double ratio = std::clamp(p.ratio, kMinRatio, kMaxRatio), frames = double(audio_[0].size());
    outFrames_ = std::max<int64_t>(1, std::llround(frames * ratio));
    if (p.mode == Mode::Tape) {
        if (outFrames_ != int64_t(audio_[0].size())) stages_.push_back(std::make_unique<Resampler>(outFrames_));
    } else {
        // Subir el tono = estirar ese tanto de mas y remuestrear hasta la duracion pedida.
        const double pitch = std::pow(2.0, std::clamp(p.semitones, -24.0, 24.0) / 12);
        const int64_t middle = std::max<int64_t>(1, std::llround(frames * ratio * pitch));
        if (middle != int64_t(audio_[0].size())) {
            if (p.mode == Mode::Rhythm)
                stages_.push_back(std::make_unique<PhaseVocoder>(sampleRate, middle, std::move(p.transients)));
            else
                stages_.push_back(std::make_unique<Wsola>(sampleRate, middle));
        }
        if (middle != outFrames_) stages_.push_back(std::make_unique<Resampler>(outFrames_));
    }
    if (!stages_.empty()) stages_[0]->begin(std::move(audio_));
}

Stretcher::~Stretcher() = default;
Stretcher::Stretcher(Stretcher&&) noexcept = default;
Stretcher& Stretcher::operator=(Stretcher&&) noexcept = default;

bool Stretcher::step() {
    if (current_ >= stages_.size()) return false;
    if (stages_[current_]->step()) return true;
    audio_ = stages_[current_]->finish();
    stages_[current_].reset();
    if (++current_ >= stages_.size()) return false;
    stages_[current_]->begin(std::move(audio_));
    return true;
}

float Stretcher::progress() const {
    if (current_ >= stages_.size()) return 1.0f;
    return (float(current_) + stages_[current_]->progress()) / float(stages_.size());
}

Channels Stretcher::take() {
    return current_ >= stages_.size() ? std::move(audio_) : Channels{};
}

Channels process(Channels input, int sampleRate, const Params& params, const Progress& progress) {
    Stretcher s(std::move(input), sampleRate, params);
    for (int i = 0; s.step(); ++i)
        if (progress && (i & 31) == 0 && !progress(s.progress())) return {};
    return s.take();
}

}  // namespace surge::stretch
