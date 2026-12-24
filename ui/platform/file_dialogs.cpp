#include "ui/platform/file_dialogs.h"

#include "engine/audio/audio_buffer.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <utility>

#include "imgui.h"

#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shobjidl.h>
#elif defined(__EMSCRIPTEN__)
#include <emscripten.h>

#include "imgui.h"
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace surge::platform {

std::function<void()> onWait;
[[maybe_unused]] static const std::thread::id g_mainThread = std::this_thread::get_id();

#ifdef _WIN32

static std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

static std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

static DialogResult openDialog(const std::wstring& title, const wchar_t* filter, bool multiple) {
    DialogResult r;
    std::wstring buf(65536, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = DWORD(buf.size());
    ofn.lpstrTitle = title.c_str();
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
                (multiple ? OFN_ALLOWMULTISELECT : 0);
    if (!GetOpenFileNameW(&ofn)) return r;
    r.accepted = true;
    const wchar_t* p = buf.c_str();
    std::wstring first = p;
    p += first.size() + 1;
    if (*p == 0) {
        r.paths.push_back(narrow(first));
    } else {
        while (*p) {
            std::wstring name = p;
            r.paths.push_back(narrow(first + L"\\" + name));
            p += name.size() + 1;
        }
    }
    return r;
}

DialogResult openAudioFiles(const std::string& title, bool multiple) {
    return openDialog(widen(title),
                      L"Audio, vídeo, MIDI y ZIP\0*.wav;*.wave;*.aif;*.aiff;*.aifc;*.flac;*.mp3;*.m4a;*.aac;*.ogg;*.oga;*.opus;*.wma;*.mp4;*.m4v;"
                      L"*.mov;*.webm;*.mkv;*.mid;*.midi;*.zip\0Todos los archivos\0*.*\0",
                      multiple);
}

DialogResult openProjectFile() {
    return openDialog(L"Abrir proyecto", L"Proyecto SURGE (*.surge)\0*.surge\0", false);
}

DialogResult openLyricsFile() {
    return openDialog(L"Importar letra", L"Letra (LRC, TXT)\0*.lrc;*.txt\0Todos los archivos\0*.*\0", false);
}

DialogResult openMidiFile() {
    return openDialog(L"Importar MIDI", L"Archivo MIDI (*.mid, *.midi)\0*.mid;*.midi\0Todos los archivos\0*.*\0", false);
}

DialogResult openAnyFile(const std::string& title, const std::string& filterName, const std::vector<std::string>& extensions, bool multiple) {
    std::wstring filter;
    if (!extensions.empty()) {
        filter = widen(filterName);
        filter.push_back(L'\0');
        for (size_t i = 0; i < extensions.size(); ++i) filter += (i ? L";*." : L"*.") + widen(extensions[i]);
        filter.push_back(L'\0');
    }
    filter += L"Todos los archivos";
    filter.push_back(L'\0');
    filter += L"*.*";
    filter.push_back(L'\0');
    return openDialog(widen(title), filter.c_str(), multiple);
}

void keepAwake(bool on) { SetThreadExecutionState(on ? ES_CONTINUOUS | ES_SYSTEM_REQUIRED : ES_CONTINUOUS); }

DialogResult saveFile(const std::string& title, const std::string& defaultName, const std::string& filterName,
                      const std::string& extension) {
    DialogResult r;
    std::wstring buf(4096, L'\0');
    std::wstring def = widen(defaultName);
    def.copy(buf.data(), std::min(def.size(), buf.size() - 1));
    std::wstring filter = widen(filterName) + L" (*." + widen(extension) + L")";
    filter.push_back(L'\0');
    filter += L"*." + widen(extension);
    filter.push_back(L'\0');
    filter.push_back(L'\0');
    std::wstring wext = widen(extension);
    std::wstring wtitle = widen(title);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = filter.c_str();
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = DWORD(buf.size());
    ofn.lpstrTitle = wtitle.c_str();
    ofn.lpstrDefExt = wext.c_str();
    ofn.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return r;
    r.accepted = true;
    r.paths.push_back(narrow(buf.c_str()));
    return r;
}

DialogResult pickFolder(const std::string& title, const std::string& initialDir) {
    DialogResult r;
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    bool uninit = SUCCEEDED(hr);
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL, IID_IFileOpenDialog,
                                   reinterpret_cast<void**>(&dlg)))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        std::wstring wt = widen(title);
        dlg->SetTitle(wt.c_str());
        if (!initialDir.empty()) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(widen(initialDir).c_str(), nullptr, IID_IShellItem,
                                                      reinterpret_cast<void**>(&item)))) {
                dlg->SetFolder(item);
                item->Release();
            }
        }
        if (SUCCEEDED(dlg->Show(GetActiveWindow()))) {
            IShellItem* res = nullptr;
            if (SUCCEEDED(dlg->GetResult(&res))) {
                PWSTR path = nullptr;
                if (SUCCEEDED(res->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                    r.accepted = true;
                    r.paths.push_back(narrow(path));
                    CoTaskMemFree(path);
                }
                res->Release();
            }
        }
        dlg->Release();
    } else {
        r.available = false;
    }
    if (uninit) CoUninitialize();
    return r;
}

