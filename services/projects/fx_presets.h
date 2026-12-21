#pragma once
// Preajustes del usuario (1.5): un efecto o una cadena entera, guardados como JSON (.surgepreset)
// en la carpeta de configuracion. Solo contienen parametros: nada de audio ni rutas del proyecto.
// Al cargar, los efectos reciben identificadores nuevos y se les quita el sidechain (es de un proyecto).

#include <string>
#include <vector>

#include "engine/timeline/project.h"
#include "services/util/paths.h"

namespace surge {

struct PresetEntry {
    std::string name;
    fs::path path;
    bool chain = false;          // cadena entera o un solo efecto
    FxType type = FxType::Eq;    // tipo del efecto (si no es cadena)
    std::string pluginUid;       // plugin VST3: solo se aplica al mismo plugin
};

fs::path presetsDirectory();  // <configuracion>/Preajustes
std::vector<PresetEntry> listPresets(const fs::path& dir);
bool saveEffectPreset(const fs::path& dir, const std::string& name, const Effect& e, std::string& error);
bool saveChainPreset(const fs::path& dir, const std::string& name, const std::vector<Effect>& chain, std::string& error);
bool loadPreset(const fs::path& file, PresetEntry& info, std::vector<Effect>& effects, std::string& error);
bool deletePreset(const fs::path& file, std::string& error);
// Aplica un preajuste de efecto sobre un efecto del mismo tipo (y del mismo plugin). Conserva id y sidechain.
bool applyEffectPreset(Effect& target, const Effect& preset);

}  // namespace surge
