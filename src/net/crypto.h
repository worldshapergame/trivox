#pragma once
// Small crypto helpers for multiplayer signalling. Room codes become a topic name (so friends find each other on
// public message brokers) and a key; everything sent through the brokers is encrypted and authenticated with
// that key (SHA-256 counter-mode stream + HMAC-SHA256), so the brokers and anyone listening see only noise.
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

void randomBytes(uint8_t* out, size_t n);
std::string randomHex(size_t bytes);
void hmacSha256(const uint8_t* key, size_t keyLen, const uint8_t* msg, size_t n, uint8_t out[32]);

// room codes: 8 characters from an alphabet without look-alikes (0/O, 1/I/L), shown as XXXX-XXXX
std::string newRoomCode();
std::string normalizeRoomCode(const std::string& typed);  // "" if it is not a valid code
std::string formatRoomCode(const std::string& code);
struct RoomKeys {
  uint8_t key[32];
  std::string topic;
};
RoomKeys roomKeys(const std::string& code);

std::vector<uint8_t> sealBox(const uint8_t key[32], const std::vector<uint8_t>& plain);
bool openBox(const uint8_t key[32], const std::vector<uint8_t>& box, std::vector<uint8_t>& plain);

// The direct link between two players (net/transport.h). Every datagram is encrypted and authenticated with
// ChaCha20-Poly1305 under a key for its direction, made from the room key and both sides' ICE credentials (random
// for each connection, and exchanged only through the sealed signalling): someone on the same network sees noise,
// and no one without the room code can send anything a player would accept. A datagram is
// [type][counter, 8 bytes][ciphertext][tag, 16 bytes]; the type is authenticated too, and a counter already seen
// (a replayed datagram) is refused.
class LinkCipher {
 public:
  static constexpr size_t kOverhead = 1 + 8 + 16;
  // false if either description lacks its ICE credentials, or the keys are already set (once per connection)
  bool setKeys(const uint8_t roomKey[32], const std::string& localSdp, const std::string& remoteSdp);
  bool ready() const;
  // out must have room for n + kOverhead bytes; returns the datagram's size, 0 without keys
  size_t seal(uint8_t type, const uint8_t* p, size_t n, uint8_t* out);
  bool open(const uint8_t* d, size_t n, uint8_t& type, std::vector<uint8_t>& plain);
  // (tests) the direction keys, as both sides make them
  static bool directionKey(const uint8_t roomKey[32], const std::string& fromSdp, const std::string& toSdp, uint8_t out[32]);

 private:
  mutable std::mutex mu_;
  bool ready_ = false;
  uint8_t send_[32] = {0}, recv_[32] = {0};
  uint64_t sent_ = 0;   // the next counter to send
  uint64_t top_ = 0;    // the highest counter received (+1; 0 = none yet)
  uint64_t seen_ = 0;   // which of the 64 counters below top_ arrived (bit i: top_ - 1 - i)
};

std::string base64Encode(const std::vector<uint8_t>& d);
bool base64Decode(const std::string& s, std::vector<uint8_t>& out);
