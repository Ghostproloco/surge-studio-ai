// SURGE STUDIO AI - punto de entrada de la aplicacion.
// Escritorio: ventana nativa SDL2 + OpenGL 3.3 + Dear ImGui (con acoplamiento de paneles).
// Navegador (Emscripten): el mismo codigo sobre WebGL2 y Web Audio.

#include <SDL.h>
#ifdef __EMSCRIPTEN__
#include <GLES3/gl3.h>
#include <emscripten.h>
#include <emscripten/html5.h>
#else
#include <SDL_opengl.h>
#endif

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <new>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"
#include "services/jobs/job_manager.h"
#include "services/jobs/remote_work.h"
#include "services/util/failure.h"
#include "ui/app.h"
#include "ui/fx/fx.h"
#include "ui/platform/file_dialogs.h"
#include "ui/song/song_ui.h"
#include "ui/theme/theme.h"

#ifdef _WIN32
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <unistd.h>
#endif

static std::string baseDirectory() {
#ifdef __EMSCRIPTEN__
    return "/";  // los recursos van empaquetados en /assets
#else
    char* base = SDL_GetBasePath();
    std::string s = base ? base : "./";
    SDL_free(base);
    return s;
#endif
}

// Gestos tactiles (pantallas tactiles y movil):
//  - un dedo: SDL lo entrega como raton (tocar = clic, arrastrar = arrastrar);
//    deslizar en vertical fuera de la playlist y el mezclador desplaza la lista;
//  - dos dedos: desplazar = rueda (vertical y horizontal); pellizcar = zoom (Ctrl+rueda).
struct TouchGestures {
    struct Finger {
        float x, y;
    };
    std::map<SDL_FingerID, Finger> fingers;
    bool twoFinger = false;  // gesto de dos dedos en curso
    bool oneScroll = false;  // desplazamiento con un dedo en curso
    bool suppress = false;   // ignorar el raton emulado hasta levantar todos los dedos
    float startX = 0, startY = 0, lastCx = 0, lastCy = 0, lastDist = 0;
    // Lo acumulado entre fotogramas se entrega una sola vez por fotograma
    // (muchos eventos sueltos saturarian la cola de entrada de ImGui).
    float accWheelX = 0, accWheelY = 0, accZoom = 1, zoomX = 0, zoomY = 0;
    bool posPending = false;
    float posX = 0, posY = 0;
    // Mantener un dedo quieto = clic derecho (menu contextual).
    Uint32 downTicks = 0;
    bool moved = false;
    // Un dedo levantado no esta en ningun sitio: sin esto, lo ultimo que se toco sigue encendido y con su globo de ayuda encima.
    int gone = 0;  // fotogramas que faltan para retirar el raton
    static constexpr Uint32 kLongPressMs = 550;

    // Devuelve true si se ha disparado una pulsacion larga (hay que redibujar ya).
    bool flush(surge::App& app) {
        ImGuiIO& io = ImGui::GetIO();
        bool fired = false;
        if (fingers.size() == 1 && !suppress && !twoFinger && !moved && !io.WantTextInput &&
            SDL_GetTicks() - downTicks >= kLongPressMs) {
            // Se anula el clic izquierdo en curso (sin activar botones) y se envia un clic derecho.
            ImGui::ClearActiveID();
            app.cancelClick_ = true;
            io.AddMouseButtonEvent(0, false);
            io.AddMouseButtonEvent(1, true);
            io.AddMouseButtonEvent(1, false);
            suppress = true;
            fired = true;
        }
        if (posPending) io.AddMousePosEvent(posX, posY);
        posPending = false;
        if (gone > 0 && fingers.empty() && --gone == 0) io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        if (accWheelX != 0 || accWheelY != 0) io.AddMouseWheelEvent(accWheelX, accWheelY);
        accWheelX = accWheelY = 0;
        if (accZoom != 1.0f) {
            app.pinchZoom_ *= accZoom;
            app.pinchX_ = zoomX;
            app.pinchY_ = zoomY;
        }
        accZoom = 1;
        return fired;
    }

    bool waitingLongPress() const { return fingers.size() == 1 && !suppress && !twoFinger && !moved; }

    static bool isPlaylistOrMixer(ImGuiWindow* w) {
        for (; w; w = w->ParentWindow) {
            std::string n = w->Name;
            if (n.find("###playlist") != std::string::npos || n.find("###mixer") != std::string::npos) return true;
        }
        return false;
    }

