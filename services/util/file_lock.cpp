#include "services/util/file_lock.h"

#ifdef _WIN32
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace surge {

bool FileLock::take(const fs::path& file) {
    release();
#ifdef _WIN32
    const HANDLE h = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    handle_ = reinterpret_cast<intptr_t>(h);
#elif defined(__EMSCRIPTEN__)
    (void)file;  // una sola pestana a la vez: de eso se ocupa la pagina
    handle_ = 0;
#else
    const int fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        ::close(fd);
        return false;
    }
    handle_ = fd;
#endif
    return true;
}

void FileLock::release() {
    if (handle_ == -1) return;
#ifdef _WIN32
    CloseHandle(reinterpret_cast<HANDLE>(handle_));
#elif !defined(__EMSCRIPTEN__)
    ::close(int(handle_));
#endif
    handle_ = -1;
}

}  // namespace surge
