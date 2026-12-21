// Pruebas del alojamiento de plugins VST3 con el plugin de prueba propio
// (tests/vst3_test_plugin): ganancia 0..2 veces y latencia fija de 64 muestras.
//
// Ademas, si la variable de entorno SURGE_VST3_EXTRA lista paquetes .vst3 (separados
// por ';'), vst3_plugins_externos los carga y procesa audio con ellos. Sin la variable,
// esa prueba no comprueba nada y lo dice en la salida.

#include <cstdlib>
#include <cstring>
#include <fstream>

#include "engine/rendering/render_graph.h"
#include "engine/rendering/renderer.h"
#include "services/plugins/plugin_fx.h"
#include "services/plugins/vst3_host.h"
#include "services/projects/project_io.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {

constexpr int kSr = 48000;
constexpr int kLat = 64;
const char* kBundle = SURGE_TEST_VST3;

std::unique_ptr<vst3::Plugin> loadTest(std::string& err, int block = 512) {
    return vst3::Plugin::load(kBundle, "", kSr, block, err);
}

std::vector<float> ramp(int n) {
    std::vector<float> v(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) v[size_t(i)] = 0.001f * float(i % 1000) - 0.5f;
    return v;
}

}  // namespace

TEST(vst3_carga_el_plugin_de_prueba) {
    CHECK(vst3::available());
    std::string err;
    auto p = loadTest(err);
    CHECK(p != nullptr);
    if (!p) {
        std::printf("  error: %s\n", err.c_str());
        return;
    }
    CHECK(p->info().name == "SURGE Prueba Ganancia");
    CHECK(p->info().vendor == "RICJURAM STUDIOS (prueba)");
    CHECK(p->info().subCategories == "Fx|Tools");
    CHECK(p->info().uid.size() == 32);
    CHECK(!p->info().instrument);
    CHECK(p->inputChannels() == 2 && p->outputChannels() == 2);
    CHECK(p->latency() == kLat);
    CHECK(p->tailSamples() == kLat);
    CHECK(p->params().size() == 1);
    if (p->params().size() == 1) {
        const vst3::ParamInfo& pi = p->params()[0];
        CHECK(pi.title == "Ganancia");
        CHECK(pi.units == "dB");
        CHECK_NEAR(pi.defaultValue, 0.5, 1e-9);
        CHECK(p->paramText(pi.id, 0.5) == "0.0 dB");
        CHECK(p->paramText(pi.id, 0.25) == "-6.0 dB");
    }
    // Cargar por id o por nombre da la misma clase.
    auto byId = vst3::Plugin::load(kBundle, p->info().uid, kSr, 512, err);
    auto byName = vst3::Plugin::load(kBundle, "SURGE Prueba Ganancia", kSr, 512, err);
    CHECK(byId && byName);
    auto none = vst3::Plugin::load(kBundle, "00000000000000000000000000000000", kSr, 512, err);
    CHECK(!none);
    CHECK(err.find("clase") != std::string::npos);
}

TEST(vst3_procesa_audio_con_latencia_y_parametros) {
    std::string err;
    auto p = loadTest(err, 256);
    CHECK(p != nullptr);
    if (!p) return;
    const int n = 2000;  // mayor que el bloque maximo: se trocea
    std::vector<float> in = ramp(n), L = in, R(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) R[size_t(i)] = -in[size_t(i)];
    p->process(L.data(), R.data(), n, 120.0);
    bool ok = true;
    for (int i = 0; i < n; ++i) {
        const float want = i < kLat ? 0.0f : in[size_t(i - kLat)];
        ok = ok && std::fabs(L[size_t(i)] - want) < 1e-6f && std::fabs(R[size_t(i)] + want) < 1e-6f;
    }
    CHECK(ok);
    // Ganancia 0,25 (x0,5): se aplica en el siguiente bloque a traves de IParameterChanges.
    const uint32_t id = p->params()[0].id;
    p->setParam(id, 0.25);
    CHECK_NEAR(p->paramValue(id), 0.25, 1e-6);
    std::vector<float> c(512, 0.8f), d(512, 0.8f);
    p->process(c.data(), d.data(), 512, 120.0);
    CHECK_NEAR(c[511], 0.4f, 1e-6);
    CHECK_NEAR(d[511], 0.4f, 1e-6);
    // reset() vacia la linea de retardo del plugin? (setProcessing no obliga a hacerlo): solo no debe fallar.
    p->reset();
    p->process(c.data(), d.data(), 512, 120.0);
    CHECK(std::isfinite(c[0]));
}

