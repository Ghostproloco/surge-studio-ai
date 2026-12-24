#pragma once
// Preferencias del usuario (JSON en la carpeta de configuracion del sistema).
// Windows: %APPDATA%\SURGERAPS\SurgeStudioAI\settings.json
// Linux:   $XDG_CONFIG_HOME/surge-studio-ai/settings.json (o ~/.config/...)

#include <cstdint>
#include <string>
#include <vector>

#include "services/util/paths.h"

namespace surge {

struct Settings {
    std::string language = "es";
    std::string outputDevice;          // vacio = predeterminado
    int sampleRate = 48000;            // para proyectos nuevos y dispositivo
#ifdef __EMSCRIPTEN__
    int bufferFrames = 2048;  // en la web el audio comparte hilo con la interfaz
#else
    int bufferFrames = 256;
#endif
    // Grabacion.
    bool inputEnabled = false;         // abrir la entrada (pide permiso de microfono en la web)
    std::string inputDevice;           // vacio = predeterminado
    int inputMode = 1;                 // 0 estereo, 1 mono (canal izquierdo/entrada 1), 2 mono (derecho/entrada 2)
    bool monitorInput = false;         // monitorizacion por software
    float monitorGainDb = 0.0f;
    bool metronome = false;
    float metronomeGainDb = -6.0f;
    int preRollBars = 1;               // compases que suenan antes del pinchazo (0, 1 o 2)
    int countInBars = 1;               // 0, 1 o 2 compases de cuenta previa al grabar
    // Latencia de ida y vuelta MEDIDA (-1 = sin medir). Solo vale para la configuracion indicada.
    int64_t measuredLatency = -1;
    std::string measuredLatencyKey;    // salida|entrada|frecuencia|bufer con que se midio
    bool cleanMic = false;             // en el navegador: que quite el ruido y el eco al grabar (la voz queda peor)
    bool compensateLatency = true;
    float uiScale = 1.0f;              // escala adicional a la del sistema
    // Apariencia (1.4): tema, color de acento ("" = el del tema) y contraste 0..1.
    std::string theme = "midnight";
    std::string accent;
    float contrast = 0.0f;
    // Luces y respuesta al clic (2.0).
    int rgbMode = 2;             // 0 apagadas, 1 suaves, 2 espectro, 3 con la musica, 4 un color
    float rgbIntensity = 0.65f;  // 0..1
    unsigned rgbColor = 0;       // 0xRRGGBB de "un color"; 0 = el acento
    int clickFx = 2;             // 0 nada, 1 discreto, 2 completo
    int tempoMode = 1;           // al cambiar el tempo: 0 solo la cuadricula, 1 los clips se mueven con ella y se estiran los audios que iban a tempo, 2 se estiran todos
    int reduceMotion = -1;       // menos movimiento y destellos: -1 lo que diga el sistema, 0 no, 1 si
    std::vector<std::string> recentProjects;
    std::string lastBrowseDir;
    std::vector<std::string> libraryFolders;
    std::vector<std::string> vst3Folders;  // carpetas de plugins VST3 anadidas a las estandar
    std::string projectsDir;           // carpeta por defecto para proyectos nuevos
    bool firstRunDone = false;
#ifdef __EMSCRIPTEN__
    bool copyMediaIntoProject = false;  // web: el audio importado ya se guarda en el navegador; no duplicarlo
#else
    bool copyMediaIntoProject = true;
#endif
    int autosaveMinutes = 1;           // recuperacion (solo JSON, sin audio); 0 = desactivado
    // Voice Lab 1.1: donde se calcula (ver services/voice/voice_compute.h).
    std::string voiceDevice = "auto";     // auto | cpu | cuda
    std::string voicePrecision = "auto";  // auto | fp32 | fp16 | bf16
    std::string voiceSeparator = "best";  // con qué se saca la voz de una canción: best (dos redes, 1,8 GB) | light (HTDemucs, 80 MB)
    int voiceVramPercent = 90;            // maximo de VRAM para el motor (100 = sin limite)
    // IA de musica (ui/beat/beat_ai_panel.cpp). Va aparte de la de voz.
    std::string musicDevice = "auto";     // auto | cpu | cuda
    std::string musicModel = "auto";      // auto | normal | large
    int musicCount = 2;                   // versiones por idea
    int musicFreedom = 3;                 // como la toca (musicai::freedoms): por defecto, la inventa ella
    bool musicStems = false;              // cada familia de instrumentos en su pista
    int musicAuto = -1;                   // toca sola cada idea nueva: 0 no, 1 si, -1 si va con tarjeta
    double musicPerSecond = 0;            // segundos de calculo por segundo de musica, medidos la ultima vez
    bool polishVoice = false;             // que repase sola la voz entrenada en cuanto acaba de cantar (ui/song/song_polish.cpp)
    double polishPerSecond = 0;           // y lo que tarda en eso, medido igual
    // Audio desde enlaces.
    std::string linksFolder;              // vacio = Documentos/SURGE STUDIO AI/Audio de enlaces
    bool linksMp3 = false;
    int linksMaxMinutes = 180;            // tope de cada video
    // SURGE PRODUCER 1.6: 0 = reglas (por defecto, sin modelo), 1 = modelo de lenguaje en ESTE ordenador
    // (Ollama, llama.cpp server, LM Studio...). Solo se conecta a 127.0.0.1 / localhost / [::1].
    int producerEngine = 0;
    bool producerConfirm = true;  // preguntar antes de hacer lo que se ha entendido del todo (lo dudoso se pregunta siempre)
    std::string llmUrl = "http://127.0.0.1:11434";
    std::string llmModel;
    // Privacidad: nunca se envia nada fuera del equipo en esta version. El proveedor externo no existe todavia.
    bool allowExternalAi = false;
    bool telemetry = false;
    // Aviso de versiones nuevas (1.9): desactivado por defecto; nunca descarga ni instala.
    bool updateCheck = false;
    bool updateIncludeBeta = false;
    int64_t updateLastCheck = 0;  // segundos Unix de la ultima consulta

    void addRecent(std::string path);  // por copia: suele venir de la propia lista
};

fs::path configDirectory();
fs::path defaultDocumentsDirectory();
// Carpeta local (no itinerante) del motor de Voice Lab: entorno de Python y
// modelos base, varios GB.
fs::path voiceEngineDirectory();
// Donde se entrenan las voces. En Windows, fuera de Documentos: muchas veces es una carpeta de OneDrive, que subiria gigas a la nube y,
// mientras los sube, no deja cambiar los archivos. Las voces terminadas si van a Documentos.
fs::path trainingsDirectory();
fs::path musicEngineDirectory();  // y la de la IA de musica, aparte: quitar una no toca la otra
bool loadSettings(Settings& s, std::string& error);
std::string settingsText(const Settings& s);  // lo que se guarda, para saber si algo ha cambiado
bool saveSettings(const Settings& s, std::string& error);

}  // namespace surge
