// Tutorial pictures made by running commands in a little world of their own (see scenes.h).
#include "game/scenes.h"
#include <algorithm>
#include <cmath>
#include "cmd/host.h"
#include "cmd/parser.h"
#include "core/util.h"
#include "gen/worldgen.h"
#include "world/registry.h"
#include "world/world.h"

namespace {
constexpr int kNoGround = -1000000;
constexpr int kSite = 96;        // pictures are made this far apart (x), each on untouched ground
constexpr int kHalf = 16;        // a picture's box: 32 cells across, centred on `there`
constexpr int kBelow = 6;        // ... from this far under the ground
constexpr double kTimeout = 25;  // seconds one picture may take
}  // namespace

// the commands' view of the little world: one player, standing south of `there` and looking at it
struct SceneMaker::Env : cmd::CmdEnv {
  World& w;
  cmd::PlayerInfo me;
  uint32_t holding = 0;
  std::vector<std::pair<int, std::string>> out;
  explicit Env(World& w_) : w(w_) {}
  World& world() override { return w; }
  std::vector<cmd::PlayerInfo> players() override { return {me}; }
  void output(int, const std::string& text, int kind) override { out.push_back({kind, text}); }
  void teleport(int, vec3 feet) override {
    me.feet = feet;
    me.eye = feet + vec3(0, 5.4f, 0);
  }
  void setFlying(int, bool on) override { me.flying = on; }
  void look(int, float yaw, float pitch) override {
    me.yaw = yaw;
    me.pitch = pitch;
    me.look = vec3(std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw));
  }
  bool give(int, uint32_t s, int) override { holding = s; return true; }
  uint32_t held(int) override { return holding; }
  void edited(const std::vector<std::pair<ivec3, uint32_t>>&, const std::vector<uint32_t>&) override {}
  double now() override { return nowSeconds(); }
};

struct SceneMaker::Job {
  int id = -1;
  int phase = 0;
  ivec3 o{0, 0, 0};  // `there`: the ground block in the middle of the picture
  std::string setup, line;
  std::vector<std::string> specs;  // blocks
  std::vector<uint32_t> pristine, before, after;  // the box (see kHalf, kBelow) as it was, before the line, after
  std::vector<cmd::PreviewShape> shapes;
  size_t outFrom = 0;
  double t0 = 0;
};

SceneMaker::SceneMaker(Registry& reg, std::string dir) : reg_(reg), dir_(std::move(dir)) { ground_ = kNoGround; }
SceneMaker::~SceneMaker() { close(); }

int SceneMaker::request(const std::string& kind, const std::string& text) {
  std::string key = kind + ":" + text;
  auto it = byKey_.find(key);
  if (it != byKey_.end()) return it->second;
  int id = (int)pics_.size();
  pics_.emplace_back();
  pics_.back().blocks = kind == "blocks";
  asked_.push_back({kind, text});
  byKey_[key] = id;
  queue_.push_back(id);
  return id;
}

const ScenePicture* SceneMaker::get(int id) const { return id >= 0 && id < (int)pics_.size() ? &pics_[(size_t)id] : nullptr; }
bool SceneMaker::idle() const { return queue_.empty() && !job_; }

void SceneMaker::open() {
  removeTree(dir_);
  makeDirs(dir_);
  world_ = std::make_unique<World>(reg_);
  GenParams gp;
  gp.applyPreset(4);  // flat grass, nothing else
  gp.seed = 20261205;
  world_->init(gp, dir_);
  env_ = std::make_unique<Env>(*world_);
  env_->me.id = 0;
  env_->me.name = "you";
  host_ = std::make_unique<cmd::CommandHost>(*env_);
  host_->timeoutSec = kTimeout;
  host_->setRule("time passes", false);
  ground_ = kNoGround;
}

void SceneMaker::close() {
  job_.reset();
  host_.reset();
  env_.reset();
  if (world_) {
    world_.reset();
    removeTree(dir_);
  }
}

void SceneMaker::update(double budgetMs) {
  if (!world_ && queue_.empty()) return;
  if (!world_) open();
  double t0 = nowSeconds();
  for (int guard = 0; guard < 64; guard++) {
    vec3 c = job_ ? vec3((float)job_->o.x, (float)job_->o.y, (float)job_->o.z) : vec3((float)(nextSite_ * kSite + CS / 2), 0, (float)(CS / 2));
    world_->update(c + vec3(0.5f, 0.5f, 0.5f), 1, ground_ == kNoGround ? 3 : 1);
    if (host_->busy()) host_->update(std::max(0.5, budgetMs - (nowSeconds() - t0) * 1000));
    if (!step()) break;
    if ((nowSeconds() - t0) * 1000 > budgetMs) break;
  }
  if (!job_ && queue_.empty()) close();  // (every picture made: the little world goes)
}

