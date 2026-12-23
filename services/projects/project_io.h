#pragma once
// Formato de proyecto nativo .surge (JSON versionado, UTF-8).
//
// Estructura de carpeta de un proyecto:
//   <Nombre>/
//     <Nombre>.surge
//     Audio/Originals, Audio/Recordings, Audio/Converted, Audio/Edited, Audio/Frozen
//     Models/ Presets/ Automation/ Revisions/ Cache/ Exports/ Backups/
//
// Las rutas de medios se guardan relativas a la carpeta del proyecto (y
// ademas la absoluta como pista para relocalizar). Guardar es atomico y
// antes de sobrescribir se copia la version anterior a Backups/.

#include <string>
#include <vector>

#include "engine/timeline/project.h"
#include "services/util/paths.h"

namespace surge {

struct MediaRef {
    std::string id;
    std::string name;
    std::string relativePath;   // relativa a la carpeta del proyecto
    std::string absolutePath;   // ruta absoluta en el momento de guardar
    std::string resolvedPath;   // ruta que existe ahora (vacia si falta)
    int64_t frames = 0;         // lo que duraba al guardarla, a 'sampleRate': si ahora dura menos, su archivo esta cortado
    int sampleRate = 0;
};

// Los audios de los que depende la cancion: los de los clips, las muestras y los originales de lo afinado, limpiado o estirado.
std::vector<std::string> mediaInUse(const Project& p);

std::string serializeProject(const Project& p, const MediaPool& pool, const fs::path& projectDir);
// 'damaged', si falla: el texto no es un proyecto entero. No lo esta el que ha hecho una version mas nueva.
bool deserializeProject(const std::string& json, const fs::path& projectDir, Project& out,
                        std::vector<MediaRef>& media, std::string& error, bool* damaged = nullptr);

// Crea la estructura de carpetas. Devuelve la ruta del archivo .surge.
fs::path createProjectFolder(const fs::path& parentDir, const std::string& name, std::string& error);

// Copia a Audio/Originals los medios que estan fuera de la carpeta del
// proyecto y actualiza sus rutas en el pool. Nunca modifica los originales.
int consolidateMedia(MediaPool& pool, const fs::path& projectDir, std::string& error);

bool saveProjectFile(const fs::path& file, const Project& p, const MediaPool& pool, std::string& error,
                     int keepBackups = 20);
bool loadProjectFile(const fs::path& file, Project& out, std::vector<MediaRef>& media, std::string& error, bool* damaged = nullptr);

// La copia de seguridad mas reciente que se deja leer de un proyecto que no se abre; vacia si no hay ninguna.
fs::path lastGoodBackup(const fs::path& file);

// Nombre de archivo seguro (sin caracteres prohibidos en Windows).
std::string sanitizeFileName(const std::string& name);

}  // namespace surge
