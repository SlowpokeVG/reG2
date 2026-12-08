// PS Vita start-up: memory, clocks, the game folder on the memory card and the log, in place of port/setup.
#include "../setup/setup.hpp"
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_messagebox.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/power.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string>

// newlib's heap: the game, its data and the port's buffers. vitaGL's pools are taken from what is left
// (vgl_context.cpp), less what it leaves the system.
extern "C" int _newlib_heap_size_user = 192 * 1024 * 1024;
// The main thread's stack, which runs the game: WinMain's frame alone is 776 KB (clang inlines test.cpp's test
// functions and their objects into it), Start_NetworkGame's 129 KB. vita-elf-create reads it (CMakeLists.txt).
extern "C" unsigned int sceUserMainThreadStackSize = 4 * 1024 * 1024;

namespace
{
// The game folder: data/ (the PC version's data folder), and the settings, saves and log the port writes.
const char* const kFolders[] = {"ux0:data/reG2", "ux0:data/gta2"};
const char* const kLibShaccCg[] = {"ur0:data/libshacccg.suprx", "ur0:data/external/libshacccg.suprx"};

bool Exists(const char* path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

bool HasData(const char* dir)
{
    char path[300];
    snprintf(path, sizeof(path), "%s/data/fstyle.sty", dir);
    return Exists(path);
}

const char* sFolder;

void ShowError(const char* title, const std::string& text)
{
    SDL_Log("%s: %s", title, text.c_str());
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title, text.c_str(), NULL);
}
} // namespace

// Before main.cpp's EnterGameFolderAtStart (101) and the game's constructors, which read files.
__attribute__((constructor(100))) static void StartUp()
{
    // The clocks most Vita ports run at: the CPU at its highest, the GPU and its bus at theirs.
    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);
    for (const char* dir : kFolders)
    {
        if (HasData(dir) && chdir(dir) == 0)
        {
            sFolder = dir;
            break;
        }
    }
    // The log from the start (compat/src/log.cpp), and stderr, which the game and the port also write to.
    const char* dir = sFolder ? sFolder : kFolders[0];
    mkdir(dir, 0777);
    std::string log = std::string(dir) + "/reG2.log";
    setenv("GTA2_LOG_FILE", log.c_str(), 0);
    std::string err = std::string(dir) + "/stderr.txt";
    if (freopen(err.c_str(), "w", stderr))
    {
        setvbuf(stderr, NULL, _IONBF, 0);
    }
}

bool port_PrepareGameFolder(bool, bool, const char*)
{
    if (!sFolder)
    {
        std::string text = "No game data found. Copy the data folder of the PC version (fstyle.sty, the cities' .gmp, "
                           ".sty and .scr files, the .gxt texts and GTAudio) to ";
        text += kFolders[0];
        text += "/data on the memory card.";
        ShowError("reG2: no game data", text);
        return false;
    }
    bool shaders = false;
    for (const char* path : kLibShaccCg)
    {
        shaders = shaders || Exists(path);
    }
    if (!shaders)
    {
        ShowError("reG2: no shader compiler",
                  "vitaGL compiles reG2's shaders with the system's libshacccg.suprx, which is not there. Extract it "
                  "to ur0:data/libshacccg.suprx with ShaRKBR33D, as for other Vita ports, then start reG2 again.");
        return false;
    }
    // Folders the game writes to and does not create, as the PC setup makes them.
    mkdir("player", 0777);
    mkdir("test", 0777);
    char cwd[256];
    SDL_Log("Game folder %s", getcwd(cwd, sizeof(cwd)) ? cwd : sFolder);
    return true;
}

int port_Prepare(const char*, const char*, std::string* pError)
{
    *pError = "--prepare is not supported on the Vita";
    return 1;
}

void port_SetWindowIcon(SDL_Window*)
{
}
