// Trivox commands: command blocks (see cmdblocks.h).
#include "cmd/cmdblocks.h"
#include <algorithm>
#include <cmath>
#include "phys/bodies.h"
#include "world/chunk.h"

namespace cmd {

static const char* kTriggerNames[TR_COUNT] = {"manual", "every", "near", "while near", "step", "touch", "load", "change", "signal"};
const char* triggerName(int t) { return t >= 0 && t < TR_COUNT ? kTriggerNames[t] : "manual"; }
int triggerFromName(const std::string& s) {
  for (int i = 0; i < TR_COUNT; i++)
    if (s == kTriggerNames[i]) return i;
  return -1;
}

static std::string num(double v) {
  char b[32];
  if (std::fabs(v - std::round(v)) < 1e-6) snprintf(b, sizeof b, "%.0f", v);
  else snprintf(b, sizeof b, "%.3g", v);
  return b;
}

std::string CmdBlock::triggerWords() const {
  switch (trigger) {
    case TR_EVERY: return "every " + num(param) + " s";
    case TR_NEAR: return "when a player is near " + num(param);
    case TR_WHILE_NEAR: return "while a player is near " + num(param) + (std::fabs(period - 0.5) > 1e-6 ? " every " + num(period) + " s" : "");
    case TR_STEP: return "when stepped on";
    case TR_TOUCH: return "when touched";
    case TR_LOAD: return "on load";
    case TR_CHANGE: return "when a neighbour changes";
    case TR_SIGNAL: return "on signal " + signal;
    default: return "";
  }
}

std::string CmdBlock::words() const {
  CmdSpec sp;
  sp.b = *this;
  sp.text = !text.empty();
  sp.trigger = sp.enabled = true;
  return sp.words();
}

std::string CmdSpec::words() const {
  std::string s;
  if (text) s += "running {" + (b.text.find('\n') != std::string::npos ? "\n" + b.text + "\n" : " " + b.text + " ") + "}";
  if (trigger && b.trigger != TR_MANUAL) s += (s.empty() ? "" : " ") + b.triggerWords();
  if (enabled && !b.enabled) s += (s.empty() ? "" : " ") + std::string("disabled");
  return s;
}

Json CmdBlock::toJson() const {
  Json j = Json::object();
  j["text"] = text;
  j["trigger"] = std::string(triggerName(trigger));
  if (trigger == TR_EVERY || trigger == TR_NEAR || trigger == TR_WHILE_NEAR) j["param"] = param;
  if (trigger == TR_WHILE_NEAR) j["period"] = period;
  if (trigger == TR_SIGNAL) j["signal"] = signal;
  if (!enabled) j["enabled"] = false;
  return j;
}

CmdBlock CmdBlock::fromJson(const Json& j) {
  CmdBlock b;
  b.text = j["text"].str();
  if (b.text.size() > CMD_TEXT_MAX) b.text.resize(CMD_TEXT_MAX);
  int t = triggerFromName(j["trigger"].str("manual"));
  b.trigger = (uint8_t)(t < 0 ? TR_MANUAL : t);
  b.param = j["param"].num(0);
  b.period = std::max(0.05, j["period"].num(0.5));
  b.signal = j["signal"].str();
  b.enabled = j["enabled"].boolean(true);
  return b;
}

bool isCommandBlock(const Registry& reg, uint32_t s) {
  if (!s) return false;
  static thread_local const Registry* last = nullptr;
  static thread_local int cmdTex = -1;
  static thread_local uint32_t ver = 0;
  if (last != &reg || ver != reg.contentVersion()) {
    last = &reg;
    ver = reg.contentVersion();
    cmdTex = reg.textureId("command");
  }
  if (cmdTex < 0) return false;
  const BlockState& st = reg.state(s);
  for (int i = 0; i < st.n; i++) {
    const Layer& l = st.l[i];
    if (l.texA == cmdTex || (l.mix != 0 && l.texB == cmdTex)) return true;
  }
  return false;
}

bool CmdBlocks::isBlock(uint32_t s) const {
  if (!s) return false;
  auto& cache = const_cast<std::vector<int8_t>&>(isCmd_);
  if (s >= cache.size()) cache.resize((size_t)s + 1024, -1);
  if (cache[s] < 0) cache[s] = isCommandBlock(reg_, s) ? 1 : 0;
  return cache[s] == 1;
}

static ivec3 chunkOf(ivec3 p) { return ivec3(p.x >> CS_BITS, p.y >> CS_BITS, p.z >> CS_BITS); }

void CmdBlocks::index(ivec3 p, int d) {
  // every chunk a cell next to it is in
  ivec3 a = chunkOf(p - ivec3(1, 1, 1)), b = chunkOf(p + ivec3(1, 1, 1));
  for (int y = a.y; y <= b.y; y++)
    for (int z = a.z; z <= b.z; z++)
      for (int x = a.x; x <= b.x; x++) {
        int& n = chunks_[ivec3(x, y, z)];
        n += d;
        if (n <= 0) chunks_.erase(ivec3(x, y, z));
      }
}

const CmdBlock* CmdBlocks::get(ivec3 p) const {
  auto it = map_.find(p);
  return it == map_.end() ? nullptr : &it->second;
}
CmdBlock* CmdBlocks::get(ivec3 p) {
  auto it = map_.find(p);
  return it == map_.end() ? nullptr : &it->second;
}

void CmdBlocks::set(ivec3 p, const CmdBlock& b, bool fromNet) {
  auto it = map_.find(p);
  if (it == map_.end()) {
    it = map_.emplace(p, b).first;
    it->second.log.clear();
    it->second.nextAt = -1;
    it->second.inside = false;
    index(p, 1);
  } else {
    CmdBlock& c = it->second;
    if (c.sameData(b)) return;
    bool timing = c.trigger != b.trigger || c.param != b.param || c.period != b.period;
    c.text = b.text;
    c.trigger = b.trigger;
    c.param = b.param;
    c.period = b.period;
    c.signal = b.signal;
    c.enabled = b.enabled;
    if (timing) c.nextAt = -1;
  }
  if (it->second.text.size() > CMD_TEXT_MAX) it->second.text.resize(CMD_TEXT_MAX);
  version_++;
  if (!fromNet && onChanged) onChanged(p, &it->second);
}

bool CmdBlocks::erase(ivec3 p, bool fromNet) {
  auto it = map_.find(p);
  if (it == map_.end()) return false;
  map_.erase(it);
  index(p, -1);
  version_++;
  if (!fromNet && onChanged) onChanged(p, nullptr);
  return true;
}

void CmdBlocks::park(ivec3 p, ivec3 home) {
  auto it = map_.find(p);
  if (it == map_.end()) return;
  CmdBlock b = std::move(it->second);
  erase(p);
  b.inside = false;
  b.nextAt = -1;
  parked_[home] = std::move(b);
}

void CmdBlocks::parkEntry(ivec3 home, const CmdBlock& b) {
  CmdBlock c = b;
  c.inside = false;
  c.nextAt = -1;
  parked_[home] = std::move(c);
}

bool CmdBlocks::unpark(ivec3 home, ivec3 p) {
  auto it = parked_.find(home);
  if (it == parked_.end()) return false;
  CmdBlock b = std::move(it->second);
  parked_.erase(it);
  std::deque<CmdBlock::Line> log = std::move(b.log);
  set(p, b);
  if (CmdBlock* c = get(p)) c->log = std::move(log);  // (what it said goes with it)
  return true;
}

void CmdBlocks::dropParked(ivec3 home) { parked_.erase(home); }

void CmdBlocks::clear() {
  map_.clear();
  parked_.clear();
  chunks_.clear();
  changed_.clear();
  changedSet_.clear();
  isCmd_.clear();
  version_++;
}

void CmdBlocks::log(ivec3 p, const std::string& text, int kind) {
  CmdBlock* b = get(p);
  if (!b) {
    set(p, CmdBlock());  // (a command block with no commands yet still says what happened)
    b = get(p);
  }
  b->log.push_back({text, kind});
  while (b->log.size() > (size_t)CMD_LOG_LINES) b->log.pop_front();
  logVersion++;
}

bool CmdBlocks::near(ivec3 p) const { return !chunks_.empty() && chunks_.count(chunkOf(p)); }

std::vector<ivec3> CmdBlocks::inBox(ivec3 lo, ivec3 hi) const {
  std::vector<ivec3> out;
  for (auto& e : map_) {
    ivec3 p = e.first;
    if (p.x >= lo.x && p.y >= lo.y && p.z >= lo.z && p.x <= hi.x && p.y <= hi.y && p.z <= hi.z) out.push_back(p);
  }
  std::sort(out.begin(), out.end(), [](ivec3 a, ivec3 b) { return a.y != b.y ? a.y < b.y : a.z != b.z ? a.z < b.z : a.x < b.x; });
  return out;
}

void CmdBlocks::cellChanged(ivec3 p, uint32_t now) {
  if (!near(p)) return;
  auto it = map_.find(p);
  if (it != map_.end() && !isBlock(now)) erase(p);
  for (int f = 0; f < 6; f++) {
    ivec3 q = p + DIRS[f];
    auto jt = map_.find(q);
    if (jt == map_.end() || jt->second.trigger != TR_CHANGE) continue;
    if (changedSet_.insert(q).second) changed_.push_back(q);
  }
}

void CmdBlocks::cellsChanged(const std::vector<std::pair<ivec3, uint32_t>>& edits) {
  if (map_.empty()) return;
  for (auto& e : edits) cellChanged(e.first, e.second);
}

std::vector<ivec3> CmdBlocks::takeChanged() {
  std::vector<ivec3> out;
  out.swap(changed_);
  changedSet_.clear();
  return out;
}

Json CmdBlocks::toJson() const {
  Json j = Json::object();
  j["version"] = 1;
  Json list = Json::array();
  std::vector<ivec3> cells;
  for (auto& e : map_) cells.push_back(e.first);
  std::sort(cells.begin(), cells.end(), [](ivec3 a, ivec3 b) { return a.y != b.y ? a.y < b.y : a.z != b.z ? a.z < b.z : a.x < b.x; });
  for (ivec3 p : cells) {
    const CmdBlock& b = map_.at(p);
    if (b.text.empty() && b.trigger == TR_MANUAL && b.enabled) continue;  // (nothing to keep)
    Json e = b.toJson();
    e["x"] = p.x;
    e["y"] = p.y;
    e["z"] = p.z;
    list.push(e);
  }
  j["blocks"] = list;
  if (!parked_.empty()) {  // (loose ones, by the cell they came from: see park)
    Json loose = Json::array();
    for (auto& e : parked_) {
      Json o = e.second.toJson();
      o["x"] = e.first.x;
      o["y"] = e.first.y;
      o["z"] = e.first.z;
      loose.push(o);
    }
    j["loose"] = loose;
  }
  return j;
}

void CmdBlocks::fromJson(const Json& j) {
  clear();
  const Json& list = j["blocks"];
  for (size_t i = 0; i < list.size(); i++) {
    const Json& e = list[i];
    ivec3 p(e["x"].i(), e["y"].i(), e["z"].i());
    map_.emplace(p, CmdBlock::fromJson(e));
    index(p, 1);
  }
  const Json& loose = j["loose"];
  for (size_t i = 0; i < loose.size(); i++) {
    const Json& e = loose[i];
    parked_[ivec3(e["x"].i(), e["y"].i(), e["z"].i())] = CmdBlock::fromJson(e);
  }
  version_++;
}

void carryWithBodies(Bodies& bodies, std::function<CmdBlocks*()> blocks) {
  // each body cell's home: Body::texel + its cell (the cell it came from, however the body moved since)
  auto forCmdCells = [](const Body& b, CmdBlocks& cb, const std::function<bool(ivec3)>& fn) {
    if (!b.look) return false;
    const BodyShape& s = *b.look;
    for (int y = 0; y < s.size.y; y++)
      for (int z = 0; z < s.size.z; z++)
        for (int x = 0; x < s.size.x; x++)
          if (uint32_t c = s.cells[s.idx(x, y, z)])
            if (cb.isBlock(c) && fn(b.texel + ivec3(x, y, z))) return true;
    return false;
  };
  bodies.onDetach = [blocks](const std::vector<std::pair<ivec3, uint32_t>>& cells) {
    CmdBlocks* cb = blocks();
    if (!cb || cb->size() == 0) return;
    for (auto& c : cells)
      if (cb->get(c.first)) cb->park(c.first, c.first);  // (a body's cells start at home)
  };
  bodies.onMerge = [blocks](const Body& b, ivec3 o, const std::vector<std::pair<ivec3, uint32_t>>& cells) {
    CmdBlocks* cb = blocks();
    if (!cb || cb->parkedCount() == 0) return;
    for (auto& c : cells)
      if (cb->isBlock(c.second)) cb->unpark(b.texel + (c.first - o), c.first);
  };
  bodies.mergeWhenResting = [blocks, forCmdCells](const Body& b) {
    CmdBlocks* cb = blocks();
    if (!cb || cb->parkedCount() == 0 || b.turned) return false;
    return forCmdCells(b, *cb, [cb](ivec3 home) { return cb->parked().count(home) > 0; });
  };
  bodies.onDiscard = [blocks, forCmdCells](const Body& b) {
    CmdBlocks* cb = blocks();
    if (!cb || cb->parkedCount() == 0) return;
    forCmdCells(b, *cb, [cb](ivec3 home) {
      cb->dropParked(home);
      return false;
    });
  };
}

}  // namespace cmd
