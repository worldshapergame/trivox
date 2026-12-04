// Trivox entry point: identical on Windows, Linux and Android (SDL3 main callbacks).
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include "app/app.h"

#ifdef _WIN32
// Laptops with two GPUs: run on the fast one (NVIDIA Optimus, AMD switchable graphics read these exports)
extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#endif

SDL_AppResult SDL_AppInit(void** appstate, int argc, char* argv[]) {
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
}
