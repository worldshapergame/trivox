#pragma once
// Multiplayer. One player's world is the game (the host); friends join it from anywhere with a room code, on
// Windows, Linux and Android alike. There is no game server: devices connect directly (net/transport.h), and
// public relays only carry the encrypted "how to reach me" notes that start a connection (net/signal.h).
//
// The host is in charge. Clients generate untouched terrain themselves from the world's seed and get every
// chunk the host has changed from the host. Their own edits show at once and go to the host, which applies them
// and passes them on; falling sand, water, fire and loose bodies run only on the host, which sends what moved.
// Everyone sends where they are 20 times a second; the host passes that on.
//
// Mods: a client loads exactly the host's mods, in the host's order. Mods it already has (same content) are used
// as they are; the rest are downloaded from the host for the visit (after the player agrees) into a separate
// folder that is deleted when they leave, so their own mods and settings are never touched. Anyone in a game can
// share its code: it always leads to the host, so joining a friend who is only visiting works too.
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "core/math.h"
#include "net/crypto.h"
#include "net/signal.h"
#include "net/transport.h"
#include "phys/bodies.h"

class App;
class Game;

// why a visitor's direct connection to the host failed, from what each side said about its network (a byte in the
// offer and the answer; see netgame.cpp)
std::string connectFailure(uint8_t mine, uint8_t host);

class NetGame {
 public:
  explicit NetGame(App& app);
  ~NetGame();
  enum class Role { Off, Host, Client };
  // a client's way in
  enum class Step { None, Finding, Connecting, Welcome, ConfirmMods, Downloading, Loading, Playing };
  Role role = Role::Off;
  Step step = Step::None;
  std::string code;    // the room code to share (XXXX-XXXX)
  std::string status;  // what is happening (shown on the Play together screen)

  bool openToFriends(std::string& err);   // host: the running world becomes a game friends can join
  void join(const std::string& typed);    // client: join the game of this code
  void leave(const std::string& why = "");
  void acceptMods(bool yes);              // client: download the mods the game needs (or give up)
  void update(float dt);                  // every frame, on the main thread

  struct ModNeed { std::string id, name, version, hash; uint32_t size = 0; bool have = false; };
  std::vector<ModNeed> mods;               // the game's mods (client), and which this device lacks
  size_t dlDone = 0, dlTotal = 0;          // download progress (bytes)
  struct PlayerInfo { int id; std::string name; uint32_t color; };
  std::vector<PlayerInfo> playerList() const;  // everyone in the game, this player first
  bool busy() const { return role != Role::Off; }
  std::string sessionDir() const;          // the visit's downloaded mods and world copy (client)

  // keeping players in check (Play together > Players). Names are what players call themselves, so blocking is by
  // name: enough to keep a stranger's messages away, not proof of who someone is.
  std::string nameOf(int id) const;
  bool muted(int id) const;                // their chat is hidden here (muted in this game, or blocked)
  void setMuted(int id, bool on);          // for this game only
  void block(int id);                      // from now on: their chat is hidden, and a host removes them and keeps them out
  void kick(int id);                       // (host) removes them from the game; the code still lets them back in
  std::string reportText(int id) const;    // who, and what they said lately, for a report

  // test hooks
  int readyClients() const;

 private:
  struct Remote {
    int id = 0;
    std::string name;
    uint32_t color = 0;
    bool hasState = false;
    vec3 pos, shown;
    float yaw = 0, pitch = 0;
    uint8_t flags = 0;
    vec3 eye, dir{0, 0, -1};
    double lastState = 0;
    uint32_t held = 0;  // (host) the block they held when they last ran a command
    bool hasMark = false;  // (host) their `there` on a phone (the block they tapped last in Tweak mode)
    ivec3 mark{0, 0, 0};
  };
  struct Client {  // (host) a connected or connecting friend
    int id = 0;
    std::string sigId;
    std::shared_ptr<Peer> peer;
    enum St { Ice, Hello, Ready } st = Ice;
    double created = 0;
    bool bye = false;  // said goodbye
    double dropAt = 0;  // (removed or refused) when the connection is closed, once the reason has gone out
    std::string dropWhy;
    std::string answer;
    double lastAnswer = -100;
    uint8_t nat = 0;  // what it said about its network
    Remote r;
    std::deque<ivec3> chunkReqs;
    uint32_t heldSent = 0;
    bool selSeen = false;  // the last selection their ghost carried (Select)
    ivec3 selLo{0, 0, 0}, selHi{0, 0, 0};
    struct ModSend { std::vector<uint8_t> zip; std::string id; size_t off = 0; };
    std::deque<ModSend> modSends;
  };
  struct OutEdit { ivec3 p; uint32_t s; int from; };
  struct PendingEdit { ivec3 p; uint32_t s; int from; double until; };
  struct BodySent { uint32_t mesh; vec3 pos; uint8_t state; vec4 q; bool turned; };

