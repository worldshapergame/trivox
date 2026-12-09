#pragma once
#include <string>
std::string worldQuadVS();
std::string lodVS();  // LOD tiles (quads read from a texture)
// LOD tiles drawn flat: a colour and a light value per face cell, nothing else. clip: with the discard that keeps
// coarse tiles out of the chunks' place (see worldFS on why the other program has none). reflect: faces reflect the
// sun and the sky as the world's shader has them do with surface depth on; a2: the highlight width of each step of a
// quad's gloss, sunStep: what a step of its sun share takes off (kLodGlossA2 and kLodSunStep in lod/lodmesh.h)
std::string lodFlatVS(bool reflect, const float a2[4], float sunStep);
std::string lodFlatFS(bool clip, int debug = 0);
std::string worldTriVS();
// opaque: without discard. A shader that can discard makes phone GPUs (Adreno LRZ, Mali forward pixel kill)
// test depth only after shading, so hidden surfaces would be fully shaded too.
// relief: surface depth (0 flat, 1 relief shading, 2 and parallax); debug: a texture channel instead of the lit world;
// reflect: smooth surfaces follow their reflected ray through the blocks around the camera (with relief > 0)
std::string worldFS(bool opaque = false, int relief = 0, int debug = 0, bool reflect = false);
std::string measureFS();     // average colours of the textures (Renderer::measureTextures)
std::string worldCommon();  // procedural texture library (for other fragment shaders)
class Registry;
void setModPatterns(const Registry& reg);  // call before compiling world programs
