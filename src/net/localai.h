#pragma once
// Starting the player's AI program (Ollama) on this computer when the AI helper finds no one answering at its
// address, and ending it again when the game closes. Only Ollama, only on a PC, and only the one the game started is
// ended (an Ollama the player started stays).
#include <string>

// starts `ollama serve` for 127.0.0.1:port, hidden (no window). true: it was started now or is still starting (it
// answers within seconds); false: why not (not installed, a phone...)
bool localAiStart(int port, std::string& why);
// ends the Ollama localAiStart started (and the model it loaded), if it runs
void localAiStop();
