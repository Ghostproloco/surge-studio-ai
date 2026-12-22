#pragma once
// Los proyectos de una carpeta y lo que ocupa cada uno, contando los audios que usa aunque vivan fuera de ella (en el navegador,
// lo importado esta en una carpeta comun). Para ensenarlos y para hacer sitio sin llevarse por delante el audio de otra cancion.

#include <ctime>
#include <set>
#include <string>
#include <vector>

#include "services/util/paths.h"

namespace surge {

class ProjectShelf {
public:
    struct Item {
        std::string name, file;     // UTF-8
        std::time_t saved = 0;
        uint64_t bytes = 0;         // su carpeta y los audios comunes que usa
        std::set<std::string> uses;  // de las carpetas comunes
        bool measured = false;
    };

    // 'common': carpetas con audios que no son de ningun proyecto en particular. Solo mira nombres y fechas; lo demas, con
    // measureNext().
    void read(const fs::path& projects, const std::vector<fs::path>& common);
    bool measureNext();  // mide un proyecto; falso cuando ya estan todos
    bool ready() const { return next_ >= items_.size(); }
    const std::vector<Item>& items() const { return items_; }

    // Lo que se recupera al borrarlo, sin tocar lo que use otro proyecto. 'keep': audios de la cancion abierta.
    uint64_t frees(size_t i, const std::set<std::string>& keep) const;
    bool remove(size_t i, const std::set<std::string>& keep, std::string& error);

    // Audios importados que no usa ninguna cancion.
    uint64_t looseBytes(const std::set<std::string>& keep, size_t* count = nullptr) const;
    void removeLoose(const std::set<std::string>& keep);

private:
    std::set<std::string> onlyIn(size_t i, const std::set<std::string>& keep) const;

    std::vector<Item> items_;
    size_t next_ = 0;
    struct Audio {
        std::string path;
        uint64_t bytes = 0;
    };
    std::vector<Audio> audios_;  // lo que hay en las carpetas comunes
};

}  // namespace surge
