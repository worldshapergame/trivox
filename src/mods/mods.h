#pragma once
// Lua 5.4 mod system. The built-in game content ("base") is itself a mod embedded in the binary.
// Mods can register textures, models, custom GLSL texture patterns and reactions, hook events
// (tick, place, break, chat, HUD drawing, pointer input, chunk generation, network messages),
// change settings and worldgen parameters, and read/write the world.
#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <mutex>
#include <functional>
#include "core/math.h"
#include "core/json.h"

struct lua_State;
class Registry;

struct ModInfo {
  std::string id, name, version = "1.0", author, description;
  std::vector<std::string> deps;
  bool enabled = true;
  bool builtin = false;
  std::string dir;      // on-disk folder (empty for builtin)
  std::string hash;     // content hash (hex) for multiplayer comparison
  std::string error;    // last load error
};

// Callbacks the game provides to the Lua API (keeps the mod layer independent of game code).
struct ModHooks {
  std::function<uint32_t(int, int, int)> getBlock;
  std::function<void(int, int, int, uint32_t)> setBlock;
  std::function<vec3()> playerPos;
  std::function<vec2()> playerLook;  // yaw, pitch
  std::function<bool(ivec3&)> playerThere;  // the block the player looks at (false: the sky)
  // a faint block under the chat lines (game.chat_live): a title line, then the last lines of text; both empty: none
  std::function<void(const std::string& title, const std::string& text)> chatLive;
  // starts the player's AI program (Ollama) on this computer for 127.0.0.1:port (false: why not)
  std::function<bool(int port, std::string& why)> startAi;
  std::function<void(vec3)> teleport;
  std::function<bool()> playerFlying;
  std::function<void(bool)> setFlying;
  std::function<void(const std::string&)> chat;            // send chat as local player
  std::function<void(const std::string&)> toast;           // show a message on screen
  std::function<void(const std::string&, const std::string&)> netSend;  // channel, data -> all peers
  std::function<void(float, float, const std::string&, float, uint32_t)> drawText;
  std::function<void(float, float, float, float, uint32_t)> drawRect;
  std::function<vec2(const std::string&, float)> textSize;  // (how wide and tall game.text would draw it)
  // a line in this screen's chat only (kind: -1 plain, 0 info, 1 done, 2 error, 3 warning, 5 the AI helper)
  std::function<void(const std::string&, int)> show;
  std::function<std::string(const std::string&)> getSetting;
  std::function<void(const std::string&, const std::string&)> setSetting;
  std::function<double()> getTime;   // the world's clock: days since it began (the fraction is the time of day)
  std::function<void(double)> setTime;  // (shared with everyone in the world)
  std::function<int()> heldSlot;
  std::function<uint32_t(int)> hotbarGet;
  std::function<void(int, uint32_t)> hotbarSet;
  // commands: run a line as the local player; a command block's data (CmdBlock::toJson) at a cell, read or set
  std::function<void(const std::string&)> runCommand;
  // ...and what became of it (game.run): whether it could be read (the mistake, its column from 1), and done once it
  // has finished (blocks changed, the first error, what its commands said). undoGroup: one undo takes back all the
  // lines of that group; quiet: what the commands say goes only to the job, not to the chat
  struct Job {
    bool ok = true;
    std::string error;
    int column = 0;
    int task = 0;  // (0: nothing to run, or not run here: a visitor's lines run where the world is)
  };
  struct JobOpts {
    std::string undoGroup;
    bool quiet = false;
  };
  using JobDone = std::function<void(bool ok, int64_t blocks, const std::string& err, const std::vector<std::string>& said)>;
  std::function<Job(const std::string& line, const JobOpts& opts, JobDone done)> runJob;
  std::function<bool(ivec3, Json&)> cmdBlockGet;
  std::function<bool(ivec3, const Json&)> cmdBlockSet;
  // the open world's folder (game.store keeps files in its mods/ folder; empty: no world)
  std::function<std::string()> worldDir;
  // whether this side runs the world (alone, or as the host): false for a visitor
  std::function<bool()> hosting;
};
extern ModHooks g_modHooks;

class LuaHost {
 public:
  ~LuaHost();
  void reset(Registry* reg);
  void close();
  bool run(const std::string& code, const std::string& chunkName, std::string& err);
  lua_State* L = nullptr;
  std::recursive_mutex mu;
  Registry* reg = nullptr;
  std::string currentMod;
  std::function<bool(const std::string& rel, std::vector<uint8_t>& out)> readFile;  // for the mod being loaded

