#pragma once
// What explosions look like: a fireball, sparks, voxel debris, smoke that rises and spreads, a ring of dust along the
// ground and, for a nuclear blast, a mushroom cloud that climbs for seconds with its fireball glowing inside. Fuses
// spit sparks and smoke while they burn. All of it is particles simulated on the CPU (a few thousand at most, so a
// phone never notices) and drawn in two instanced draws: debris as tumbling little cubes, the rest as soft puffs
// (smoke and dust blended, fire and sparks added). Their light is read once where they start (the face light around
// them, so smoke in a dark cave is dark) and fire adds its own.
#include <vector>
#include <functional>
#include "core/math.h"
#include "game/blast.h"

class World;
class Renderer;
struct Camera;
struct SkyState;

class Effects {
 public:
  static constexpr int kMax = 3000;
  void init(World* w) { w_ = w; clear(); }
  void clear() { p_.clear(); fuses_.clear(); clouds_.clear(); }
  // the light at a point (linear, as faces are lit there); set by the game
  std::function<vec3(vec3)> lightAt;
  void blast(const BlastFx& fx);
  void fuse(const BlastFx& fx);
  void update(float dt);
  void draw(Renderer& ren, const Camera& cam, const SkyState& sky);
  // lights that move with the effects (burning fuses, a mushroom cloud's fireball): position, colour, reach
  struct Light { vec3 pos, col; float reach; };
  void lights(std::vector<Light>& out) const;
  size_t count() const { return p_.size(); }

 private:
  enum Kind : uint8_t { Debris, Spark, Fire, Smoke, Dust, Cloud };
  struct P {
    vec3 pos, vel;
    float size, grow;     // voxels across; growth per second
    float age = 0, life;  // seconds
    vec3 alb;             // linear albedo (lit by `light`)
    vec3 light;           // the light where it started
    vec3 glow;            // its own light when hot (fades with heat)
    float heat = 0, cool = 1;  // heat 0..1 falls by `cool` a second
    float alpha = 1;
    float drag = 0, buoy = 0, grav = 0;
    vec4 q{0, 0, 0, 1};   // debris: its turn (puffs: x is the angle)
    vec3 spin{0, 0, 0};
    Kind kind;
    bool rest = false;
    int cloud = -1;       // the mushroom cloud it belongs to
  };
  struct FuseFx { vec3 pos; float left, acc = 0, sacc = 0; bool nuclear; vec3 light; uint32_t seq = 0; };
  // a nuclear cloud: its column climbs and spreads out under a cap that rises for a while
  struct CloudFx { vec3 base; float reach, age = 0, life, top; vec3 light, dust; float acc = 0; uint32_t seed; };
  World* w_ = nullptr;
  std::vector<P> p_;
  std::vector<FuseFx> fuses_;
  std::vector<CloudFx> clouds_;
  uint32_t seq_ = 1;
  struct Slot0 { ivec3 c{0, 0, 0}; int8_t v = -1; };
  std::vector<Slot0> cache_;  // solid cells this frame
  P* add(Kind k);
  float room() const { return (float)(kMax - (int)p_.size()); }
};
