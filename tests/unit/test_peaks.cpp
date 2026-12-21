#include <random>

#include "dsp/analysis/peak_cache.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

TEST(cache_de_picos_coincide_con_fuerza_bruta) {
    auto b = sine(2, 200003, 48000, 97.0, 0.9f);
    std::mt19937 rng(42);
    for (auto& ch : b->channels)
        for (auto& x : ch) x += float(rng() % 1000) / 100000.0f;
    PeakCache pc(b);
    CHECK(pc.numLevels() > 3);
    std::uniform_int_distribution<int64_t> d(0, b->frames - 1);
    for (int k = 0; k < 300; ++k) {
        int64_t a = d(rng), e = d(rng);
        if (a > e) std::swap(a, e);
        if (e == a) continue;
        float mn, mx;
        pc.range(k % 2, a, e, mn, mx);
        float bmn = 10, bmx = -10;
        for (int64_t i = a; i < e; ++i) {
            bmn = std::min(bmn, b->channels[size_t(k % 2)][size_t(i)]);
            bmx = std::max(bmx, b->channels[size_t(k % 2)][size_t(i)]);
        }
        // El cache puede incluir muestras de los bins de los bordes: nunca menos extremo.
        CHECK(mn <= bmn + 1e-7f);
        CHECK(mx >= bmx - 1e-7f);
    }
    float mn, mx;
    pc.range(0, 1000, 1001, mn, mx);
    CHECK(mn == b->channels[0][1000] && mx == b->channels[0][1000]);
}
