#pragma once
// Los proyectos de una carpeta y lo que ocupa cada uno, contando los audios que usa aunque vivan fuera de ella (en el navegador,
// lo importado esta en una carpeta comun). Para ensenarlos y para hacer sitio sin llevarse por delante el audio de otra cancion.

#include <ctime>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "services/util/paths.h"

namespace surge {

class ProjectShelf {
public:
    struct Item {
        std::string name, file;      // UTF-8
        std::time_t saved = 0;
        uint64_t bytes = 0;          // su carpeta y los audios de fuera que usa
        std::set<std::string> uses;  // todos los audios que nombra, tambien en sus revisiones y copias de seguridad
        bool measured = false;
    };

    // 'common': carpetas con audios que no son de ningun proyecto en particular. Solo mira nombres y fechas; lo demas, con
    // measureNext().
    // 'everywhere': si se dice, busca proyectos tambien en cualquier carpeta de ahi dentro, menos en las ocultas y en las copias.
    void read(const fs::path& projects, const std::vector<fs::path>& common, const fs::path& everywhere = {});
    bool measureNext();  // mide un proyecto; falso cuando ya estan todos
    bool ready() const { return next_ >= items_.size(); }
    const std::vector<Item>& items() const { return items_; }

    // Lo que se recupera al borrarlo, sin tocar lo que use otro proyecto. 'keep': audios de la cancion abierta.
    uint64_t frees(size_t i, const std::set<std::string>& keep) const;
    bool remove(size_t i, const std::set<std::string>& keep, std::string& error);

    // Audios que no usa ninguna cancion: lo importado y luego quitado, y las tomas que no se quisieron.
    uint64_t looseBytes(const std::set<std::string>& keep, size_t* count = nullptr) const;
    void removeLoose(const std::set<std::string>& keep);

private:
    fs::path dirOf(size_t i) const { return pathFromUtf8(items_[i].file).parent_path(); }
    bool shares(size_t i) const;  // su carpeta no es solo suya: hay otro proyecto en ella o mas adentro, o es una de las comunes
    std::set<std::string> wanted(int without, const std::set<std::string>& keep) const;  // lo que usan los demas

    std::vector<Item> items_;
    std::vector<fs::path> roots_;  // las carpetas que no son de ninguna cancion: nunca se borran enteras
    size_t next_ = 0;
    std::map<std::string, uint64_t> audios_;  // todos los que hay, en las carpetas comunes y en las de los proyectos
};

}  // namespace surge
