#pragma once
// Small crypto helpers for multiplayer signalling. Room codes become a topic name (so friends find each other on
// public message brokers) and a key; everything sent through the brokers is encrypted and authenticated with
// that key (SHA-256 counter-mode stream + HMAC-SHA256), so the brokers and anyone listening see only noise.
#include <cstdint>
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

std::string base64Encode(const std::vector<uint8_t>& d);
bool base64Decode(const std::string& s, std::vector<uint8_t>& out);