    void centroid(float& cx, float& cy, float& dist) const {
        cx = cy = dist = 0;
        if (fingers.size() < 2) return;
        auto a = fingers.begin(), b = std::next(a);
        cx = (a->second.x + b->second.x) * 0.5f;
        cy = (a->second.y + b->second.y) * 0.5f;
        dist = std::hypot(a->second.x - b->second.x, a->second.y - b->second.y);
    }

    // Devuelve true si el evento no debe llegar a ImGui.
    bool process(const SDL_Event& ev, SDL_Window* window) {
        ImGuiIO& io = ImGui::GetIO();
        int ww = 1, wh = 1;
        SDL_GetWindowSize(window, &ww, &wh);
        const bool touchMouse =
            (ev.type == SDL_MOUSEMOTION && ev.motion.which == SDL_TOUCH_MOUSEID) ||
            ((ev.type == SDL_MOUSEBUTTONDOWN || ev.type == SDL_MOUSEBUTTONUP) && ev.button.which == SDL_TOUCH_MOUSEID);
        if (touchMouse) return suppress;
        if (ev.type == SDL_FINGERDOWN) {
            const float x = ev.tfinger.x * ww, y = ev.tfinger.y * wh;
            fingers[ev.tfinger.fingerId] = {x, y};
            if (fingers.size() == 1) {
                startX = lastCx = x;
                startY = lastCy = y;
                downTicks = SDL_GetTicks();
                moved = false;
            } else if (fingers.size() == 2) {
                // Empieza un gesto de dos dedos: se suelta el clic del primer dedo.
                twoFinger = true;
                oneScroll = false;
                suppress = true;
                io.AddMouseButtonEvent(0, false);
                centroid(lastCx, lastCy, lastDist);
                posPending = true;
                posX = lastCx;
                posY = lastCy;
            }
            return false;
        }
        if (ev.type == SDL_FINGERUP) {
            fingers.erase(ev.tfinger.fingerId);
            if (fingers.size() < 2) twoFinger = false;
            if (fingers.empty()) {
                oneScroll = false;
                suppress = false;
                gone = 4;  // primero, que acabe de atenderse el toque
            }
            return false;
        }
        if (ev.type != SDL_FINGERMOTION) return false;
        auto it = fingers.find(ev.tfinger.fingerId);
        if (it == fingers.end()) return false;
        it->second = {ev.tfinger.x * ww, ev.tfinger.y * wh};
        const float fs = ImGui::GetFontSize() > 0 ? ImGui::GetFontSize() : 15.0f;
        if (twoFinger && fingers.size() >= 2) {
            float cx, cy, d;
            centroid(cx, cy, d);
            const float dx = cx - lastCx, dy = cy - lastCy;
            posPending = true;
            posX = cx;
            posY = cy;
            accWheelX += dx / (4 * fs);
            accWheelY += dy / (4 * fs);
            if (lastDist > 1 && d > 1) {
                accZoom *= d / lastDist;
                zoomX = cx;
                zoomY = cy;
            }
            lastDist = d;
            lastCx = cx;
            lastCy = cy;
            return false;
        }
        if (fingers.size() == 1) {
            const float x = it->second.x, y = it->second.y;
            if (std::hypot(x - startX, y - startY) > 10) moved = true;
            if (!oneScroll && !suppress) {
                ImGuiContext& g = *GImGui;
                const float mdx = x - startX, mdy = y - startY;
                if (std::fabs(mdy) > 14 && std::fabs(mdy) > 2 * std::fabs(mdx) && !isPlaylistOrMixer(g.HoveredWindow) &&
                    !io.WantTextInput) {
                    // Deslizar en vertical: se cancela el clic y se desplaza. Los menus actuan al soltar, asi que se suelta fuera.
                    oneScroll = true;
                    suppress = true;
                    ImGui::ClearActiveID();
                    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
                    io.AddMouseButtonEvent(0, false);
                    io.AddMousePosEvent(x, y);
                    lastCy = y;
                }
            }
            if (oneScroll) {
                const float dy = y - lastCy;
                accWheelY += dy / (5 * fs);
                lastCy = y;
            }
        }
        return false;
    }
};

