#pragma once
// trivox --check FILE [--data DIR]: read a file of commands as the game reads them (with the mods installed in the
// data folder, so their commands, textures and models count) and say what is wrong in it, with the line and column of
// each mistake, without opening a window. Nothing runs. Exit status 0 when it all reads, 1 when something does not.
#include <string>

int checkCommandsFile(const std::string& file, const std::string& dataDir);