TEST(vst3_estado_ida_y_vuelta) {
    std::string err;
    auto a = loadTest(err);
    CHECK(a != nullptr);
    if (!a) return;
    const uint32_t id = a->params()[0].id;
    a->setParam(id, 0.8);
    std::vector<float> x(64, 0.0f), y(64, 0.0f);
    a->process(x.data(), y.data(), 64, 120.0);  // el procesador recibe el cambio
    std::string state;
    CHECK(a->getState(state));
    std::string comp, ctrl;
    std::vector<std::pair<uint32_t, double>> vals;
    CHECK(vst3::splitState(state, comp, ctrl, &vals));
    CHECK(comp.size() == 4);
    CHECK(vals.size() == 1 && vals[0].first == id && std::fabs(vals[0].second - 0.8) < 1e-6);
    auto b = loadTest(err);
    CHECK(b != nullptr);
    if (!b) return;
    CHECK_NEAR(b->paramValue(id), 0.5, 1e-6);
    CHECK(b->setState(state));
    CHECK_NEAR(b->paramValue(id), 0.8, 1e-6);
    // Estados danados: se rechazan sin tocar el plugin.
    CHECK(!b->setState(""));
    CHECK(!b->setState("SV3S"));
    std::string bad = state;
    bad[8] = char(0x7F);  // longitud imposible
    CHECK(!b->setState(bad));
    std::string evil = state;
    const float nanv = std::nanf("");
    std::memcpy(&evil[12], &nanv, 4);  // el propio plugin rechaza el valor
    CHECK(!b->setState(evil));
    CHECK_NEAR(b->paramValue(id), 0.8, 1e-6);
    std::string evil2 = state;
    const double big = 7.0;
    std::memcpy(&evil2[evil2.size() - 8], &big, 8);  // valor de parametro fuera de 0..1
    CHECK(!b->setState(evil2));
}

TEST(vst3_estado_con_el_transporte_parado) {
    // Sin process() el procesador no recibe el cambio, pero el estado lo lleva igual.
    std::string err;
    auto a = loadTest(err);
    CHECK(a != nullptr);
    if (!a) return;
    const uint32_t id = a->params()[0].id;
    a->setParam(id, 0.3);
    std::string state;
    CHECK(a->getState(state));
    auto b = loadTest(err);
    CHECK(b && b->setState(state));
    if (!b) return;
    CHECK_NEAR(b->paramValue(id), 0.3, 1e-6);
    std::vector<float> x(256, 0.5f), y(256, 0.5f);
    b->process(x.data(), y.data(), 256, 120.0);
    CHECK_NEAR(x[255], 0.3f, 1e-6);  // 0,5 * 2 * 0,3
}