struct MainLoop {
    SDL_Window* window = nullptr;
    SDL_GLContext gl = nullptr;
    surge::App* app = nullptr;
    std::vector<std::string> droppedFiles, startupFiles;
    TouchGestures touch;
    int busyFrames = 3;
    double lastInput = 0;  // ms del ultimo evento
    bool running = true;
    bool broken = false;   // ha fallado tantas veces que no se puede seguir: ya se ha guardado y se ha dicho
    bool glLost = false;   // el navegador ha retirado la tarjeta grafica (le pasa a los moviles al cambiar de app)

    // Un fallo a mitad de cualquier cosa (sin memoria, un archivo imposible) no cierra ni congela el programa: se dice y se
    // sigue. Si falla una y otra vez, se guarda lo que haya y se para con una explicacion.
    void guard(const std::function<void()>& work) {
        if (broken) return;
        if (const std::string why = surge::attempt(work); !why.empty()) failed(why);
    }
    void failed(const std::string& why) {
        bool go = false;
        surge::attempt([&] { go = app->frameFailed(why); });
        busyFrames = 10;
        if (!go) giveUp(why);
    }
    void giveUp(const std::string& why) {
        broken = true;
        running = false;
        bool saved = false;
        surge::attempt([&] { saved = app->autosaveTick(true); });
#ifdef __EMSCRIPTEN__
        emscripten_cancel_main_loop();
        EM_ASM({ if (window.surgeWeb && window.surgeWeb.stopped) window.surgeWeb.stopped(UTF8ToString($0), $1); }, why.c_str(), int(saved));
#else
        const std::string text = "SURGE STUDIO AI ha fallado varias veces seguidas y no puede seguir.\n" + why + "\n\n" +
                                 (saved ? "Lo que tenías sin guardar está en la copia automática: al abrirlo otra vez te la ofrecerá."
                                        : "No se ha podido guardar una última copia. Al abrirlo otra vez te ofrecerá la anterior, si la hay.");
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "SURGE STUDIO AI", text.c_str(), window);
        std::_Exit(1);  // sin cierre limpio, a proposito: asi la proxima vez se ofrece la copia
#endif
    }

    bool idle() const {
        return !app->engine_.isPlaying() && !app->engine_.playRequested() &&
               !app->engine_.previewActive() && ImGui::GetCurrentContext()->InputEventsQueue.Size == 0 &&
               busyFrames == 0 && later.empty() && !touch.waitingLongPress() && !app->needsContinuousFrames();
    }

    // Ctrl+V pulsado deprisa con el ordenador cargado: si la letra y el soltar Ctrl caen en el mismo fotograma, ImGui ve la
    // letra sin Ctrl y el atajo se pierde. Soltar Ctrl, Mayús o Alt espera al fotograma siguiente, y con ello lo que venga
    // detrás, para no cambiar el orden.
    std::vector<SDL_Event> later;
    bool pressed = false;   // hay una letra pulsada que ningún fotograma ha visto todavía
    static bool modifier(SDL_Keycode k) {
        return k == SDLK_LCTRL || k == SDLK_RCTRL || k == SDLK_LSHIFT || k == SDLK_RSHIFT || k == SDLK_LALT || k == SDLK_RALT || k == SDLK_LGUI || k == SDLK_RGUI;
    }
    void feed(SDL_Event& ev) {
        if (!later.empty() || (pressed && ev.type == SDL_KEYUP && modifier(ev.key.keysym.sym))) return later.push_back(ev);
        if (ev.type == SDL_KEYDOWN && !modifier(ev.key.keysym.sym)) pressed = true;
        handle(ev);
    }
    void resume() {   // antes de atender lo nuevo
        if (ImGui::GetCurrentContext()->InputEventsQueue.Size > 0) return;
        pressed = false;
        std::vector<SDL_Event> old;
        old.swap(later);
        for (SDL_Event& ev : old) feed(ev);
    }

    // Milisegundos que se puede esperar a un evento antes del fotograma siguiente.
    //   0    suena, se graba, se arrastra o hay una transicion: al ritmo de la pantalla
    //   33   solo se mueve la luz de ambiente, hay un aviso o acaba de haber un gesto (globos de ayuda)
    //   60   hay un trabajo en marcha y nadie toca nada: basta para las barras, y el ordenador queda para el trabajo
    //   250  reposo: cuatro fotogramas por segundo (avisos de tareas, autoguardado)
    int waitMs(double now) const {
        const bool working = app->jobs_.working();
#ifdef __EMSCRIPTEN__
        if (working) return 0;  // en el navegador los trabajos avanzan con los fotogramas
#endif
        if (!idle() || surge::fx::need() == surge::fx::Need::Smooth) return 0;
        if (working && now - lastInput > 1500) return 60;
        if (surge::fx::need() == surge::fx::Need::Ambient || app->toastsVisible() || now - lastInput < 900) return 33;
        return 250;
    }

    void handle(SDL_Event& ev) {
        if (touch.process(ev, window)) return;
        ImGui_ImplSDL2_ProcessEvent(&ev);
        if (ev.type == SDL_QUIT || (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_CLOSE &&
                                    ev.window.windowID == SDL_GetWindowID(window))) {
            if (app->requestQuit()) running = false;
            else if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) SDL_RestoreWindow(window), SDL_RaiseWindow(window);   // que se vea la pregunta
        }
        // Varios archivos soltados a la vez llegan entre DROPBEGIN y
        // DROPCOMPLETE: se importan juntos para conservar su orden.
        if (ev.type == SDL_DROPBEGIN) droppedFiles.clear();
        if (ev.type == SDL_DROPFILE) {
            droppedFiles.emplace_back(ev.drop.file);
            SDL_free(ev.drop.file);
        }
        if (ev.type == SDL_DROPCOMPLETE && !droppedFiles.empty()) {
            // Mientras se arrastra desde otra ventana, el sistema no dice por donde va el raton.
            int gx = 0, gy = 0, wx = 0, wy = 0;
            SDL_GetGlobalMouseState(&gx, &gy);
            SDL_GetWindowPosition(window, &wx, &wy);
            app->aimDrop(float(gx - wx), float(gy - wy));
            app->onDropFiles(droppedFiles);
            droppedFiles.clear();
        }
    }

    // Un fotograma que se corta a medias deja ventanas y colores abiertos: se cierran para poder terminarlo.
    static void closeHalfDrawn() {
        ImGuiIO& io = ImGui::GetIO();
        const bool check = io.ConfigErrorRecoveryEnableAssert, tip = io.ConfigErrorRecoveryEnableTooltip;
        io.ConfigErrorRecoveryEnableAssert = io.ConfigErrorRecoveryEnableTooltip = false;
        ImGui::ErrorRecoveryTryToRecoverState(&ImGui::GetCurrentContext()->StackSizesInNewFrame);
        io.ConfigErrorRecoveryEnableAssert = check;
        io.ConfigErrorRecoveryEnableTooltip = tip;
    }

    void render() {
        if (touch.flush(*app)) busyFrames = 10;
        if (app->needsFontRebuild() && !glLost) {
            ImGui_ImplOpenGL3_DestroyFontsTexture();
            app->rebuildFonts();
            ImGui_ImplOpenGL3_CreateFontsTexture();
        }
        app->beforeNewFrame();
        if (!glLost) ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        if (const std::string why = surge::attempt([this] { app->frame(); }); !why.empty()) {
            closeHalfDrawn();
            failed(why);
            if (broken) return;
            surge::attempt([this] { app->drawLateToasts(); });
        }
        ImGui::Render();
        if (glLost) return;  // sin grafica no se dibuja, pero lo que se graba, los trabajos y la copia automatica siguen
        surge::fx::decorate(ImGui::GetDrawData());
        int dw, dh;
        SDL_GL_GetDrawableSize(window, &dw, &dh);
        glViewport(0, 0, dw, dh);
        const ImVec4 bg = surge::theme::vec(surge::theme::kBg);
        glClearColor(bg.x, bg.y, bg.z, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(window);
        if (!startupFiles.empty()) {
            app->onDropFiles(startupFiles);
            startupFiles.clear();
        }
    }

#ifdef __EMSCRIPTEN__
    // Un paso por fotograma del navegador. En reposo apenas se redibuja (ahorra bateria).
    double lastFrame = 0;
    int lastW = 0, lastH = 0;
    void webStep() {
        // La pagina cambia de tamano (girar el movil, redimensionar): se ajusta la ventana.
        double cw = 0, ch = 0;
        emscripten_get_element_css_size("#canvas", &cw, &ch);
        if (int(cw) != lastW || int(ch) != lastH) {
            lastW = int(cw);
            lastH = int(ch);
            if (lastW > 0 && lastH > 0) SDL_SetWindowSize(window, lastW, lastH);
            busyFrames = 3;
        }
        SDL_Event ev;
        bool any = !later.empty();
        resume();
        while (SDL_PollEvent(&ev)) {
            feed(ev);
            any = true;
        }
        // Tras cualquier evento se dibujan varios fotogramas seguidos: ImGui necesita
        // uno o dos para asentar los cambios (cerrar un dialogo, soltar un boton).
        const double now = emscripten_get_now();
        if (any) busyFrames = 10, lastInput = now;
        if (const int w = waitMs(now); w > 0 && now - lastFrame < w - 4) return;
        if (busyFrames > 0) --busyFrames;
        lastFrame = now;
        render();
        app->frameWork_ = (emscripten_get_now() - now) / 1000;
    }
#endif
};

