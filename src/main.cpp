// Trivox entry point: identical on Windows, Linux and Android (SDL3 main callbacks).
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <string>
#include "app/app.h"
#include "core/util.h"
#include "net/tcp.h"
#include "update/updater.h"

#ifdef _WIN32
// Laptops with two GPUs: run on the fast one (NVIDIA Optimus, AMD switchable graphics read these exports)
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

SDL_AppResult SDL_AppInit(void** appstate, int argc, char* argv[]) {
  // trivox --update [--data DIR]: update this copy from the newest release, without opening a window
  bool updateOnly = false;
  std::string data;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--update") updateOnly = true;
    else if (a == "--data" && i + 1 < argc) data = argv[++i];
  }
  if (updateOnly) {
    if (data.empty()) {
      char* pp = SDL_GetPrefPath("Trivox", "Trivox");
      data = pp ? pp : "./trivox-data/";
      SDL_free(pp);
    }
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