TEST(vst3_errores_de_carga_sin_cuelgues) {
    std::string err;
    const fs::path dir = tempDir("vst3_errores");
    CHECK(!vst3::Plugin::load(pathToUtf8(dir / "NoExiste.vst3"), "", kSr, 512, err));
    CHECK(err.find("No se encuentra") != std::string::npos);
    // Paquete sin biblioteca para este sistema.
    fs::create_directories(dir / "Vacio.vst3" / "Contents" / "Resources");
    err.clear();
    CHECK(!vst3::Plugin::load(pathToUtf8(dir / "Vacio.vst3"), "", kSr, 512, err));
    CHECK(err.find("biblioteca") != std::string::npos);
    // Archivo que no es una biblioteca.
    {
        std::ofstream f(dir / "Texto.vst3");
        f << "esto no es un plugin";
    }
    err.clear();
    CHECK(!vst3::Plugin::load(pathToUtf8(dir / "Texto.vst3"), "", kSr, 512, err));
    CHECK(!err.empty());
    // Un efecto cuyo plugin falta deja pasar el audio y explica el motivo.
    PluginRef ref;
    ref.path = pathToUtf8(dir / "NoExiste.vst3");
    ref.name = "Falta";
    PluginFx fx(ref, kSr);
    CHECK(fx.plugin() == nullptr);
    CHECK(!fx.error().empty());
    std::vector<float> l(128, 0.3f), r(128, -0.3f);
    fx.process(l.data(), r.data(), 128, FxParams{}, FxContext{});
    CHECK(l[100] == 0.3f && r[100] == -0.3f);
}

TEST(vst3_escaneo_sin_ejecutar_codigo_y_moduleinfo) {
    const fs::path dir = tempDir("vst3_scan");
    fs::create_directories(dir / "Fabricante" / "Uno.vst3" / "Contents" / "Resources");
    fs::create_directories(dir / "Dos.VST3" / "Contents");
    fs::create_directories(dir / "Uno.vst3.bak");
    {
        std::ofstream f(dir / "Viejo.vst3");
        f << "x";
    }
    {
        std::ofstream f(dir / "Fabricante" / "Uno.vst3" / "Contents" / "Resources" / "moduleinfo.json");
        f << R"({ "Name": "Uno", "Classes": [
              { "CID": "ABCDEF0123456789ABCDEF0123456789", "Category": "Audio Module Class", "Name": "Uno Reverb",
                "Vendor": "Alguien, \"S.A.\"", "Version": "2.1", "Sub Categories": ["Fx", "Reverb",], },
              { "CID": "11111111111111111111111111111111", "Category": "Audio Module Class", "Name": "Uno Synth",
                "Sub Categories": ["Instrument", "Synth"] },
              { "CID": "22222222222222222222222222222222", "Category": "Component Controller Class", "Name": "Ctrl, } ]", }, ], })";
    }
    auto found = vst3::scan({pathToUtf8(dir)});
    CHECK(found.size() == 3);
    bool uno = false, dos = false, viejo = false;
    for (auto& b : found) {
        uno = uno || b.name == "Uno";
        dos = dos || b.name == "Dos";
        viejo = viejo || b.name == "Viejo";
    }
    CHECK(uno && dos && viejo);
    auto classes = vst3::readModuleInfo(pathToUtf8(dir / "Fabricante" / "Uno.vst3"));
    CHECK(classes.size() == 2);
    if (classes.size() == 2) {
        CHECK(classes[0].name == "Uno Reverb" && !classes[0].instrument);
        CHECK(classes[0].subCategories == "Fx|Reverb");
        CHECK(classes[0].vendor == "Alguien, \"S.A.\"");
        CHECK(classes[1].instrument);
    }
    CHECK(vst3::readModuleInfo(pathToUtf8(dir / "Dos.VST3")).empty());
    CHECK(vst3::scan({pathToUtf8(dir / "no-existe")}).empty());
    CHECK(!vst3::defaultFolders().empty());
}

