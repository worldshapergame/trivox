#pragma once
#include <string>
std::string worldQuadVS();
std::string worldTriVS();
std::string worldFS();
std::string worldCommon();  // procedural texture library (for other fragment shaders)
class Registry;
void setModPatterns(const Registry& reg);  // call before compiling world programs