  // events (cheap no-ops when no handler is registered)
  bool has(const char* ev);
  void tick(float dt);
  bool place(ivec3 p, uint32_t state);    // false: cancelled
  bool breakBlock(ivec3 p, uint32_t old); // false: cancelled
  bool chat(const std::string& who, const std::string& msg);  // false: swallow
  bool command(const std::string& who, const std::string& line);  // a line of commands about to run (false: not)
  void drawHud(int w, int h);
  bool pointer(const char* kind, float x, float y);  // true: consumed
  void chunkGenerated(ivec3 cpos, uint32_t* cells);  // CS^3 cells; called from worker threads
  void netMessage(const std::string& from, const std::string& channel, const std::string& data);
  void worldLoaded();  // the world was opened (its ground may not be there yet: bookkeeping only)
  void worldReady();   // the ground around the player is there and they stand on it (build from here)
  void worldClosed();  // game.after's timers and game.run's jobs go with the world
  std::vector<std::string> log;  // recent mod log lines
  std::string* capture = nullptr;  // (the `lua` command: where print() goes while it runs)

  // game.run's jobs that ended and game.after's timers: run from tick (on the main thread, never inside game.run)
  struct JobEnd {
    int jobRef, fnRef;
    bool ok;
    int64_t blocks;
    std::string error;
    std::vector<std::string> said;
  };
  std::vector<JobEnd> jobsEnded;
  struct Timer {
    double at;
    int fnRef;
  };
  std::vector<Timer> timers;
  double clock = 0;  // seconds of tick so far
  uint32_t generation = 0;  // (a new Lua state: what the old one waited for is dropped)

  // game.ai: requests to the player's own AI server (setting "ai server"), each on a thread of its own; the lines of
  // the answer as they arrive and the whole answer reach Lua from tick
  struct AiMail;
  std::shared_ptr<AiMail> aiMail;
  struct AiPending {
    int doneRef = -1, lineRef = -1;
    std::shared_ptr<std::atomic<bool>> cancel;
  };
  std::map<int, AiPending> aiPending;
  int aiNext = 1;
  void aiStopAll();  // (a new Lua state, the world closing: what was asked is dropped)

 private:
  int eventsRef_ = -1;
  bool hasAny_ = false;
  std::vector<std::string> registered_;
};

class ModManager {
 public:
  void init(const std::string& modsDir);
  void scan();
  void saveConfig();
  std::vector<ModInfo> mods;  // load order; mods[0] is base
  // import: a single .lua, a mod .zip, or a zip containing many mods (folders or nested zips)
  bool importFile(const std::string& path, std::string& msg);
  bool importBytes(const std::string& filename, const std::vector<uint8_t>& bytes, std::string& msg);
  bool remove(const std::string& id);
  void move(int index, int delta);
  void setEnabled(int index, bool e);
  int find(const std::string& id) const;
  // run every enabled mod in order into a fresh registry/Lua state
  bool loadAll(Registry& reg, std::string& errors);
  bool readModFile(const ModInfo& m, const std::string& rel, std::vector<uint8_t>& out) const;
  std::vector<uint8_t> packMod(const ModInfo& m) const;        // zip of the mod (network transfer)
  std::string fingerprint() const;                             // ids+hashes of enabled mods
  std::vector<std::string> enabledList() const;                // "id@hash"
  // multiplayer: the mods of the world being visited, in its order (the player's own copies where they are the
  // same, the rest downloaded for this visit); loadAll uses them instead of the player's own list while active
  std::vector<ModInfo> session;
  bool sessionActive = false;
  std::vector<ModInfo>& active() { return sessionActive ? session : mods; }
  const std::vector<ModInfo>& active() const { return sessionActive ? session : mods; }
  ModInfo modFromDir(const std::string& id, const std::string& dir) const;  // a mod folder (name, hash...)
  static bool unpackZip(const std::vector<uint8_t>& zip, const std::string& dir);
  LuaHost lua;
  std::string modsDir;
  bool dirty = false;  // content changed: reload needed

 private:
  bool installTree(const std::string& id, const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files, std::string& msg);
  void computeHash(ModInfo& m) const;
  bool readMeta(ModInfo& m);
};
extern ModManager* g_mods;