TEST(vst3_en_la_mezcla_compensa_su_latencia) {
    // Dos pistas con la misma senal: una con el plugin (latencia 64) y polaridad invertida.
    // Con la compensacion de latencia se anulan; sin ella sonaria el desfase.
    Project p;
    p.sampleRate = kSr;
    MediaPool pool;
    TrackSlots slots;
    FxRegistry reg;
    auto m = mediaFrom(sine(1, kSr / 2, kSr, 440, 0.5f), "s.wav");
    pool.add(m);
    Track& a = edit::addTrack(p, "a", TrackRole::Other);
    const std::string aid = a.id;
    edit::addClip(p, aid, *m, 0);
    Track& b = edit::addTrack(p, "b", TrackRole::Other);
    const std::string bid = b.id;
    edit::addClip(p, bid, *m, 0);
    p.findTrack(bid)->polarityInvert = true;
    PluginRef ref;
    ref.path = kBundle;
    std::string eid = edit::addPluginEffect(p.findTrack(aid)->inserts, ref);
    CHECK(!eid.empty());
    auto g = buildRenderGraph(p, pool, slots, &reg);
    PluginFx* pf = asPluginFx(reg.find(eid));
    CHECK(pf && pf->plugin());
    if (!pf || !pf->plugin()) return;
    CHECK(pf->latency() == kLat);
    Renderer ren;
    ren.setSampleRate(kSr);
    ren.reset();
    const int frames = kSr / 4;
    std::vector<float> L(static_cast<size_t>(frames)), R(static_cast<size_t>(frames));
    for (int d = 0; d < frames; d += 512) ren.render(*g, d, std::min(512, frames - d), L.data() + d, R.data() + d, nullptr);
    float peak = 0;
    for (int i = 0; i < frames; ++i) peak = std::max(peak, std::fabs(L[size_t(i)]));
    CHECK(peak < 1e-5f);

    // Puenteado: tambien alineado (se mezcla con la entrada retrasada lo mismo).
    p.findTrack(aid)->inserts[0].enabled = false;
    auto g2 = buildRenderGraph(p, pool, slots, &reg);
    CHECK(asPluginFx(reg.find(eid)) == pf);  // mismo plugin, no se recarga
    Renderer ren2;
    ren2.setSampleRate(kSr);
    ren2.reset();
    for (int d = 0; d < frames; d += 512) ren2.render(*g2, d, std::min(512, frames - d), L.data() + d, R.data() + d, nullptr);
    peak = 0;
    for (int i = 2000; i < frames; ++i) peak = std::max(peak, std::fabs(L[size_t(i)]));
    CHECK(peak < 1e-5f);
}

TEST(vst3_estado_en_el_proyecto_y_deshacer) {
    Project p;
    p.sampleRate = kSr;
    MediaPool pool;
    TrackSlots slots;
    FxRegistry reg;
    Track& t = edit::addTrack(p, "t", TrackRole::Other);
    std::string tid = t.id;
    PluginRef ref;
    ref.path = kBundle;
    ref.name = "SURGE Prueba Ganancia";
    std::string eid = edit::addPluginEffect(p.findTrack(tid)->inserts, ref);
    auto g = buildRenderGraph(p, pool, slots, &reg);
    PluginFx* pf = asPluginFx(reg.find(eid));
    CHECK(pf && pf->plugin());
    if (!pf || !pf->plugin()) return;
    const uint32_t id = pf->plugin()->params()[0].id;
    std::string s1;
    CHECK(pf->readState(s1));
    pf->plugin()->setParam(id, 0.9);
    std::vector<float> x(64), y(64);
    pf->plugin()->process(x.data(), y.data(), 64, 120);
    std::string s2;
    CHECK(pf->readState(s2));
    CHECK(s1 != s2);
    p.findTrack(tid)->inserts[0].plugin.state = s2;

    // Guardar y abrir: el estado binario viaja intacto (base64) y el formato es el 3.
    const fs::path dir = tempDir("vst3_proj");
    std::string text = serializeProject(p, pool, dir);
    CHECK(text.find("\"version\": 3") != std::string::npos || text.find("\"version\":3") != std::string::npos);
    Project q;
    std::vector<MediaRef> media;
    std::string err;
    CHECK(deserializeProject(text, dir, q, media, err));
    CHECK(q.tracks.size() == 1 && q.tracks[0].inserts.size() == 1);
    if (q.tracks.size() == 1 && q.tracks[0].inserts.size() == 1) {
        const Effect& e = q.tracks[0].inserts[0];
        CHECK(e.type == FxType::Plugin);
        CHECK(e.plugin.path == kBundle && e.plugin.name == "SURGE Prueba Ganancia");
        CHECK(e.plugin.state == s2);
        // Abrir el proyecto carga el plugin con su estado.
        FxRegistry reg2;
        TrackSlots slots2;
        auto g2 = buildRenderGraph(q, pool, slots2, &reg2);
        PluginFx* pf2 = asPluginFx(reg2.find(e.id));
        CHECK(pf2 && pf2->plugin());
        if (pf2 && pf2->plugin()) CHECK_NEAR(pf2->plugin()->paramValue(id), 0.9, 1e-6);
    }

    // Deshacer: el modelo vuelve al estado anterior y el plugin vivo lo recibe al republicar.
    p.findTrack(tid)->inserts[0].plugin.state = s1;
    auto g3 = buildRenderGraph(p, pool, slots, &reg);
    CHECK(asPluginFx(reg.find(eid)) == pf);
    CHECK_NEAR(pf->plugin()->paramValue(id), 0.5, 1e-6);

    // Un proyecto con un plugin sin ruta descarta ese efecto al abrir.
    std::string broken = text;
    const size_t at = broken.find(kBundle);
    if (at != std::string::npos) broken.replace(at, std::strlen(kBundle), "");
    Project r;
    CHECK(deserializeProject(broken, dir, r, media, err));
    CHECK(r.tracks.size() == 1 && r.tracks[0].inserts.empty());
}

