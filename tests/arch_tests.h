// ---------------------------------------------------------------- buildings (the structures engine)
// docs/structures.md. Included by tests.cpp (after the command tests: it uses TestCmdEnv, CHECK and the helpers).
// Stage 0: the test land every later stage builds on, made by the command lines in tests/arch.txt (the picture tour
// runs the very same lines), checked patch by patch; and today's builder timed on it, at the sites the tour builds:
// the baselines the new engine is measured against.

#ifndef TRIVOX_SOURCE_DIR
#define TRIVOX_SOURCE_DIR "."
#endif

namespace archtest {

struct Patch {
  std::string name;
  int cx = 0, cz = 0;  // its middle (it reaches 80 blocks either way)
  std::vector<std::string> lines;
};
struct Site {
  std::string name;
  ivec3 at;  // the ground where it stands (the top of the water, on water)
  std::string line;
};
struct Kit {
  std::vector<Patch> patches;
  std::vector<Site> sites;
  int unwaited = 0;  // command lines the tour does not wait for (the game would run the next one alongside)
};

// tests/arch.txt: "# patch NAME X Z" and the "cmd /..." lines under it; "# site NAME X Y Z" and the first
// "cmd /..." line under it
static bool readKit(Kit& k) {
  std::string text;
  if (!readTextFile(pathJoin(TRIVOX_SOURCE_DIR, "tests/arch.txt"), text)) return false;
  int patch = -1, site = -1;
  bool waiting = false;  // (a command line before this one, not yet waited for)
  for (const std::string& raw : strSplit(text, '\n')) {
    std::string line = strTrim(raw);
    if (line.rfind("waitcmds", 0) == 0) waiting = false;
    if (line.rfind("cmd /", 0) == 0 && (patch >= 0 || site >= 0)) {
      if (waiting) k.unwaited++;
      waiting = true;
    }
    std::vector<std::string> w;
    for (auto& s : strSplit(line, ' '))
      if (!s.empty()) w.push_back(s);
    if (line.rfind("# patch ", 0) == 0 && w.size() == 5) {
      k.patches.push_back({w[2], atoi(w[3].c_str()), atoi(w[4].c_str()), {}});
      patch = (int)k.patches.size() - 1;
      site = -1;
    } else if (line.rfind("# site ", 0) == 0 && w.size() == 6) {
      k.sites.push_back({w[2], ivec3(atoi(w[3].c_str()), atoi(w[4].c_str()), atoi(w[5].c_str())), {}});
      site = (int)k.sites.size() - 1;
      patch = -1;
    } else if (line.rfind("# ----", 0) == 0) {
      patch = site = -1;
    } else if (line.rfind("cmd /", 0) == 0) {
      if (site >= 0 && k.sites[(size_t)site].line.empty()) k.sites[(size_t)site].line = line.substr(4);
      else if (patch >= 0) k.patches[(size_t)patch].lines.push_back(line.substr(4));
    }
  }
  if (waiting) k.unwaited++;
  return k.patches.size() >= 12 && !k.sites.empty();
}

// what one line cost the main thread, run as the game runs it (a slice of 1.5 ms a frame), and what it added to
// the block tables
struct Cost {
  double firstMs = 0, mainMs = 0, maxSliceMs = 0;
  int frames = 0;
  int64_t cells = 0;
  uint32_t states = 0, materials = 0, xforms = 0;
  bool failed = false;
};

}  // namespace archtest