// One step of the picture being made; false when it has to wait for the world (chunks, edits)
bool SceneMaker::step() {
  if (!job_) {
    if (queue_.empty()) return false;
    job_ = std::make_unique<Job>();
    job_->id = queue_.front();
    queue_.pop_front();
    auto& a = asked_[(size_t)job_->id];
    if (a.first == "blocks") {
      for (auto& s : strSplit(a.second, ';')) {
        size_t b = s.find_first_not_of(' '), e = s.find_last_not_of(' ');
        if (b != std::string::npos) job_->specs.push_back(s.substr(b, e - b + 1));
      }
    } else {
      size_t arrow = a.second.find("=>");
      if (arrow != std::string::npos) {
        job_->setup = a.second.substr(0, arrow);
        job_->line = a.second.substr(arrow + 2);
        pics_[(size_t)job_->id].twoPictures = true;
      } else {
        job_->line = a.second;
      }
    }
    job_->o = ivec3(nextSite_++ * kSite + CS / 2, 0, CS / 2);  // (the middle of a chunk: the box is one chunk across)
    job_->t0 = nowSeconds();
    job_->outFrom = env_->out.size();  // (what earlier pictures said is not this one's)
    pics_[(size_t)job_->id].state = ScenePicture::RUNNING;
  }
  Job& j = *job_;
  ScenePicture& pic = pics_[(size_t)j.id];
  auto fail = [&](const std::string& why) {
    pic.state = ScenePicture::FAILED;
    pic.error = why;
    host_->cancel(0);
    job_.reset();
    return true;
  };
  if (nowSeconds() - j.t0 > kTimeout) {
    std::string last;
    for (size_t i = j.outFrom; i < env_->out.size(); i++) last += " " + env_->out[i].second;
    return fail(std::string("it took too long (") + (j.phase == 0 ? "the world did not load" : "the commands did not finish") + ")" + last);
  }
  auto ready = [&](ivec3 lo, ivec3 hi) {
    for (int cy = lo.y >> CS_BITS; cy <= hi.y >> CS_BITS; cy++)
      for (int cz = lo.z >> CS_BITS; cz <= hi.z >> CS_BITS; cz++)
        for (int cx = lo.x >> CS_BITS; cx <= hi.x >> CS_BITS; cx++)
          if (!world_->chunkReady(ivec3(cx, cy, cz))) return false;
    return true;
  };
  const ivec3 lo(j.o.x - kHalf, ground_ - kBelow, j.o.z - kHalf), hi(j.o.x + kHalf - 1, ground_ - kBelow + 2 * kHalf - 1, j.o.z + kHalf - 1);
  auto snapshot = [&](std::vector<uint32_t>& out) {
    out.assign((size_t)(2 * kHalf) * (2 * kHalf) * (2 * kHalf), 0);
    size_t k = 0;
    for (int y = lo.y; y <= hi.y; y++)
      for (int z = lo.z; z <= hi.z; z++)
        for (int x = lo.x; x <= hi.x; x++) out[k++] = world_->get(x, y, z);
  };
  auto run = [&](const std::string& line) {
    j.outFrom = env_->out.size();
    host_->run(line, 0, true);
  };
  auto failedSince = [&](std::string& why) {
    for (size_t i = j.outFrom; i < env_->out.size(); i++)
      if (env_->out[i].first == 2) { why = env_->out[i].second; return true; }
    return false;
  };
  switch (j.phase) {
    case 0: {  // the ground (once), then the chunks of this picture's box
      if (ground_ == kNoGround) {
        if (!ready(ivec3(j.o.x, -96, j.o.z), ivec3(j.o.x, 95, j.o.z))) return false;
        for (int y = 95; y >= -96 && ground_ == kNoGround; y--)
          if (world_->get(j.o.x, y, j.o.z)) ground_ = y;
        if (ground_ == kNoGround) return fail("no ground");
        return true;
      }
      j.o.y = ground_;
      if (!ready(lo, hi)) return false;  // (what reaches further, such as a house, waits for its chunks as commands do)
      // you: 8 blocks south of there, looking at it
      cmd::PlayerInfo& me = env_->me;
      me.feet = vec3((float)j.o.x + 0.5f, (float)ground_ + 1, (float)j.o.z + 8.5f);
      me.eye = me.feet + vec3(0, 5.4f, 0);
      me.look = normalize(vec3((float)j.o.x + 0.5f, (float)ground_ + 0.5f, (float)j.o.z + 0.5f) - me.eye);
      me.yaw = 0;
      me.pitch = std::asin(me.look.y);
      me.hasMark = true;
      me.mark = j.o;
      env_->holding = reg_.simple(reg_.modelFull, std::max(0, reg_.textureId("stone")));
      snapshot(j.pristine);
      j.phase = 1;
      if (!j.setup.empty()) run(j.setup);
      return true;
    }
    case 1: {  // the setup ran: the picture before the line; what the line names; run it
      if (host_->busy()) return false;
      std::string why;
      if (failedSince(why)) return fail(why);
      if (!j.specs.empty()) {  // blocks: each one placed in a row, and what it became read back
        std::string all;
        for (size_t i = 0; i < j.specs.size(); i++)
          all += (i ? "; " : "") + std::string("place ") + j.specs[i] + " at " + std::to_string(j.o.x + 3 * (int)i) + " " +
                 std::to_string(ground_ + 3) + " " + std::to_string(j.o.z);
        run(all);
        j.phase = 2;
        return true;
      }
      snapshot(j.before);
      cmd::ParseOpts po;
      po.isDefinition = host_->isDefinition;
      cmd::ScriptP sc = cmd::parse(reg_, j.line, po);
      if (const cmd::Diag* d = sc->firstError()) return fail(d->msg);
      cmd::Ctx ctx;
      ctx.player = 0;
      ctx.session = 0;
      host_->preview(*sc, ctx, j.shapes);
      run(j.line);
      j.phase = 2;
      return true;
    }
    case 2: {  // the line ran: the picture after it
      if (host_->busy()) return false;
      std::string why;
      if (failedSince(why)) return fail(why);
      for (size_t i = j.outFrom; i < env_->out.size(); i++) pic.said += (pic.said.empty() ? "" : " ") + env_->out[i].second;
      if (!j.specs.empty()) {
        for (size_t i = 0; i < j.specs.size(); i++) {
          pic.states.push_back(world_->get(j.o.x + 3 * (int)i, ground_ + 3, j.o.z));
          pic.labels.push_back(j.specs[i]);
        }
        pic.state = ScenePicture::DONE;
        job_.reset();
        return true;
      }
      snapshot(j.after);
      if (j.before.empty()) j.before = j.pristine;
      // what changed (from the untouched ground) in either picture, and what the line names: the part to show
      auto at = [&](const std::vector<uint32_t>& v, ivec3 p) {
        return v[((size_t)(p.y - lo.y) * (2 * kHalf) + (size_t)(p.z - lo.z)) * (2 * kHalf) + (size_t)(p.x - lo.x)];
      };
      ivec3 blo(j.o.x - 2, ground_, j.o.z - 2), bhi(j.o.x + 2, ground_ + 1, j.o.z + 2);
      int lowest = ground_;
      for (int y = lo.y; y <= hi.y; y++)
        for (int z = lo.z; z <= hi.z; z++)
          for (int x = lo.x; x <= hi.x; x++) {
            ivec3 p(x, y, z);
            uint32_t was = at(j.pristine, p);
            if (at(j.after, p) != was || (pic.twoPictures && at(j.before, p) != was)) {
              blo = ivec3(std::min(blo.x, x), std::min(blo.y, y), std::min(blo.z, z));
              bhi = ivec3(std::max(bhi.x, x), std::max(bhi.y, y), std::max(bhi.z, z));
              if (y < lowest) lowest = y;
            }
          }
      for (auto& s : j.shapes)
        for (const vec3& q : s.lines) {
          ivec3 p((int)std::floor(q.x), (int)std::floor(q.y), (int)std::floor(q.z));
          p = ivec3(std::clamp(p.x, lo.x, hi.x), std::clamp(p.y, lo.y, hi.y), std::clamp(p.z, lo.z, hi.z));
          blo = ivec3(std::min(blo.x, p.x), std::min(blo.y, p.y), std::min(blo.z, p.z));
          bhi = ivec3(std::max(bhi.x, p.x), std::max(bhi.y, p.y), std::max(bhi.z, p.z));
        }
      // a slab of the ground under it all (a little wider), two cells deep under what was dug
      blo = ivec3(std::max(lo.x, blo.x - 1), std::max(lo.y, std::min(blo.y, lowest) - 2), std::max(lo.z, blo.z - 1));
      bhi = ivec3(std::min(hi.x, bhi.x + 1), std::min(hi.y, bhi.y), std::min(hi.z, bhi.z + 1));
      ivec3 mid((blo.x + bhi.x) >> 1, (blo.y + bhi.y) >> 1, (blo.z + bhi.z) >> 1);
      auto cells = [&](const std::vector<uint32_t>& v, std::vector<std::pair<ivec3, uint32_t>>& out) {
        for (int y = blo.y; y <= bhi.y; y++)
          for (int z = blo.z; z <= bhi.z; z++)
            for (int x = blo.x; x <= bhi.x; x++) {
              uint32_t s = at(v, ivec3(x, y, z));
              ivec3 r = ivec3(x, y, z) - mid;
              if (s && r.x >= -16 && r.y >= -16 && r.z >= -16 && r.x < 16 && r.y < 16 && r.z < 16) out.push_back({r, s});
            }
      };
      cells(j.after, pic.after);
      if (pic.twoPictures) cells(j.before, pic.before);
      vec3 m((float)mid.x, (float)mid.y, (float)mid.z);
      for (auto& s : j.shapes) {
        ScenePicture::Line l;
        l.area = s.area;
        for (const vec3& q : s.lines) l.pts.push_back(q - m);
        pic.lines.push_back(std::move(l));
      }
      pic.state = ScenePicture::DONE;
      job_.reset();
      return true;
    }
    default: break;
  }
  return false;
}