TEST(vst3_plugins_externos) {
    const char* env = std::getenv("SURGE_VST3_EXTRA");
    if (!env || !*env) {
        std::printf("  (sin SURGE_VST3_EXTRA: no se probo ningun plugin externo)\n");
        return;
    }
    std::string list = env;
    size_t start = 0;
    while (start <= list.size()) {
        size_t end = list.find(';', start);
        if (end == std::string::npos) end = list.size();
        const std::string path = list.substr(start, end - start);
        start = end + 1;
        if (path.empty()) continue;
        std::string err;
        auto p = vst3::Plugin::load(path, "", kSr, 512, err);
        std::printf("  %s: %s\n", path.c_str(), p ? p->info().name.c_str() : err.c_str());
        CHECK(p != nullptr);
        if (!p) continue;
        std::printf("    %s, %zu parametros, latencia %d, %d->%d canales\n", p->info().vendor.c_str(),
                    p->params().size(), p->latency(), p->inputChannels(), p->outputChannels());
        // El AGain de ejemplo de Steinberg guarda ganancia 0 en su estado inicial (aunque declare
        // 1 como valor por defecto): se ponen los valores por defecto declarados, como haria
        // la persona con el boton "Restablecer".
        for (const auto& pi : p->params())
            if (!pi.readOnly) p->setParam(pi.id, pi.defaultValue);
        const int len = 2 * kSr;  // ADelay retrasa 1 s por defecto
        auto s = sine(2, len, kSr, 440, 0.5f);
        std::vector<float> L = s->channels[0], R = s->channels[1];
        for (int d = 0; d < len; d += 512) p->process(L.data() + d, R.data() + d, std::min(512, len - d), 120);
        bool finite = true;
        double e = 0;
        for (int i = 0; i < len; ++i) {
            finite = finite && std::isfinite(L[size_t(i)]) && std::isfinite(R[size_t(i)]);
            e += double(L[size_t(i)]) * L[size_t(i)];
        }
        CHECK(finite);
        CHECK(e > 0.0);
        std::printf("    energia de salida %.1f (entrada %.1f)\n", e, 0.125 * len);
        for (const auto& pi : p->params()) {
            if (pi.readOnly || pi.hidden) continue;
            p->setParam(pi.id, 1.0 - pi.defaultValue);
        }
        p->process(L.data(), R.data(), 512, 120);  // el procesador recibe los cambios
        std::string st;
        CHECK(p->getState(st));
        auto q = vst3::Plugin::load(path, p->info().uid, kSr, 512, err);
        CHECK(q && q->setState(st));
        if (q) {
            bool same = true;
            for (const auto& pi : p->params())
                if (!pi.readOnly && !pi.hidden) same = same && std::fabs(q->paramValue(pi.id) - p->paramValue(pi.id)) < 1e-4;
            CHECK(same);
        }
    }
}
