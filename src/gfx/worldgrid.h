#pragma once
// The blocks around the camera, on the GPU, for reflections of the world itself (see traceWorld in shaders.cpp).
//
// Smooth surfaces (water, glass, ice, polished stone, metal) follow their reflected ray through the voxels near
// the camera and show what it meets: the blocks as they are lit, the glow of lamps and lava, or the sky where it
// gets out. A ray needs a copy of the blocks it can read anywhere, so this keeps one: 128 x 64 x 128 voxels
// (4 x 2 x 4 chunks) centred on the camera, one RGBA8 texel each:
//   a = 0       rays go through: air, water, glass, plants (water and glass reflect and refract on their own)
//   a = 1..254  a block, lit: rgb = sqrt(albedo x the light on its sides / 8); a = 1 + 253 sqrt(q / 8), q = how much
//               brighter its top is than its sides (1 for glowing blocks, whose rgb is their own light)
//   a = 255     a block whose light is not known yet: rgb = sqrt(albedo) (it is lit as the reflecting place is)
// A second texture, one texel per 4 x 4 x 4 voxels, says where anything is: rays cross open air four voxels a step.
// The chunks are kept wrapped (texel = world cell & 127, 63, 127), so when the camera moves on only the chunks
// coming into the box are written; a chunk is written again when its blocks change, and when its light changed
// (at most once a second). A few chunks a frame: the box rays may use is the part already written.
#include <cstdint>
#include <vector>
#include "core/math.h"
#include "gfx/gl.h"

class World;
class Registry;
class Lighting;

class WorldGrid {
 public:
  static constexpr int NX = 4, NY = 2, NZ = 4;  // chunks across
  static constexpr int SX = NX * 32, SY = NY * 32, SZ = NZ * 32;
  // main thread, once a frame: follow the camera, write what changed (within a budget of chunks)
  void update(const World& w, const Registry& reg, const Lighting& light, vec3 cam);
  // the box rays may use, in world cells [lo, hi); empty until the first chunks are written
  bool ready() const { return shownLo_.x < shownHi_.x; }
  ivec3 lo() const { return shownLo_ * 32; }
  ivec3 hi() const { return shownHi_ * 32; }
  GLuint tex() const { return tex_; }
  GLuint coarse() const { return coarse_; }
  void clear();    // the world is gone: everything is written again
  void release();  // GL objects
  int written = 0; // chunks written in the last update (statistics)

  // One chunk's texels as described above: cells[CS3] (cidx order), out: 32^3 RGBA (x fastest, then y, then z),
  // occ: 8^3 bytes (255: something in that 4^3). faceLight: whether the chunk's light is known; fl(cell, face, L)
  // calls are made for its lit faces before the cells are packed. (Pure, for tests.)
  struct FaceAcc { vec3 side{0, 0, 0}, top{0, 0, 0}; uint8_t ns = 0, nt = 0; };
  static void packChunk(const Registry& reg, const uint32_t* cells, const std::vector<FaceAcc>* faces, uint8_t* out, uint8_t* occ);

 private:
  struct Slot {
    ivec3 chunk{INT32_MIN, INT32_MIN, INT32_MIN};  // what it holds
    uint32_t version = 0, light = 0;
    bool loaded = false;
    double at = -1;  // when it was written
  };
  Slot slots_[NX * NY * NZ];
  ivec3 box_{INT32_MIN, 0, 0};      // the chunks the grid is to hold: [box_, box_ + N)
  ivec3 shownLo_{0, 0, 0}, shownHi_{0, 0, 0};  // the chunks rays may use (written and current)
  GLuint tex_ = 0, coarse_ = 0;
  std::vector<uint32_t> cells_;
  std::vector<FaceAcc> faces_;
  std::vector<uint8_t> buf_, occ_;
  bool init();
  void write(const World& w, const Registry& reg, const Lighting& light, Slot& s, ivec3 c, double now);
  int slotOf(ivec3 c) const;
};