#ifdef __EMSCRIPTEN__
static MainLoop* g_loop = nullptr;
extern "C" {
// Funciones que llama la pagina (window.surgeWeb).
// 'drop': el numero que se le dio a surge_web_drop_at; 0 si se han elegido en el selector. 'song': la cancion que habia al pedirlo.
EMSCRIPTEN_KEEPALIVE void surge_web_import(const char* listUtf8, int drop, int song) {
    if (!g_loop || !listUtf8) return;
    std::vector<std::string> files;
    std::string cur;
    for (const char* p = listUtf8;; ++p) {
        if (*p == '\n' || *p == 0) {
            if (!cur.empty()) files.push_back(cur);
            cur.clear();
            if (*p == 0) break;
        } else {
            cur += *p;
        }
    }
    if (files.empty()) return;
    g_loop->guard([&] { g_loop->app->onArrived(files, drop, song); });
    g_loop->busyFrames = 10;
}
// Donde se han soltado. Los archivos llegan despues, con surge_web_import: el navegador los copia antes.
EMSCRIPTEN_KEEPALIVE void surge_web_drop_at(float x, float y, int drop) {
    if (!g_loop) return;
    g_loop->guard([&] { g_loop->app->aimDrop(x, y, drop); });
    g_loop->busyFrames = 10;
}
EMSCRIPTEN_KEEPALIVE int surge_web_song() { return g_loop && !g_loop->broken ? g_loop->app->songNo_ : 0; }
// Avisos de la pagina ("x.docx no es un audio..."): nivel 0 normal, 1 amarillo, 2 rojo.
EMSCRIPTEN_KEEPALIVE void surge_web_notice(const char* textUtf8, int level) {
    if (!g_loop || !textUtf8) return;
    g_loop->guard([&] { g_loop->app->toast(textUtf8, level == 2 ? surge::theme::kRed : level == 1 ? surge::theme::kYellow : surge::theme::kViolet, 8); });
    g_loop->busyFrames = 10;
}
// ---- En el trabajador (web/obrero.js): otra copia de este programa, sin main() ni pantalla, que hace un encargo y se va.
static surge::remote::Pack g_answer;
static std::atomic<double> g_workProgress{0};
// Sitio para el audio del encargo. Los canales van seguidos en memoria, y despues se reparten.
static std::vector<float> g_orderRaw;
static int g_orderChannels = 0;
EMSCRIPTEN_KEEPALIVE float* surge_work_room(int channels, int frames) {
    g_orderChannels = channels;
    g_orderRaw.assign(size_t(channels) * size_t(frames), 0.0f);
    return g_orderRaw.data();
}
EMSCRIPTEN_KEEPALIVE int surge_work(const char* kind, const char* text, int rate) {
    surge::remote::Pack order{text, nullptr};
    if (g_orderChannels > 0) {
        const size_t frames = g_orderRaw.size() / size_t(g_orderChannels);
        const auto a = std::make_shared<surge::AudioBuffer>();
        a->sampleRate = rate;
        a->frames = int64_t(frames);
        if (g_orderChannels == 1) a->channels.push_back(std::move(g_orderRaw));  // sin copia: puede ser largo
        else for (int c = 0; c < g_orderChannels; ++c) a->channels.emplace_back(g_orderRaw.begin() + long(size_t(c) * frames), g_orderRaw.begin() + long(size_t(c + 1) * frames));
        g_orderRaw = {};
        order.audio = a;
    }
    surge::onPulse = [] { EM_ASM({ if (self.surgeProgress) self.surgeProgress($0); }, g_workProgress.load()); };
    const std::string why = surge::attempt([&] { g_answer = surge::remote::run(kind, order, &g_workProgress); });
    if (!why.empty()) g_answer = {why, nullptr};
    return why.empty() ? 1 : 0;
}
EMSCRIPTEN_KEEPALIVE const char* surge_work_text() { return g_answer.text.c_str(); }
EMSCRIPTEN_KEEPALIVE int surge_work_channels() { return g_answer.audio ? g_answer.audio->numChannels() : 0; }
EMSCRIPTEN_KEEPALIVE int surge_work_frames() { return g_answer.audio ? int(g_answer.audio->frames) : 0; }
EMSCRIPTEN_KEEPALIVE int surge_work_rate() { return g_answer.audio ? g_answer.audio->sampleRate : 0; }
EMSCRIPTEN_KEEPALIVE const float* surge_work_audio(int c) { return g_answer.audio->channel(c); }

// Hay algo que se perderia al cerrar.
EMSCRIPTEN_KEEPALIVE int surge_web_is_dirty() {
    return g_loop && !g_loop->broken && (g_loop->app->isDirty() || g_loop->app->rec_.active || g_loop->app->storagePending()) ? 1 : 0;
}
// Se esta preparando un archivo para descargarlo: si se cierra la pagina, no llega.
EMSCRIPTEN_KEEPALIVE int surge_web_exporting() {
    return g_loop && !g_loop->broken && (g_loop->app->export_.running || g_loop->app->export_.waiting || g_loop->app->zipping_) ? 1 : 0;
}
// Trabajos en marcha: mientras los haya, la pagina no deja que el movil se duerma.
EMSCRIPTEN_KEEPALIVE int surge_web_jobs() { return g_loop && !g_loop->broken ? int(g_loop->app->jobs_.active().size()) : 0; }
// Se esta grabando: la toma crece todo el rato, y no hay que mandarla entera al navegador cada minuto.
EMSCRIPTEN_KEEPALIVE int surge_web_recording() { return g_loop && !g_loop->broken && g_loop->app->rec_.active ? 1 : 0; }
// La pagina se esconde o se cierra: la copia automatica, ya. Dice si la hay.
EMSCRIPTEN_KEEPALIVE int surge_web_autosave() {
    bool ok = false;
    if (g_loop) g_loop->guard([&] {
        g_loop->app->settingsTick(true);
        surge::songui::saveDraft(*g_loop->app);
        ok = g_loop->app->settings_.autosaveMinutes > 0 && g_loop->app->autosaveTick(true);
    });
    return ok ? 1 : 0;
}
// Escondida no hay fotogramas, pero la grabacion, los trabajos y la copia automatica siguen: la pagina llama aqui cada segundo.
EMSCRIPTEN_KEEPALIVE void surge_web_tick() {
    if (!g_loop || g_loop->broken) return;
    g_loop->busyFrames = 2;
    // Tapada, no hay a quien atender y el navegador solo despierta la pagina una vez por segundo: un trabajo largo usa casi todo. Si
    // suena o se graba, no: el sonido sale de este mismo hilo.
    g_loop->app->jobSlice_ = g_loop->app->engine_.isPlaying() || g_loop->app->rec_.active ? 0.02 : 0.8;
    g_loop->guard([] { g_loop->webStep(); });
    g_loop->app->jobSlice_ = 0.03;
}
// Un fotograma ya, para que un atajo se note al momento, sin dar mas tiempo a los trabajos.
EMSCRIPTEN_KEEPALIVE void surge_web_frame() {
    if (!g_loop || g_loop->broken) return;
    g_loop->busyFrames = 2;
    g_loop->guard([] { g_loop->webStep(); });
}
// El navegador ha terminado de guardar todo lo pedido hasta 'ticket' (0 bien, 1 no queda sitio, 2 otro fallo).
EMSCRIPTEN_KEEPALIVE void surge_web_saved(int ticket, int code, const char* what) {
    surge::platform::storageDone(ticket, code, what ? what : "");
    if (g_loop) g_loop->busyFrames = std::max(g_loop->busyFrames, 3);
}
// El navegador retira la grafica (0) o la devuelve (1): todo lo que habia en ella hay que mandarlo otra vez.
EMSCRIPTEN_KEEPALIVE void surge_web_gl(int back) {
    if (!g_loop || g_loop->broken) return;
    g_loop->glLost = !back;
    if (!back) return;
    // Solo lo que vivia en la grafica. Con Shutdown() ImGui olvida ademas cual es su ventana, y ya no atiende ni al raton ni a las teclas.
    g_loop->guard([] {
        ImGui_ImplOpenGL3_DestroyDeviceObjects();
        ImGui_ImplOpenGL3_CreateDeviceObjects();
    });
    g_loop->busyFrames = 10;
}
// Texto que llega del portapapeles del sistema. Lo pega el estudio en el campo que tenga el cursor.
EMSCRIPTEN_KEEPALIVE void surge_web_clipboard(const char* textUtf8) {
    if (textUtf8) surge::platform::webSetClipboard(textUtf8);
}
EMSCRIPTEN_KEEPALIVE int surge_web_wants_text() {
    return ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput ? 1 : 0;
}
EMSCRIPTEN_KEEPALIVE void surge_web_wake() {
    if (g_loop) g_loop->busyFrames = 3;
}
}
static void webStepThunk(void* p) {
    MainLoop* const l = static_cast<MainLoop*>(p);
    l->guard([l] { l->webStep(); });
}
#endif