void revealInFileManager(const std::string& path) {
    ShellExecuteW(nullptr, L"open", widen(path).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void openUrl(const std::string& url) { revealInFileManager(url); }

bool runProcessCapture(const std::vector<std::string>& args, std::string& output, int& exitCode, int timeoutMs) {
    std::wstring cmd;
    for (auto& a : args) {
        if (!cmd.empty()) cmd += L' ';
        cmd += L'"' + widen(a) + L'"';
    }
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (!ok) {
        CloseHandle(rd);
        return false;
    }
    auto t0 = std::chrono::steady_clock::now();
    char buf[4096];
    for (;;) {
        DWORD avail = 0;
        if (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD got = 0;
            if (ReadFile(rd, buf, std::min<DWORD>(avail, sizeof buf), &got, nullptr) && got > 0)
                output.append(buf, got);
            continue;
        }
        if (WaitForSingleObject(pi.hProcess, 20) == WAIT_OBJECT_0) {
            DWORD got = 0;
            while (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0 &&
                   ReadFile(rd, buf, std::min<DWORD>(avail, sizeof buf), &got, nullptr) && got > 0)
                output.append(buf, got);
            break;
        }
        if (std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(timeoutMs)) {
            TerminateProcess(pi.hProcess, 1);
            break;
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    exitCode = int(code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(rd);
    return true;
}

bool runProcessStreaming(const std::vector<std::string>& args, const std::function<void(const std::string&)>& onLine,
                         const std::atomic<bool>* cancel, int& exitCode, int timeoutMs) {
    exitCode = -1;
    std::wstring cmd;
    for (auto& a : args) {
        if (!cmd.empty()) cmd += L' ';
        cmd += L'"' + widen(a) + L'"';
    }
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = nullptr;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (!ok) {
        CloseHandle(rd);
        return false;
    }
    auto t0 = std::chrono::steady_clock::now();
    std::string pending;
    char buf[4096];
    auto flushLines = [&](bool all) {
        size_t pos;
        while ((pos = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            pending.erase(0, pos + 1);
            if (onLine) onLine(line);
        }
        if (all && !pending.empty()) {
            if (onLine) onLine(pending);
            pending.clear();
        }
    };
    bool killed = false;
    for (;;) {
        DWORD avail = 0;
        if (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD got = 0;
            if (ReadFile(rd, buf, std::min<DWORD>(avail, sizeof buf), &got, nullptr) && got > 0) {
                pending.append(buf, got);
                flushLines(false);
            }
            continue;
        }
        if (WaitForSingleObject(pi.hProcess, 30) == WAIT_OBJECT_0) {
            DWORD got = 0;
            while (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0 &&
                   ReadFile(rd, buf, std::min<DWORD>(avail, sizeof buf), &got, nullptr) && got > 0)
                pending.append(buf, got);
            break;
        }
        const bool timedOut =
            timeoutMs > 0 && std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(timeoutMs);
        if ((cancel && cancel->load()) || timedOut) {
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 5000);
            killed = true;
            break;
        }
    }
    flushLines(true);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    exitCode = killed ? -1 : int(code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(rd);
    return true;
}

#elif defined(__EMSCRIPTEN__)  // ------------------------------------------- WEB
// En el navegador no hay dialogos de archivos sincronos: la importacion usa
// el selector del navegador (asincrono, ver webPickAudioFiles) y los
// proyectos viven en el almacenamiento del navegador (IndexedDB).

DialogResult openAudioFiles(const std::string&, bool) { return {false, false, {}}; }
DialogResult openLyricsFile() { return {false, false, {}}; }
DialogResult openMidiFile() { return {false, false, {}}; }
DialogResult openAnyFile(const std::string&, const std::string&, const std::vector<std::string>&, bool) { return {false, false, {}}; }
DialogResult openProjectFile() { return {false, false, {}}; }
DialogResult saveFile(const std::string&, const std::string&, const std::string&, const std::string&) {
    return {false, false, {}};
}
DialogResult pickFolder(const std::string&, const std::string&) { return {false, false, {}}; }
void revealInFileManager(const std::string&) {}
bool runProcessCapture(const std::vector<std::string>&, std::string&, int& exitCode, int) {
    exitCode = -1;
    return false;
}
bool runProcessStreaming(const std::vector<std::string>&, const std::function<void(const std::string&)>&,
                         const std::atomic<bool>*, int& exitCode, int) {
    exitCode = -1;
    return false;
}

void keepAwake(bool) {}

void webPickAudioFiles() {
    EM_ASM({ if (window.surgeWeb && window.surgeWeb.pickAudio) window.surgeWeb.pickAudio(); });
}

void webPickLyricsFile() {
    EM_ASM({ if (window.surgeWeb && window.surgeWeb.pickLyrics) window.surgeWeb.pickLyrics(); });
}

void webPickMidiFile() {
    EM_ASM({ if (window.surgeWeb && window.surgeWeb.pickMidi) window.surgeWeb.pickMidi(); });
}

void webDownloadFile(const std::string& path, const std::string& name) {
    EM_ASM(
        {
            if (window.surgeWeb && window.surgeWeb.download) window.surgeWeb.download(UTF8ToString($0), UTF8ToString($1));
        },
        path.c_str(), name.c_str());
}

void webPickProject() {
    EM_ASM({ if (window.surgeWeb && window.surgeWeb.pickProject) window.surgeWeb.pickProject(); });
}

int persistStorage(bool again) {
    return EM_ASM_INT({ return window.surgeWeb && window.surgeWeb.persist ? window.surgeWeb.persist($0) : 0; }, int(again));
}

void webStorageSpace(uint64_t& used, uint64_t& quota) {
    used = uint64_t(EM_ASM_DOUBLE({ return window.surgeWeb && window.surgeWeb.space ? window.surgeWeb.space(0) : 0; }));
    quota = uint64_t(EM_ASM_DOUBLE({ return window.surgeWeb && window.surgeWeb.space ? window.surgeWeb.space(1) : 0; }));
}

bool webTouch() {
    return EM_ASM_INT({ return navigator.maxTouchPoints > 0 && window.matchMedia && matchMedia("(pointer: coarse)").matches ? 1 : 0; }) != 0;
}

bool webStorageAtRisk() {
    return EM_ASM_INT({ return window.surgeWeb && window.surgeWeb.space ? window.surgeWeb.space(2) : 0; }) != 0;
}

int workStart(const std::string& kind, const std::string& text, int rate) {
    return EM_ASM_INT({ const w = window.surgeWeb && window.surgeWeb.work; return w ? w.start(UTF8ToString($0), UTF8ToString($1), $2) : 0; }, kind.c_str(), text.c_str(), rate);
}
bool workFeed(int id, const float* l, const float* r, int frames) {
    return EM_ASM_INT({
        try {
            const trozo = Array.of($1, $2).filter((p) => p).map((p) => HEAPF32.slice(p >> 2, (p >> 2) + $3));
            window.surgeWeb.work.feed($0, trozo);
            return 1;
        } catch (e) {   // no hay sitio para la copia: que falle este trabajo y no el estudio
            console.warn(e);
            return 0;
        }
    }, id, l, r, frames) != 0;
}
void workGo(int id) { EM_ASM({ window.surgeWeb.work.go($0); }, id); }
void workStop(int id) { EM_ASM({ window.surgeWeb.work.stop($0); }, id); }

static std::string takeText(char* p) {
    std::string s = p ? p : "";
    std::free(p);
    return s;
}
int workState(int id, double& progress, std::string& why) {
    progress = EM_ASM_DOUBLE({ return window.surgeWeb.work.progress($0); }, id);
    const int state = EM_ASM_INT({ return window.surgeWeb.work.state($0); }, id);
    if (state < 0) why = takeText(static_cast<char*>(EM_ASM_PTR({ return stringToNewUTF8(window.surgeWeb.work.why($0)); }, id)));
    return state;
}
void workTake(int id, std::string& text, std::shared_ptr<const AudioBuffer>& audio) {
    text = takeText(static_cast<char*>(EM_ASM_PTR({ return stringToNewUTF8(window.surgeWeb.work.text($0)); }, id)));
    const int channels = EM_ASM_INT({ return window.surgeWeb.work.audio($0).length; }, id);
    if (channels > 0) {
        const int frames = EM_ASM_INT({ return window.surgeWeb.work.audio($0)[0].length; }, id);
        const auto a = std::make_shared<AudioBuffer>();
        a->allocate(channels, frames, EM_ASM_INT({ return window.surgeWeb.work.rate($0); }, id));
        for (int c = 0; c < channels; ++c) EM_ASM({ HEAPF32.set(window.surgeWeb.work.audio($0)[$1], $2 >> 2); }, id, c, a->channels[size_t(c)].data());
        audio = a;
    }
    workStop(id);
}

static std::string g_clip;

void webSetClipboard(const std::string& text) {
    g_clip = text;
    std::replace(g_clip.begin(), g_clip.end(), '\t', ' ');  // los cuadros de texto los quitarian y juntarian las palabras
}

void webShareClipboard() {
    ImGuiPlatformIO& io = ImGui::GetPlatformIO();
    io.Platform_GetClipboardTextFn = [](ImGuiContext*) { return g_clip.c_str(); };
    io.Platform_SetClipboardTextFn = [](ImGuiContext*, const char* text) {
        g_clip = text ? text : "";
        EM_ASM({ if (window.surgeWeb && window.surgeWeb.copied) window.surgeWeb.copied(UTF8ToString($0)); }, g_clip.c_str());
    };
    // En un Mac los atajos van con Cmd.
    ImGui::GetIO().ConfigMacOSXBehaviors = EM_ASM_INT({ return /Mac|iPhone|iPad/.test(navigator.platform) ? 1 : 0; }) != 0;
}

void openUrl(const std::string& url) {
    EM_ASM({ window.open(UTF8ToString($0), "_blank", "noopener"); }, url.c_str());
}

#else  // ------------------------------------------------------------- POSIX

bool runProcessCapture(const std::vector<std::string>& args, std::string& output, int& exitCode, int timeoutMs) {
    if (args.empty()) return false;
    int fds[2];
    if (pipe(fds) != 0) return false;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 2);
    posix_spawn_file_actions_addclose(&fa, fds[0]);
    std::vector<char*> argv;
    for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    pid_t pid = 0;
    int rc = posix_spawnp(&pid, argv[0], &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    close(fds[1]);
    if (rc != 0) {
        close(fds[0]);
        return false;
    }
    auto t0 = std::chrono::steady_clock::now();
    char buf[4096];
    for (;;) {
        pollfd p{fds[0], POLLIN, 0};
        int pr = poll(&p, 1, 50);
        if (onWait && std::this_thread::get_id() == g_mainThread) onWait();
        if (pr > 0) {
            ssize_t n = read(fds[0], buf, sizeof buf);
            if (n <= 0) break;
            output.append(buf, size_t(n));
        }
        if (std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(timeoutMs)) {
            kill(pid, SIGKILL);
            break;
        }
    }
    close(fds[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return true;
}

bool runProcessStreaming(const std::vector<std::string>& args, const std::function<void(const std::string&)>& onLine,
                         const std::atomic<bool>* cancel, int& exitCode, int timeoutMs) {
    exitCode = -1;
    if (args.empty()) return false;
    int fds[2];
    if (pipe(fds) != 0) return false;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 1);
    posix_spawn_file_actions_adddup2(&fa, fds[1], 2);
    posix_spawn_file_actions_addclose(&fa, fds[0]);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    std::vector<char*> argv;
    for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    pid_t pid = 0;
    int rc = posix_spawnp(&pid, argv[0], &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    close(fds[1]);
    if (rc != 0) {
        close(fds[0]);
        return false;
    }
    auto t0 = std::chrono::steady_clock::now();
    std::string pending;
    char buf[4096];
    auto flushLines = [&](bool all) {
        size_t pos;
        while ((pos = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, pos);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            pending.erase(0, pos + 1);
            if (onLine) onLine(line);
        }
        if (all && !pending.empty()) {
            if (onLine) onLine(pending);
            pending.clear();
        }
    };
    bool killed = false;
    for (;;) {
        pollfd p{fds[0], POLLIN, 0};
        int pr = poll(&p, 1, 50);
        if (pr > 0) {
            ssize_t n = read(fds[0], buf, sizeof buf);
            if (n <= 0) break;  // fin de la salida: el proceso ha terminado o cerrado la tuberia
            pending.append(buf, size_t(n));
            flushLines(false);
        }
        const bool timedOut =
            timeoutMs > 0 && std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(timeoutMs);
        if ((cancel && cancel->load()) || timedOut) {
            kill(pid, SIGKILL);
            killed = true;
            break;
        }
    }
    flushLines(true);
    close(fds[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    exitCode = killed ? -1 : (WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    return true;
}

static bool hasZenity() {
    static int cached = -1;
    if (cached < 0) {
        std::string out;
        int code = 1;
        cached = runProcessCapture({"zenity", "--version"}, out, code, 3000) && code == 0 ? 1 : 0;
    }
    return cached == 1;
}

static DialogResult zenity(std::vector<std::string> args) {
    DialogResult r;
    if (!hasZenity()) {
        r.available = false;
        return r;
    }
    args.insert(args.begin(), "zenity");
    std::string out;
    int code = 1;
    if (!runProcessCapture(args, out, code, 3600 * 1000) || code != 0) return r;
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    if (out.empty()) return r;
    r.accepted = true;
    size_t start = 0;
    for (;;) {
        size_t bar = out.find('|', start);
        r.paths.push_back(out.substr(start, bar == std::string::npos ? std::string::npos : bar - start));
        if (bar == std::string::npos) break;
        start = bar + 1;
    }
    return r;
}

DialogResult openAudioFiles(const std::string& title, bool multiple) {
    std::vector<std::string> a = {"--file-selection", "--title=" + title,
                                  "--file-filter=Audio, vídeo, MIDI y ZIP | *.wav *.WAV *.aif *.AIF *.aiff *.AIFF *.flac *.FLAC *.mp3 *.MP3 *.m4a *.M4A *.aac *.ogg *.OGG "
                                  "*.opus *.wma *.mp4 *.MP4 *.mov *.MOV *.webm *.mkv *.mid *.MID *.midi *.zip *.ZIP",
                                  "--file-filter=Todos los archivos | *"};
    if (multiple) a.push_back("--multiple");
    return zenity(a);
}

DialogResult openProjectFile() {
    return zenity({"--file-selection", "--title=Abrir proyecto", "--file-filter=Proyecto SURGE | *.surge"});
}

DialogResult openLyricsFile() {
    return zenity({"--file-selection", "--title=Importar letra", "--file-filter=Letra | *.lrc *.LRC *.txt *.TXT"});
}

DialogResult openMidiFile() {
    return zenity({"--file-selection", "--title=Importar MIDI", "--file-filter=Archivo MIDI | *.mid *.MID *.midi *.MIDI"});
}

DialogResult openAnyFile(const std::string& title, const std::string& filterName, const std::vector<std::string>& extensions, bool multiple) {
    std::vector<std::string> a = {"--file-selection", "--title=" + title};
    if (!extensions.empty()) {
        std::string f = "--file-filter=" + filterName + " |";
        for (std::string e : extensions) {
            f += " *." + e;
            for (char& c : e) c = char(std::toupper(static_cast<unsigned char>(c)));
            f += " *." + e;
        }
        a.push_back(f);
    }
    if (multiple) a.push_back("--multiple");
    return zenity(a);
}

void keepAwake(bool) {}

DialogResult saveFile(const std::string& title, const std::string& defaultName, const std::string& filterName,
                      const std::string& extension) {
    return zenity({"--file-selection", "--save", "--confirm-overwrite", "--title=" + title, "--filename=" + defaultName,
                   "--file-filter=" + filterName + " | *." + extension});
}

DialogResult pickFolder(const std::string& title, const std::string& initialDir) {
    std::vector<std::string> a = {"--file-selection", "--directory", "--title=" + title};
    if (!initialDir.empty()) a.push_back("--filename=" + initialDir + "/");
    return zenity(a);
}

void revealInFileManager(const std::string& path) {
    std::string out;
    int code;
    runProcessCapture({"xdg-open", path}, out, code, 5000);
}

void openUrl(const std::string& url) { revealInFileManager(url); }

#endif

static Storage g_storage;
const Storage& storage() { return g_storage; }
void storageDone(int ticket, int code, const std::string& what) { g_storage = {ticket, code, what}; }

#ifndef __EMSCRIPTEN__
void webPickAudioFiles() {}
void webPickLyricsFile() {}
void webPickMidiFile() {}
void webPickProject() {}
void webDownloadFile(const std::string&, const std::string&) {}
int persistStorage(bool) { return 0; }
int workStart(const std::string&, const std::string&, int) { return 0; }
bool workFeed(int, const float*, const float*, int) { return false; }
void workGo(int) {}
int workState(int, double&, std::string&) { return -2; }
void workTake(int, std::string&, std::shared_ptr<const AudioBuffer>&) {}
void workStop(int) {}
void webStorageSpace(uint64_t& used, uint64_t& quota) { used = quota = 0; }
bool webTouch() { return false; }
bool webStorageAtRisk() { return false; }
void webShareClipboard() {}
void webSetClipboard(const std::string&) {}
#endif

static std::function<void(const std::string&)> g_pasted;
void webPasted(const std::string& text) {
    if (const auto then = std::exchange(g_pasted, {})) then(text);
}
#ifdef __EMSCRIPTEN__
void askClipboard(std::function<void(const std::string&)> then) {
    g_pasted = std::move(then);
    EM_ASM({ if (window.surgeWeb && window.surgeWeb.paste) window.surgeWeb.paste(); });
}
bool webCanInstall() { return EM_ASM_INT({ return window.surgeWeb && window.surgeWeb.canInstall && window.surgeWeb.canInstall() ? 1 : 0; }) != 0; }
void webInstall() { EM_ASM({ if (window.surgeWeb && window.surgeWeb.install) window.surgeWeb.install(); }); }
void webOfferInstall() { EM_ASM({ if (window.surgeWeb && window.surgeWeb.offerInstall) window.surgeWeb.offerInstall(); }); }
void webMicCleanup(bool on) { EM_ASM({ if (window.surgeWeb && window.surgeWeb.cleanMic) window.surgeWeb.cleanMic($0); }, on ? 1 : 0); }
void webMicDrop() { EM_ASM({ if (window.surgeWeb && window.surgeWeb.dropMic) window.surgeWeb.dropMic(); }); }
#else
void askClipboard(std::function<void(const std::string&)> then) {
    const char* const text = ImGui::GetClipboardText();
    then(text ? text : "");
}
bool webCanInstall() { return false; }
void webInstall() {}
void webOfferInstall() {}
void webMicCleanup(bool) {}
void webMicDrop() {}
#endif

}  // namespace surge::platform
