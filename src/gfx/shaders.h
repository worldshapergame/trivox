#pragma once
#include <string>
std::string worldQuadVS();
std::string lodVS();  // LOD tiles (quads read from a texture)
std::string worldTriVS();
// opaque: without discard. A shader that can discard makes phone GPUs (Adreno LRZ, Mali forward pixel kill)
// test depth only after shading, so hidden surfaces would be fully shaded too.
std::string worldFS(bool opaque = false);
std::string measureFS();     // average colours of the textures (Renderer::measureTextures)
std::string worldCommon();  // procedural texture library (for other fragment shaders)
class Registry;
void setModPatterns(const Registry& reg);  // call before compiling world programs