int main(int argc, char** argv) {
    static MainLoop loop;  // static: en el navegador sigue viva tras salir de main
    surge::keepSpareMemory();
    // Archivos pasados al ejecutable ("Abrir con", arrastrar sobre el .exe).
    // SDL2main entrega argv en UTF-8 tambien en Windows.
    for (int i = 1; i < argc; ++i)
        if (argv[i] && argv[i][0] != '-') loop.startupFiles.emplace_back(argv[i]);
    // Los procesos de ayuda (voces, enlaces) miran este numero y se cierran si el programa se cierra de golpe.
#ifdef _WIN32
    SDL_setenv("SURGE_APP_PID", std::to_string(GetCurrentProcessId()).c_str(), 1);
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
#elif !defined(__EMSCRIPTEN__)
    SDL_setenv("SURGE_APP_PID", std::to_string(getpid()).c_str(), 1);
#endif
    SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER | SDL_INIT_EVENTS) != 0) {
        std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "SURGE STUDIO AI",
                                 "No se pudo iniciar el sistema de ventanas.", nullptr);
        return 1;
    }

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
#ifdef __EMSCRIPTEN__
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    const char* glslVersion = "#version 300 es";
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    const char* glslVersion = "#version 330 core";
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

#ifdef _WIN32
    float dpi = 96.0f;
    if (SDL_GetDisplayDPI(0, &dpi, nullptr, nullptr) != 0 || dpi <= 0) dpi = 96.0f;
    float dpiScale = dpi / 96.0f;
