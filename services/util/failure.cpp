#include "services/util/failure.h"

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <new>
#include <stdexcept>

namespace surge {

std::string attempt(const std::function<void()>& work) {
    static const char* const kNoMemory = "No hay memoria suficiente.";
    try {
        work();
        return {};
    } catch (const std::bad_alloc&) {
        return kNoMemory;
    } catch (const std::length_error&) {  // pedir un bloque imposible: para quien lo usa es lo mismo
        return kNoMemory;
    } catch (const Told& e) {
        return e.what();
    } catch (const std::filesystem::filesystem_error& e) {
        return "No se puede usar un archivo o una carpeta: " + e.code().message() + ".";
    } catch (const std::exception& e) {
        return std::string("Error interno: ") + e.what() + ".";
    } catch (...) {
        return "Error interno.";
    }
}

static std::atomic<void*> g_spare{nullptr};

void keepSpareMemory() {
    constexpr size_t kSpare = size_t(12) << 20;
    if (!g_spare.load()) {
        void* const p = std::malloc(kSpare);
        void* none = nullptr;
        if (p && !g_spare.compare_exchange_strong(none, p)) std::free(p);  // otro hilo ha llegado antes
    }
    std::set_new_handler([] {
        void* const p = g_spare.exchange(nullptr);
        if (!p) throw std::bad_alloc();
        std::free(p);  // y 'new' lo intenta otra vez
    });
}

}  // namespace surge
