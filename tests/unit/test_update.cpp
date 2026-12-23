// 1.9: aviso de versiones nuevas (opcional, desactivado por defecto, nunca descarga ni instala).
#include "services/settings/settings.h"
#include "services/update/update_check.h"
#include "test_framework.h"

using namespace surge;
using namespace surge::update;

TEST(actualizaciones_versiones) {
    Version a, b;
    CHECK(parseVersion("1.9.0", a) && a.major == 1 && a.minor == 9 && a.patch == 0 && a.stage == 3);
    CHECK(parseVersion("2.0.0-beta.1", b) && b.stage == 1 && b.pre == 1);
    CHECK(compare(a, b) < 0);
    auto lt = [](const char* x, const char* y) {
        Version p, q;
        return parseVersion(x, p) && parseVersion(y, q) && compare(p, q) < 0;
    };
    CHECK(lt("1.8.0-alpha.2", "1.8.0-alpha.10"));
    CHECK(lt("1.9.0-alpha.1", "1.9.0-beta.1"));
    CHECK(lt("1.9.0-beta.3", "1.9.0-rc.1"));
    CHECK(lt("1.9.0-rc.1", "1.9.0"));
    CHECK(lt("1.10.0", "2.0.0-alpha.1") == true);
    CHECK(lt("1.9.0", "1.10.0"));
    CHECK(parseVersion("v1.0.0", a));
    for (const char* bad : {"", "1.9", "1.9.0.1", "1.9.x", "1.9.0-gamma.1", "1.9.0-beta.x", "-1.0.0"})
        CHECK(!parseVersion(bad, a));
}

TEST(actualizaciones_solo_legendcourt_y_https) {
    CHECK(trustedUrl("https://legendcourt.com/surge/version.json"));
    CHECK(trustedUrl("https://www.legendcourt.com/surge"));
    CHECK(trustedUrl("https://legendcourt.com"));
    CHECK(!trustedUrl("http://legendcourt.com/surge"));                // sin cifrar
    CHECK(!trustedUrl("https://legendcourt.com.evil.example/surge"));  // otro dominio
    CHECK(!trustedUrl("https://evil.example/legendcourt.com/"));
    CHECK(!trustedUrl("https://legendcourt.com@evil.example/"));       // usuario en la URL
    CHECK(!trustedUrl("https://legendcourt.com:8443/surge"));           // otro puerto
    CHECK(!trustedUrl("https://legendcourt.com/a b"));
    CHECK(!trustedUrl("file:///C:/Windows"));
    CHECK(trustedUrl(kManifestUrl));
}

TEST(actualizaciones_manifiesto_y_decision) {
    Manifest m;
    std::string err;
    CHECK(parseManifest(R"({"latest":"1.9.0","latestBeta":"2.0.0-beta.1","page":"https://legendcourt.com/surge","notes":"x"})", m, err));
    Decision d = decide("1.0.0", m, false);
    CHECK(d.newer && d.version == "1.9.0" && d.page == "https://legendcourt.com/surge");
    d = decide("1.0.0", m, true);
    CHECK(d.newer && d.version == "2.0.0-beta.1");
    d = decide("1.9.0", m, false);
    CHECK(!d.newer);
    // Quien usa una version de prueba ve las siguientes de prueba.
    d = decide("1.8.0-alpha.2", m, false);
    CHECK(d.newer && d.version == "2.0.0-beta.1");
    d = decide("2.0.0-beta.1", m, true);
    CHECK(!d.newer);
    // Pagina fuera de legendcourt.com: se rechaza el manifiesto entero.
    CHECK(!parseManifest(R"({"latest":"9.9.9","page":"https://evil.example/surge.exe"})", m, err));
    CHECK(!parseManifest(R"({"latest":"9.9.9","page":"http://legendcourt.com/surge"})", m, err));
    CHECK(!parseManifest("no es json", m, err));
    CHECK(!parseManifest(R"({"page":"https://legendcourt.com/surge"})", m, err));
    CHECK(!parseManifest(std::string(kMaxManifestBytes + 1, ' '), m, err));
    // Sin pagina: la de siempre.
    CHECK(parseManifest(R"({"latest":"1.9.0"})", m, err) && m.page == "https://legendcourt.com/surge");
}

TEST(actualizaciones_desactivadas_por_defecto_y_una_vez_al_dia) {
    Settings s;
    CHECK(!s.updateCheck);
    CHECK(!s.updateIncludeBeta);
    CHECK(dueForCheck(0, 1000));
    CHECK(!dueForCheck(1000, 1000 + 3600));
    CHECK(dueForCheck(1000, 1000 + kCheckIntervalSeconds));
    CHECK(dueForCheck(5000, 1000));  // reloj atrasado
    std::string body, err;
    // Nunca a otro dominio, tampoco por la red.
    CHECK(!fetch("https://evil.example/version.json", body, err));
    CHECK(body.empty());
}

TEST(recientes_abrir_uno_de_la_propia_lista) {
    // Al pulsar un reciente se pasa un texto que vive dentro de la lista que va a cambiar.
    const std::vector<std::string> list = {"/a/Una canción con un nombre bastante largo.surge", "/b/Otra, también con un nombre largo de verdad.surge",
                                           "/c/Y la tercera, tan larga como las demás.surge"};
    for (size_t n = 1; n <= list.size(); ++n)
        for (size_t i = 0; i < n; ++i) {
            Settings s;
            s.recentProjects.assign(list.begin(), list.begin() + std::ptrdiff_t(n));
            std::vector<std::string> want = {list[i]};
            for (size_t k = 0; k < n; ++k)
                if (k != i) want.push_back(list[k]);
            s.addRecent(s.recentProjects[i]);
            CHECK(s.recentProjects == want);
        }
}

TEST(recientes_sin_el_autoguardado_de_recuperacion) {
    Settings s;
    s.addRecent("/home/x/Proyectos/Cancion/Cancion.surge");
    s.addRecent((configDirectory() / "Recovery" / "autosave.surge").string());
    s.addRecent("/otra/Recovery/autosave.surge");
    s.addRecent((configDirectory() / "Recovery" / "pendiente" / "autosave.surge").string());
    s.addRecent((configDirectory() / "Recovery-2" / "pendiente" / "autosave.surge").string());
    s.addRecent((configDirectory() / "Recovery-3" / "autosave.surge").string());
    CHECK(s.recentProjects.size() == 1);
    s.addRecent("/home/x/Proyectos/autosave/autosave.surge");   // la canción de alguien que la llama así
    CHECK(s.recentProjects.size() == 2);
    s.recentProjects = {"/home/x/Proyectos/Cancion/Cancion.surge"};
    s.addRecent("/home/x/Proyectos/Cancion/Cancion.surge");
    CHECK(s.recentProjects.size() == 1);
}