#else
    float dpiScale = 1.0f;  // Linux: el escalado lo gestiona el usuario; web: lo aplica el navegador
#endif
#ifdef __EMSCRIPTEN__
    // El lienzo ocupa toda la pagina; la densidad de pixeles la aplica SDL (ALLOW_HIGHDPI).
    double cssW = 0, cssH = 0;
    emscripten_get_element_css_size("#canvas", &cssW, &cssH);
    int w = std::max(300, int(cssW)), h = std::max(300, int(cssH));
#else
    SDL_Rect usable{0, 0, 1600, 900};
    SDL_GetDisplayUsableBounds(0, &usable);
    int w = std::min(usable.w, int(1600 * dpiScale)), h = std::min(usable.h, int(940 * dpiScale));
#endif
    loop.window = SDL_CreateWindow("SURGE STUDIO AI", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h,
                                   SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    SDL_Window* window = loop.window;
    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "SURGE STUDIO AI",
                                 "No se pudo crear la ventana (OpenGL 3.3 necesario).", nullptr);
        return 1;
    }
#ifndef __EMSCRIPTEN__
    SDL_SetWindowMinimumSize(window, 1024, 640);
    if (w >= usable.w - 40) SDL_MaximizeWindow(window);
#endif
    loop.gl = SDL_GL_CreateContext(window);
    if (!loop.gl) {
        std::fprintf(stderr, "SDL_GL_CreateContext: %s\n", SDL_GetError());
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "SURGE STUDIO AI",
                                 "Tu tarjeta gráfica o su controlador no ofrece OpenGL 3.3.", window);
        return 1;
    }
    SDL_GL_MakeCurrent(window, loop.gl);
    SDL_GL_SetSwapInterval(1);

    IMGUI_CHECKVERSION();
    // ImGui no mira si le han dado la memoria. Asi, si falta, salta como en el resto del programa y se puede seguir.
    ImGui::SetAllocatorFunctions([](size_t n, void*) { return ::operator new(n); }, [](void* p, void*) { ::operator delete(p); });
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
    io.ConfigDebugHighlightIdConflicts = std::getenv("SURGE_UI_CHECK") != nullptr;  // aviso para quien programa, no para quien usa
    io.ConfigWindowsMoveFromTitleBarOnly = true;
    io.ConfigDockingWithShift = false;
    io.MouseDoubleClickTime = 0.45f;  // como en Windows: con 0,3 s, un ordenador cargado se lo pierde

    ImGui_ImplSDL2_InitForOpenGL(window, loop.gl);
    ImGui_ImplOpenGL3_Init(glslVersion);
