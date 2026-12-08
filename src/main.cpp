// Trivox entry point: identical on Windows, Linux and Android (SDL3 main callbacks).
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "app/app.h"
#include "app/check.h"
#include "core/util.h"
#include "net/tcp.h"
#include "update/updater.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// Laptops with two GPUs: run on the fast one (NVIDIA Optimus, AMD switchable graphics read these exports)
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

SDL_AppResult SDL_AppInit(void** appstate, int argc, char* argv[]) {
  // trivox --update [--data DIR]: update this copy from the newest release, without opening a window
  // trivox --check FILE [--data DIR]: say what is wrong in a file of commands (see app/check.h), without a window
  bool updateOnly = false;
  std::string data, checkFile;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--update") updateOnly = true;
    else if (a == "--check" && i + 1 < argc) checkFile = argv[++i];
    else if (a == "--data" && i + 1 < argc) data = argv[++i];
  }
  if (updateOnly || !checkFile.empty()) {
    if (data.empty()) {
      char* pp = SDL_GetPrefPath("Trivox", "Trivox");
      data = pp ? pp : "./trivox-data/";
      SDL_free(pp);
    }
  }
  if (!checkFile.empty()) {
#ifdef _WIN32
    // (a windowed program: write to the console it was started from, unless its output goes to a file already)
    HANDLE so = GetStdHandle(STD_OUTPUT_HANDLE);
    if ((so == nullptr || so == INVALID_HANDLE_VALUE) && AttachConsole(ATTACH_PARENT_PROCESS)) {
      (void)freopen("CONOUT$", "w", stdout);
      (void)freopen("CONOUT$", "w", stderr);
    }
#endif
    int r = checkCommandsFile(checkFile, data);
    std::fflush(stdout);
    std::exit(r);  // (the exit status says how it went: SDL's would only say success or failure)
  }
  if (updateOnly) {
    makeDirs(data);
    netStartup();
    update::Updater& u = update::Updater::get();
    u.init(data, argc, argv);
    return u.runOnce() == 0 ? SDL_APP_SUCCESS : SDL_APP_FAILURE;
  }
  App* app = new App();
  *appstate = app;
  return app->init(argc, argv) ? SDL_APP_CONTINUE : SDL_APP_FAILURE;
}

SDL_AppResult SDL_AppEvent(void* appstate, SDL_Event* event) {
  return static_cast<App*>(appstate)->event(*event) ? SDL_APP_CONTINUE : SDL_APP_SUCCESS;
}

SDL_AppResult SDL_AppIterate(void* appstate) {
  App* app = static_cast<App*>(appstate);
  if (app->iterate()) return SDL_APP_CONTINUE;
  return app->testFailed() ? SDL_APP_FAILURE : SDL_APP_SUCCESS;
}

void SDL_AppQuit(void* appstate, SDL_AppResult) {
  App* app = static_cast<App*>(appstate);
  if (app) {
    app->quit();
    delete app;
  }
  // the title screen's Restart, after an update: the new version starts in this one's place
  update::Updater::get().relaunch();
}
