#pragma once
// "Esta carpeta la esta usando otra ventana del programa". Lo sabe el sistema, no un archivo con un numero: si el programa se cae
// o se va la luz, el candado desaparece con el.

#include "services/util/paths.h"

namespace surge {

class FileLock {
public:
    FileLock() = default;
    ~FileLock() { release(); }
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    bool take(const fs::path& file);  // falso si lo tiene otro
    void release();
    bool held() const { return handle_ != -1; }

private:
    intptr_t handle_ = -1;
};

}  // namespace surge