#ifndef __EMSCRIPTEN__
    // Los cuadros de texto quitan los tabuladores de lo que se pega y juntan las palabras: que lleguen como espacios.
    static const auto fromSystem = ImGui::GetPlatformIO().Platform_GetClipboardTextFn;
    ImGui::GetPlatformIO().Platform_GetClipboardTextFn = [](ImGuiContext* c) -> const char* {
        static std::string clean;
        const char* const text = fromSystem ? fromSystem(c) : nullptr;
        if (!text) return nullptr;
        clean = text;
        std::replace(clean.begin(), clean.end(), '\t', ' ');
        return clean.c_str();
    };
#endif

    const std::string base = baseDirectory();
    static surge::App app(window, base + "assets", base);
    loop.app = &app;
    surge::platform::onWait = [] { app.captureTick(); };
#ifdef _WIN32
    // Mover la ventana o tener abierto un cuadro del sistema para el programa, pero Windows sigue repartiendo sus avisos: con un
    // reloj, lo que entra por el microfono se sigue recogiendo.
    SetTimer(nullptr, 0, 100, [](HWND, UINT, UINT_PTR, DWORD) { surge::platform::onWait(); });
#endif
    app.dpiScale_ = dpiScale;
#ifdef __EMSCRIPTEN__
    {
        int dw = 0, dh = 0;
        SDL_GL_GetDrawableSize(window, &dw, &dh);
        app.fontRasterScale_ = std::clamp(float(dw) / float(std::max(1, w)), 1.0f, 2.0f);
    }
