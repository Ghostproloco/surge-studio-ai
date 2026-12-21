#pragma once
// Alojamiento de plugins VST3 (efectos de audio).
//
// Usa solo las interfaces oficiales de Steinberg (third_party/vst3sdk/pluginterfaces,
// licencia MIT). No expone tipos del SDK: el resto del programa ve esta clase.
//
// Seguridad: cargar un plugin ejecuta su codigo dentro de SURGE. Por eso:
//  - scan() solo lista archivos .vst3 (no carga nada) y readModuleInfo() lee el
//    moduleinfo.json del paquete sin ejecutar codigo;
//  - un plugin se carga solo cuando la persona lo elige o al abrir un proyecto que ya lo usa.
//
// Hilos: load(), params(), setParam(), getState(), setState() y el destructor, en el hilo
// de interfaz. process() y reset(), en el hilo que renderiza (sin reservar memoria ni bloquear).

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace surge::vst3 {

// false en la version web (no puede cargar bibliotecas nativas).
bool available();

// Carpetas estandar de plugins VST3 en este sistema (existan o no).
std::vector<std::string> defaultFolders();

struct BundleInfo {
    std::string path;  // carpeta del paquete .vst3 o archivo .vst3 antiguo
    std::string name;  // nombre sin extension
};
// Busca paquetes .vst3 (hasta 4 niveles). No ejecuta codigo de ningun plugin.
std::vector<BundleInfo> scan(const std::vector<std::string>& folders);

struct ClassInfo {
    std::string uid;    // 32 cifras hexadecimales
    std::string name;
    std::string vendor;
    std::string version;
    std::string subCategories;  // "Fx|Reverb", "Instrument|Synth"...
    bool instrument = false;    // generador de sonido (no se usa como efecto insertado)
};
// Clases de audio declaradas en Contents/Resources/moduleinfo.json (sin ejecutar codigo).
// Vacio si el paquete no trae ese archivo o no se puede leer.
std::vector<ClassInfo> readModuleInfo(const std::string& bundlePath);

struct ParamInfo {
    uint32_t id = 0;
    std::string title;
    std::string units;
    int stepCount = 0;        // 0 continuo, 1 interruptor, n valores discretos
    double defaultValue = 0;  // normalizado 0..1
    bool readOnly = false;
    bool hidden = false;
    bool bypass = false;
    bool list = false;
};

class Plugin {
public:
    // Carga el paquete y crea la clase 'uid' (vacio: el primer efecto de audio que no sea
    // instrumento). Estereo de entrada y salida si el plugin lo admite (si no, mono).
    // Devuelve nullptr y explica el motivo en 'err'.
    static std::unique_ptr<Plugin> load(const std::string& path, const std::string& uid, int sampleRate,
                                        int maxBlock, std::string& err);
    ~Plugin();
    Plugin(const Plugin&) = delete;
    Plugin& operator=(const Plugin&) = delete;

    const ClassInfo& info() const;
    const std::string& path() const;
    int inputChannels() const;
    int outputChannels() const;

    // --- Hilo de interfaz ---
    const std::vector<ParamInfo>& params() const;
    double paramValue(uint32_t id) const;               // normalizado
    std::string paramText(uint32_t id, double v) const;  // texto del plugin con su unidad
    // Cambia un parametro: al controlador y, en el siguiente bloque, al procesador.
    void setParam(uint32_t id, double v);
    // Estado completo (procesador y controlador) en un bloque binario propio de SURGE.
    bool getState(std::string& out) const;
    bool setState(const std::string& in);
    // Latencia (muestras) y cola (muestras; -1 = infinita) que declara el plugin.
    int latency() const;
    int64_t tailSamples() const;
    // El plugin pidio reiniciarse (cambio de latencia, de parametros...). Se limpia al leerlo.
    bool takeRestartRequest();

    // --- Hilo que renderiza ---
    // Procesa en el sitio (estereo), n <= maxBlock.
    void process(float* L, float* R, int n, double bpm);
    // Vacia el estado interno del plugin (detiene y reanuda el procesado).
    void reset();

    struct Impl;

private:
    explicit Plugin(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> d_;
};

// Formato del bloque de estado (para pruebas y diagnostico), enteros en little-endian:
// "SV3S" + u32 version (2) + u32 bytes del procesador + datos + u32 bytes del controlador + datos
// + u32 numero de parametros + (u32 id + f64 valor normalizado) por parametro.
// Los valores de los parametros vienen del controlador: con el transporte parado el procesador
// aun no ha recibido los ultimos cambios y su propio estado puede ir por detras.
bool splitState(const std::string& blob, std::string& component, std::string& controller,
                std::vector<std::pair<uint32_t, double>>* params = nullptr);

}  // namespace surge::vst3