static void testArchLand(Content& c, const std::string& tmp) {
  using namespace cmd;
  using namespace archtest;
  Registry& reg = c.reg;
  Kit kit;
  CHECK(readKit(kit));
  if (kit.patches.empty()) return;
  if (kit.unwaited) std::printf("arch: %d command lines in tests/arch.txt not followed by waitcmds\n", kit.unwaited);
  CHECK(kit.unwaited == 0);
  // the flat world of the tour (create 42 4): grass at y 12, whatever the seed
  GenParams gp;
  gp.seed = 42;
  gp.applyPreset(4);
  World w(reg);
  w.init(gp, pathJoin(tmp, "archworld"));
  std::printf("arch: the block tables at the start: %u states, %u materials, %u turns\n", reg.stateCount(), reg.materialCount(),
              reg.xformCount());
  TestCmdEnv env(w);
  PlayerInfo me;
  me.id = 0;
  me.name = "Tester";
  me.feet = vec3(0.5f, 13, 0.5f);
  me.eye = me.feet + vec3(0, 5.4f, 0);
  me.yaw = 0;
  me.pitch = -20 * PI / 180;  // (look 0 -20, as the tour: shapes go from where you look)
  me.look = vec3(0, std::sin(me.pitch), -std::cos(me.pitch));
  env.ps.push_back(me);
  CommandHost host(env);
  // the world kept around one patch at a time (the edits pin what else they need)
  vec3 centre(0, 12, 0);
  auto pump = [&] {
    w.update(centre, 5, 2);
    g_jobs.runMainQueue(0.01);
    env.clock += 0.25;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  };
  auto ready = [&](int cx, int cz) {
    for (int z = (cz - 80) >> CS_BITS; z <= (cz + 80) >> CS_BITS; z++)
      for (int x = (cx - 80) >> CS_BITS; x <= (cx + 80) >> CS_BITS; x++)
        for (int y = -1; y <= 2; y++)
          if (!w.chunkReady(ivec3(x, y, z))) return false;
    return true;
  };
  double loadS = 0;
  auto focus = [&](int cx, int cz) {
    centre = vec3((float)cx + 0.5f, 12, (float)cz + 0.5f);
    double a = now();
    while (!ready(cx, cz) && now() - a < 30) pump();
    loadS += now() - a;
    return ready(cx, cz);
  };
  auto measure = [&](const std::string& line) {
    Cost k;
    uint32_t s0 = reg.stateCount(), m0 = reg.materialCount(), x0 = reg.xformCount();
    int64_t e0 = env.editedCells;
    env.out.clear();
    double a = now();
    host.run(line, 0);
    k.firstMs = k.mainMs = k.maxSliceMs = (now() - a) * 1000;
    double start = now();
    while (host.busy() && now() - start < 120) {
      double b = now();
      host.update(1.5);  // (a frame's slice, as the game gives it)
      double ms = (now() - b) * 1000;
      k.mainMs += ms;
      k.maxSliceMs = std::max(k.maxSliceMs, ms);
      k.frames++;
      if (host.busy()) pump();
    }
    k.cells = env.editedCells - e0;
    k.states = reg.stateCount() - s0;
    k.materials = reg.materialCount() - m0;
    k.xforms = reg.xformCount() - x0;
    k.failed = env.failed();
    for (auto& o : env.out)
      if (o.first == 2) std::printf("  %s -> %s\n", line.c_str(), o.second.c_str());
    return k;
  };
  // ---- what each patch must be
  auto texNamed = [&](uint32_t s, const char* prefix) {
    if (!s) return false;
    const BlockState& b = reg.state(s);
    for (int i = 0; i < b.n; i++)  // (grass is dirt with grass over it: both textures of a mix)
      if (reg.tex(b.l[i].texA).name.rfind(prefix, 0) == 0 || (b.l[i].mix && reg.tex(b.l[i].texB).name.rfind(prefix, 0) == 0))
        return true;
    return false;
  };
  auto liquid = [&](uint32_t s) { return s && (reg.state(s).flags & SF_LIQUID); };
  // the land: a whole block of the ground's own kinds (not wood, leaves or what is built)
  auto land = [&](uint32_t s) {
    if (!isGround(reg, s)) return false;
    for (const char* t : {"grass", "dirt", "sand", "mud", "snow", "stone", "gravel", "clay"})
      if (texNamed(s, t)) return true;
    return false;
  };
  auto top = [&](int x, int z) {
    for (int y = 90; y > -40; y--)
      if (land(w.get(x, y, z))) return y;
    return -1000;
  };
  auto surface = [&](int x, int z) {  // (the top of the water, on water)
    for (int y = 90; y > -40; y--)
      if (land(w.get(x, y, z)) || liquid(w.get(x, y, z))) return y;
    return -1000;
  };
  auto waterDepth = [&](int x, int z) {
    int n = 0;
    for (int y = 12; y > -40 && liquid(w.get(x, y, z)); y--) n++;
    return n;
  };
  auto deg = [](double rise, double run) { return std::atan2(rise, run) * 180 / PI; };
  auto checkPatch = [&](const Patch& p) {
    if (p.name == "flat") {
      CHECK(top(p.cx, p.cz) == 12 && top(p.cx + 70, p.cz - 70) == 12 && surface(p.cx - 70, p.cz + 70) == 12);
    }
    if (p.name == "hill") {  // a round hill 15 high, about 30 degrees at its steepest
      double steep = 0;
      for (int r = 0; r + 4 <= 44; r++) steep = std::max(steep, deg(top(p.cx + r, p.cz) - top(p.cx + r + 4, p.cz), 4));
      std::printf("arch: hill %d high, steepest %.0f degrees\n", top(p.cx, p.cz) - 12, steep);
      CHECK(top(p.cx, p.cz) == 27 && top(p.cx + 44, p.cz) == 12 && steep >= 25 && steep <= 40);
    }
    if (p.name == "slope") {  // 30 degrees down to the south, a plateau above it
      double a = deg(top(p.cx, p.cz - 20) - top(p.cx, p.cz + 20), 40);
      std::printf("arch: slope %.1f degrees, from %d to %d\n", a, top(p.cx, p.cz - 28), top(p.cx, p.cz + 28));
      CHECK(a >= 27 && a <= 33);
      CHECK(top(p.cx, p.cz - 60) == 48 && top(p.cx, p.cz + 60) == 12 && top(p.cx - 30, p.cz) == top(p.cx + 30, p.cz));
    }
    if (p.name == "cliff") {  // a wall of stone 20 high facing west, grass on top
      int stone = 0;
      for (int y = 13; y <= 29; y++) stone += texNamed(w.get(p.cx, y, p.cz), "stone");
      CHECK(top(p.cx + 20, p.cz) == 32 && top(p.cx - 10, p.cz) == 12 && stone == 17);
      CHECK(texNamed(w.get(p.cx + 20, 32, p.cz), "grass"));
    }
    if (p.name == "sand") {  // sand 10 deep, a dune 8 high
      int sand = 0;
      for (int y = 3; y <= 12; y++) sand += texNamed(w.get(p.cx - 40, y, p.cz), "sand");
      CHECK(sand == 10 && top(p.cx - 40, p.cz) == 12 && top(p.cx + 30, p.cz) == 20);
      CHECK(texNamed(w.get(p.cx + 30, 20, p.cz), "sand"));
    }
    if (p.name == "mud") {  // mud 8 deep
      int mud = 0;
      for (int y = 5; y <= 12; y++) mud += texNamed(w.get(p.cx, y, p.cz), "mud");
      CHECK(mud == 8 && top(p.cx, p.cz) == 12);
    }
    if (p.name == "snow") {  // 4 of snow on the grass
      int snow = 0;
      for (int y = 13; y <= 16; y++) snow += texNamed(w.get(p.cx, y, p.cz), "snow");
      CHECK(snow == 4 && top(p.cx, p.cz) == 16);
    }
    if (p.name == "forest") {  // trees all over it
      int trunks = 0;
      for (int z = p.cz - 80; z <= p.cz + 80; z++)
        for (int x = p.cx - 80; x <= p.cx + 80; x++)
          trunks += texNamed(w.get(x, 13, z), "bark") && !texNamed(w.get(x - 1, 13, z), "bark") && !texNamed(w.get(x, 13, z - 1), "bark");
      std::printf("arch: forest of %d trees\n", trunks);
      CHECK(trunks >= 40);
    }
    if (p.name == "pond") {  // 2 m (6 blocks) deep in the middle, shallower to its banks
      CHECK(waterDepth(p.cx, p.cz) == 6 && waterDepth(p.cx + 30, p.cz) > 0 && waterDepth(p.cx + 30, p.cz) < 4);
      CHECK(waterDepth(p.cx + 50, p.cz) == 0 && surface(p.cx, p.cz) == 12);
    }
    if (p.name == "lake") {  // 10 m (30 blocks) deep in the middle, in three steps
      CHECK(waterDepth(p.cx, p.cz) == 30 && waterDepth(p.cx + 25, p.cz) == 20 && waterDepth(p.cx + 35, p.cz) == 10);
      CHECK(waterDepth(p.cx + 45, p.cz) == 0);
    }
    if (p.name == "shore") {  // a sea 12 deep to the south, a beach of sand going down into it
      CHECK(waterDepth(p.cx, p.cz + 64) == 12 && waterDepth(p.cx, p.cz + 30) > 0 && waterDepth(p.cx, p.cz + 30) < 12);
      CHECK(waterDepth(p.cx, p.cz - 10) == 0 && texNamed(w.get(p.cx, top(p.cx, p.cz + 30), p.cz + 30), "sand"));
    }
    if (p.name == "river") {  // a river 5 deep from one end of the patch to the other
      CHECK(waterDepth(p.cx, p.cz) >= 4 && waterDepth(p.cx, p.cz - 76) >= 4 && waterDepth(p.cx, p.cz + 76) >= 4);
      CHECK(waterDepth(p.cx + 12, p.cz) == 0);
    }
  };
  auto patch = [&](const char* name) -> const Patch* {
    for (auto& p : kit.patches)
      if (p.name == name) return &p;
    return nullptr;
  };
  for (const char* n : {"flat", "hill", "slope", "cliff", "sand", "mud", "snow", "forest", "pond", "lake", "shore", "river"})
    if (!patch(n)) {
      std::printf("arch: no patch %s in tests/arch.txt\n", n);
      CHECK(false);
    }
  // ---- the land, patch by patch, each checked as soon as it is made
  double fillMs = 0, listMs = 0;
  int64_t fillCells = 0, listCells = 0;
  double t0 = now();
  int lines = 0;
  int64_t cells = 0;
  for (auto& p : kit.patches) {
    CHECK(focus(p.cx, p.cz));
    uint32_t s0 = reg.stateCount(), x0 = reg.xformCount();
    for (auto& line : p.lines) {
      Cost k = measure(line);
      CHECK(!k.failed);
      lines++;
      cells += k.cells;
      if (line.rfind("/fill ", 0) == 0) fillMs += k.mainMs, fillCells += k.cells;
      if (line.rfind("/flood ", 0) == 0) listMs += k.mainMs - k.firstMs, listCells += k.cells;
    }
    checkPatch(p);
    if (reg.stateCount() != s0 || reg.xformCount() != x0)
      std::printf("arch: patch %s added %u states and %u turns\n", p.name.c_str(), reg.stateCount() - s0, reg.xformCount() - x0);
  }
  std::printf("arch: the land made by %d lines, %lld blocks changed (%.1f s, of which %.1f s loading)\n", lines, (long long)cells,
              now() - t0, loadS);
  // ---- today's buildings on it: where the tour builds them, timed
  std::printf("arch: today's builder (main thread, 1.5 ms a frame as the game gives it):\n");
  for (auto& s : kit.sites) {
    const Patch* near = &kit.patches[0];
    auto d2 = [&](const Patch& p) { return (p.cx - s.at.x) * (p.cx - s.at.x) + (p.cz - s.at.z) * (p.cz - s.at.z); };
    for (auto& p : kit.patches)
      if (d2(p) < d2(*near)) near = &p;
    CHECK(focus(near->cx, near->cz));
    int g = surface(s.at.x, s.at.z);
    if (g != s.at.y) std::printf("arch: site %s: the ground is at %d, not %d (tests/arch.txt)\n", s.name.c_str(), g, s.at.y);
    CHECK(g == s.at.y);
    Cost k = measure(s.line);
    CHECK(!k.failed && env.said("Built a") && k.cells > 0);
    std::printf("  %-13s %6lld blocks, %3d frames, main thread %6.1f ms (first %5.1f ms, longest slice %5.1f ms), new: %u states %u materials %u turns\n",
                s.name.c_str(), (long long)k.cells, k.frames, k.mainMs, k.firstMs, k.maxSliceMs, k.states, k.materials, k.xforms);
  }
  if (fillCells && listCells)
    std::printf("arch: edits, main thread per 10,000 blocks: an area (fill) %.2f ms, a list (flood, after its search) %.2f ms\n",
                fillMs * 1e4 / (double)fillCells, listMs * 1e4 / (double)listCells);
  std::printf("arch: the block tables now: %u states, %u materials, %u turns\n", reg.stateCount(), reg.materialCount(), reg.xformCount());
}
