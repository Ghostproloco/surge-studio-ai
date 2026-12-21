// Voice Lab (v0.1): diagnostico REAL del entorno de IA local y biblioteca
// de modelos. Entrenamiento y conversion llegan en las fases 5 y 6; aqui
// se muestran como pendientes, sin botones que aparenten funcionar.
#include <algorithm>
#include <system_error>

#include "json.hpp"
#include "services/settings/settings.h"
#include "services/util/paths.h"
#include "services/util/sysinfo.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;
using json = nlohmann::json;

static fs::path modelsDirectory() { return defaultDocumentsDirectory() / "Modelos de voz"; }

void App::runAiProbe() {
    if (aiProbe_.running) return;
    aiProbe_ = {};
    aiProbe_.running = true;
    fs::path script = pathFromUtf8(baseDir_) / "ai_worker" / "probe.py";
    std::string scriptUtf8 = pathToUtf8(script);
    jobs_.submit("Diagnostico de IA", [this, scriptUtf8](Job& job) -> std::function<void()> {
        std::string out, err;
        bool ok = false;
        std::error_code ec;
        if (!fs::exists(pathFromUtf8(scriptUtf8), ec)) {
            err = "No se encuentra ai_worker/probe.py junto al programa.";
        } else {
#ifdef _WIN32
            const std::vector<std::vector<std::string>> candidates = {{"py", "-3", "-I", scriptUtf8},
                                                                      {"python", "-I", scriptUtf8}};
#else
            const std::vector<std::vector<std::string>> candidates = {{"python3", "-I", scriptUtf8},
                                                                      {"python", "-I", scriptUtf8}};
#endif
            for (auto& args : candidates) {
                if (job.cancel.load()) break;
                std::string o;
                int code = -1;
                if (platform::runProcessCapture(args, o, code, 60000) && code == 0 && o.find('{') != std::string::npos) {
                    out = o.substr(o.find('{'));
                    ok = true;
                    break;
                }
            }
            if (!ok) err = "No se encontro Python 3 en este equipo (se buscaron py/python/python3).";
        }
        job.progress.store(1.0);
        return [this, out, err, ok]() {
            aiProbe_.running = false;
            aiProbe_.done = true;
            aiProbe_.raw = ok ? out : "";
            aiProbe_.error = err;
        };
    });
}

static void statusRow(const char* label, const std::string& value, unsigned color, bool good) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float h = ImGui::GetTextLineHeight();
    drawIcon(ImGui::GetWindowDrawList(), good ? Icon::Check : Icon::Cross, ImVec2(p.x + h * 0.5f, p.y + h * 0.5f), h * 0.8f,
             col(good ? kGreen : color));
    ImGui::SetCursorScreenPos(ImVec2(p.x + h * 1.4f, p.y));
    ImGui::TextDisabled("%s", label);
    ImGui::SameLine(190 * ImGui::GetIO().FontGlobalScale + h);
    ImGui::TextColored(vec(good ? kText : color), "%s", value.c_str());
}

