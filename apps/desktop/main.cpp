// SURGE STUDIO AI - punto de entrada de la aplicacion de escritorio.
// Ventana nativa SDL2 + OpenGL 3 + Dear ImGui (con acoplamiento de paneles).

#include <SDL.h>
#include <SDL_opengl.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"
#include "ui/app.h"
#include "ui/theme/theme.h"

#ifdef _WIN32
#include <windows.h>
#endif

static std::string baseDirectory() {
    char* base = SDL_GetBasePath();
    std::string s = base ? base : "./";
    SDL_free(base);
    return s;
}

int main(int argc, char** argv) {
    // Archivos pasados al ejecutable ("Abrir con", arrastrar sobre el .exe).
    // SDL2main entrega argv en UTF-8 tambien en Windows.
    std::vector<std::string> startupFiles;
    for (int i = 1; i < argc; ++i)
        if (argv[i] && argv[i][0] != '-') startupFiles.emplace_back(argv[i]);
#ifdef _WIN32
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
#endif
    SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_EVENTS) != 0) {
        std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "SURGE STUDIO AI",
                                 "No se pudo iniciar el sistema de ventanas.", nullptr);
        return 1;
    }

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    const char* glslVersion = "#version 330 core";

    float dpi = 96.0f;
    if (SDL_GetDisplayDPI(0, &dpi, nullptr, nullptr) != 0 || dpi <= 0) dpi = 96.0f;
#ifdef _WIN32
    float dpiScale = dpi / 96.0f;
#else
    float dpiScale = 1.0f;  // en Linux el escalado lo gestiona el usuario en Preferencias
#endif
    SDL_Rect usable{0, 0, 1600, 900};
    SDL_GetDisplayUsableBounds(0, &usable);
    int w = std::min(usable.w, int(1600 * dpiScale)), h = std::min(usable.h, int(940 * dpiScale));
    SDL_Window* window = SDL_CreateWindow(
        "SURGE STUDIO AI", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h,
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "SURGE STUDIO AI",
                                 "No se pudo crear la ventana (OpenGL 3.3 necesario).", nullptr);
        return 1;
    }
    SDL_SetWindowMinimumSize(window, 1024, 640);
    if (w >= usable.w - 40) SDL_MaximizeWindow(window);
    SDL_GLContext gl = SDL_GL_CreateContext(window);
    if (!gl) {
        std::fprintf(stderr, "SDL_GL_CreateContext: %s\n", SDL_GetError());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "SURGE STUDIO AI",
                                 "Tu tarjeta grafica o su controlador no ofrece OpenGL 3.3.", window);
        return 1;
    }
    SDL_GL_MakeCurrent(window, gl);
    SDL_GL_SetSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
    io.ConfigWindowsMoveFromTitleBarOnly = true;
    io.ConfigDockingWithShift = false;

    ImGui_ImplSDL2_InitForOpenGL(window, gl);
    ImGui_ImplOpenGL3_Init(glslVersion);

    const std::string base = baseDirectory();
    surge::App app(window, base + "assets", base);
    app.dpiScale_ = dpiScale;
    app.glRenderer_ = reinterpret_cast<const char*>(glGetString(GL_RENDERER) ? glGetString(GL_RENDERER) : (const GLubyte*)"");
    app.init();

    std::vector<std::string> droppedFiles;
    int busyFrames = 3;
    bool running = true;
    while (running) {
        SDL_Event ev;
        // En reposo se espera a eventos (no gasta CPU). Pero ImGui reparte
        // las pulsaciones en varios fotogramas: mientras queden en su cola,
        // o justo despues de un evento, se siguen dibujando fotogramas.
        bool idle = !app.engine_.isPlaying() && !app.engine_.playRequested() && !app.jobs_.busy() &&
                    !app.engine_.previewActive() && ImGui::GetCurrentContext()->InputEventsQueue.Size == 0 &&
                    busyFrames == 0;
        if (busyFrames > 0) --busyFrames;
        bool got = idle ? SDL_WaitEventTimeout(&ev, 50) : SDL_PollEvent(&ev);
        if (got) busyFrames = 3;
        while (got) {
            ImGui_ImplSDL2_ProcessEvent(&ev);
            if (ev.type == SDL_QUIT ||
                (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE &&
                 ev.window.windowID == SDL_GetWindowID(window))) {
                if (app.requestQuit()) running = false;
            }
            // Varios archivos soltados a la vez llegan entre DROPBEGIN y
            // DROPCOMPLETE: se importan juntos para conservar su orden.
            if (ev.type == SDL_DROPBEGIN) droppedFiles.clear();
            if (ev.type == SDL_DROPFILE) {
                droppedFiles.emplace_back(ev.drop.file);
                SDL_free(ev.drop.file);
            }
            if (ev.type == SDL_DROPCOMPLETE && !droppedFiles.empty()) {
                app.onDropFiles(droppedFiles);
                droppedFiles.clear();
            }
            got = SDL_PollEvent(&ev);
        }
        if (app.quitConfirmed()) running = false;
        if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) {
            SDL_Delay(30);
            continue;
        }
        if (app.needsFontRebuild()) {
            ImGui_ImplOpenGL3_DestroyFontsTexture();
            app.rebuildFonts();
            ImGui_ImplOpenGL3_CreateFontsTexture();
        }
        app.beforeNewFrame();
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        app.frame();
        ImGui::Render();
        int dw, dh;
        SDL_GL_GetDrawableSize(window, &dw, &dh);
        glViewport(0, 0, dw, dh);
        glClearColor(0.043f, 0.051f, 0.071f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(window);
        if (!startupFiles.empty()) {
            app.onDropFiles(startupFiles);
            startupFiles.clear();
        }
    }

    app.shutdown();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DeleteContext(gl);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