  Game* game() const;
  void reset();
  void attachHost();
  void attachClient();
  void detachGame();
  void hostUpdate(float dt);
  void hostSignal();
  void hostMessage(Client& c, const std::vector<uint8_t>& m);
  void hostDatagram(Client& c, const std::vector<uint8_t>& m);
  void hostDropClient(size_t index, const std::string& why);
  void hostFlushBodies(bool force);
  void sendTo(Client& c, const std::vector<uint8_t>& m);
  void broadcast(const std::vector<uint8_t>& m, int except = -1);
  std::vector<uint8_t> defsMsg();  // the names of the world's definitions (H_DEFS)
  std::vector<uint8_t> welcomeFor(const Client& c);
  std::vector<uint8_t> startFor(const Client& c);
  void clientUpdate(float dt);
  void clientMessage(const std::vector<uint8_t>& m);
  void clientDatagram(const std::vector<uint8_t>& m);
  void clientChunks();
  void startLoading();
  void sendHost(const std::vector<uint8_t>& m);
  void fail(const std::string& why);
  void writeEdits(ByteWriter& w, const std::vector<std::pair<ivec3, uint32_t>>& e);
  std::vector<std::pair<ivec3, uint32_t>> readEdits(ByteReader& r);
  void setAvatars(float dt);  // the other players, gliding to where they were last heard of

  App& app_;
  Signal sig_;
  RoomKeys keys_;
  PeerPump pump_;
  bool leaving_ = false;
  double t0_ = 0;
  // host
  std::vector<std::unique_ptr<Client>> clients_;
  int nextId_ = 1;
  std::vector<OutEdit> outEdits_;
  std::vector<PendingEdit> pending_;
  std::unordered_map<uint32_t, BodySent> bodiesSent_;
  double lastBodies_ = 0, lastPlayers_ = 0, lastTime_ = 0;
  std::map<std::string, std::vector<uint8_t>> modZips_;
  // client
  std::shared_ptr<Peer> host_;
  std::string mySig_;
  double lastOffer_ = -100, stepT0_ = 0;
  uint8_t myNat_ = 0, hostNat_ = 0;  // what each side said about its network (natByte() in netgame.cpp)
  int myId_ = 0;
  std::string worldName_;
  std::string paramsJson_;
  double hostTime_ = 0.3;
  int64_t hostDay_ = 0;
  bool hostCycle_ = true;
  vec3 spawn_;              // where the host stood when we joined (voxels)
  bool besideHost_ = false;  // move next to it once the world there is ready
  std::vector<std::string> texNames_, modelNames_;
  std::map<std::string, std::vector<uint8_t>> dl_;  // downloads in progress (id -> bytes)
  std::map<std::string, uint32_t> dlSize_;
  std::vector<Remote> others_;                      // the other players (client view; host uses clients_)
  std::unordered_set<ivec3, IVec3Hash> need_, requested_;
  std::mutex arrivedMu_;
  std::unordered_map<ivec3, std::vector<uint8_t>, IVec3Hash> arrived_;  // chunk data waiting for its chunk
  std::vector<std::pair<ivec3, uint32_t>> myEdits_;
  double lastSend_ = 0;
  std::vector<uint8_t> pendingStart_;
  // both
  // my ghost (what I am about to build) as last sent, and when: sent when it changes, 10 times a second at most
  std::vector<uint8_t> ghostSent_;
  double ghostAt_ = 0;
  bool ghostMessage(uint8_t type, std::vector<uint8_t>& out);  // (false: nothing new to send yet)
  std::set<int> muted_;
  std::map<int, std::deque<std::string>> said_;  // each player's last lines of chat (for a report)
  void heard(int from, const std::string& line);
  void refuse(Client& c, const std::string& why, const std::string& logWhy);
};
