#pragma once
// Piezas comunes de las ventanas de Voice Lab (biblioteca, convertir, entrenar y motor).
#include <string>

#include "services/voice/voice_engine.h"
#include "services/voice/voice_library.h"
#include "ui/app.h"

namespace surge::voiceui {

fs::path modelsDirectory();
voice::ProcessRunner processRunner();

void title(const char* text);
void note(unsigned color, const std::string& text);              // texto de varias lineas en color
void status(bool good, unsigned badColor, const std::string& text);
// Lo que hace falta en el ordenador antes de bajar un motor: un Python (si no hay uno que sirva, lo trae SURGE) y las librerias de Visual C++. Dice lo que
// falte y como ponerlo; false si asi no se puede seguir. 'checked': a false para volver a buscar.
bool needs(const voice::PythonFound& py, bool& checked);
void progress(const std::string& label, double fraction, const std::string& line = {});
// Emblema de una voz: su inicial y un anillo de barras propio de cada nombre. 'level' 0..1 lo anima al sonar.
void emblem(ImDrawList* dl, ImVec2 center, float radius, const std::string& name, float level, bool dim = false);
unsigned voiceColor(const std::string& name);

void libraryTab(App& app);
void convertTab(App& app);
void autoTab(App& app);       // entrenar de principio a fin (voice_auto_panel.cpp)
void openHalfDone(App& app);  // la primera vez que se mira se abre sola la que estaba a medias (se paró, preguntó algo o el programa se cerró): la más reciente
void rightsWindow(App& app);  // de quien es la voz y su permiso
// Voz elegida, o nullptr.
voice::VoiceCard* current(App& app);
// Por que no se puede convertir todavia, o vacio.
std::string convertBlocked(App& app);
// Fila con la voz elegida y un desplegable para cambiarla.
void voicePicker(App& app);

}  // namespace surge::voiceui