#endif
    const GLubyte* renderer = glGetString(GL_RENDERER);
    app.glRenderer_ = renderer ? reinterpret_cast<const char*>(renderer) : "";
    app.init();

#ifdef __EMSCRIPTEN__
    surge::platform::webShareClipboard();
    g_loop = &loop;
    EM_ASM({
        if (window.surgeWeb && window.surgeWeb.ready) window.surgeWeb.ready();
    });
    emscripten_set_main_loop_arg(webStepThunk, &loop, 0, false);
    return 0;
#else
    while (loop.running) {
        SDL_Event ev;
        // En reposo se espera a eventos (no gasta CPU). Pero ImGui reparte
        // las pulsaciones en varios fotogramas: mientras queden en su cola,
        // o justo despues de un evento, se siguen dibujando fotogramas.
        loop.guard([] { loop.resume(); });
        const int wait = loop.waitMs(double(SDL_GetTicks()));
        if (loop.busyFrames > 0) --loop.busyFrames;
        bool got = wait > 0 ? SDL_WaitEventTimeout(&ev, wait) : SDL_PollEvent(&ev);
        if (got) loop.busyFrames = 3, loop.lastInput = double(SDL_GetTicks());
        while (got) {
            loop.guard([&] { loop.feed(ev); });
            got = SDL_PollEvent(&ev);
        }
        if (app.quitConfirmed()) loop.running = false;
        if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) {
            loop.guard([] { loop.app->backstage(); });  // se puede estar grabando mientras se lee la letra en otra ventana
            SDL_Delay(30);
            continue;
        }
        const Uint64 start = SDL_GetPerformanceCounter();
        loop.guard([] { loop.render(); });
        // Sin sincronia vertical (el controlador la quita, un escritorio remoto) dibujaria sin limite: como mucho, 160 por segundo.
        const double ms = 1000.0 * double(SDL_GetPerformanceCounter() - start) / double(SDL_GetPerformanceFrequency());
        if (ms < 6) SDL_Delay(Uint32(6 - ms));
    }

    app.shutdown();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DeleteContext(loop.gl);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
#endif
}