static void probeSection(App& app) {
    auto& pr = app.aiProbe_;
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Entorno de IA local");
    ImGui::PopFont();
    if (platform::kIsWeb) {
        ImGui::TextWrapped("En el navegador no hay acceso a Python ni a la GPU de tu equipo. El entrenamiento y la "
                           "conversion de voz funcionaran en la version de escritorio para Windows.");
        return;
    }
    ImGui::TextDisabled("Comprueba Python, PyTorch y la GPU sin descargar nada ni usar internet.");
    if (pr.running) {
        ImGui::BeginDisabled();
        ImGui::Button("Analizando...");
        ImGui::EndDisabled();
    } else if (ImGui::Button(pr.done ? "Volver a analizar" : "Analizar entorno")) {
        app.runAiProbe();
    }
    if (!pr.done) return;
    if (!pr.error.empty()) {
        ImGui::TextColored(vec(kYellow), "%s", pr.error.c_str());
        ImGui::TextDisabled("Voice Lab necesitara Python 3.10+ (se instalara un entorno aislado en una fase posterior).");
        return;
    }
    json j = json::parse(pr.raw, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        ImGui::TextColored(vec(kRed), "Respuesta del diagnostico no valida.");
        return;
    }
    std::string pyv = j.value("python", std::string("?"));
    bool pyOk = j.value("python_ok", false);
    statusRow("Python", pyv + (pyOk ? "" : " (se necesita 3.10 o superior)"), kYellow, pyOk);
    const json& t = j.contains("torch") ? j["torch"] : json::object();
    bool torchOk = t.value("installed", false);
    statusRow("PyTorch", torchOk ? t.value("version", std::string("?")) : "no instalado", kYellow, torchOk);
    bool cuda = torchOk && t.value("cuda", false);
    std::string gpu = "no disponible";
    if (cuda && t.contains("devices") && !t["devices"].empty()) {
        auto& d = t["devices"][0];
        gpu = d.value("name", std::string("GPU")) + " (" + std::to_string(d.value("vram_mb", 0)) + " MB)";
    } else if (torchOk && t.value("mps", false)) {
        gpu = "Apple Metal (MPS)";
        cuda = true;
    }
    statusRow("Aceleracion GPU", gpu, kYellow, cuda);
    if (j.contains("packages") && j["packages"].is_object()) {
        if (ImGui::TreeNode("Paquetes de audio")) {
            for (auto& [k, v] : j["packages"].items())
                statusRow(k.c_str(), v.is_string() ? v.get<std::string>() : "no instalado", kTextOff, v.is_string());
            ImGui::TreePop();
        }
    }
    ImGui::Spacing();
    if (!torchOk)
        ImGui::TextWrapped("Para entrenar y convertir voces hara falta PyTorch. La instalacion guiada del entorno aislado "
                           "llegara con la fase 5; no se ha instalado nada en tu equipo.");
    else if (!cuda)
        ImGui::TextWrapped("Sin GPU compatible, el entrenamiento sera muy lento; la conversion funcionara en CPU.");
}

static void modelsSection(App& app) {
    if (platform::kIsWeb) return;  // sin carpeta de modelos en el navegador
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Biblioteca de modelos");
    ImGui::PopFont();
    fs::path dir = modelsDirectory();
    ImGui::TextDisabled("%s", pathToUtf8(dir).c_str());
    std::error_code ec;
    bool exists = fs::exists(dir, ec);
    if (!exists) {
        if (ImGui::Button("Crear carpeta de modelos")) {
            fs::create_directories(dir, ec);
            if (ec) app.toast("No se pudo crear la carpeta: " + ec.message(), kRed);
        }
    } else {
        if (ImGui::Button("Abrir carpeta")) platform::revealInFileManager(pathToUtf8(dir));
    }
    struct M {
        std::string name, ext;
        uintmax_t size;
    };
    std::vector<M> models;
    if (exists) {
        for (auto& e : fs::directory_iterator(dir, ec)) {
            std::string ext = pathToUtf8(e.path().extension());
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            if (ext == ".pth" || ext == ".onnx" || ext == ".surgevoice" || ext == ".safetensors" || ext == ".index") {
                std::error_code e2;
                models.push_back({pathToUtf8(e.path().filename()), ext, e.is_regular_file(e2) ? e.file_size(e2) : 0});
            }
        }
    }
    if (models.empty()) {
        ImGui::TextDisabled("No hay modelos en la carpeta.");
    } else if (ImGui::BeginTable("##models", 3, ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("Archivo", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Tipo");
        ImGui::TableSetupColumn("Tamano");
        ImGui::TableHeadersRow();
        for (auto& m : models) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(m.name.c_str());
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", m.ext.c_str());
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", formatBytes(m.size).c_str());
        }
        ImGui::EndTable();
    }
    ImGui::TextWrapped("Los modelos se listan pero NO se cargan todavia. La carga segura (sin pickle arbitrario, "
                       "validacion de archivos) llega con la conversion en la fase 5.");
}

void drawVoiceLab(App& app) {
    if (!ImGui::Begin("Voice Lab###voicelab", &app.showVoiceLab_)) {
        ImGui::End();
        return;
    }
    ImGui::PushFont(fonts().title);
    ImGui::TextColored(vec(kVioletHi), "SURGE VOICE LAB");
    ImGui::PopFont();
    ImGui::TextDisabled("Entrena tu voz y conviertela, siempre en local y solo con voces autorizadas.");
    ImGui::Separator();
    probeSection(app);
    ImGui::Separator();
    modelsSection(app);
    ImGui::Separator();
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Pendiente");
    ImGui::PopFont();
    pendingBadge("Dataset: importar, limpiar y segmentar grabaciones (fase 6)");
    pendingBadge("Entrenamiento de modelo de voz (fase 6)");
    pendingBadge("Conversion de voz sobre clips de la Playlist (fase 5)");
    pendingBadge("Comparacion A/B original - convertido (fase 5)");
    ImGui::End();
}

}  // namespace surge
