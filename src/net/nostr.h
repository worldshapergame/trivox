#pragma once
// A signalling link through a Nostr relay (NIP-01 over a WebSocket); see net/signal.h.
//
// Notes go out as ephemeral events (a kind relays pass on to whoever is listening and never store), signed with a
// throwaway key made for this session (no account). The topic becomes a hashed "t" tag, and the content is the
// sealed note in base64, so relays see neither the room code nor the note. Relays that ask clients to identify
// themselves (NIP-42) get a signature from the same throwaway key.
#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "net/signal.h"

class WebSocket;

constexpr int kNostrKind = 25463;  // Trivox's notes (ephemeral: 20000-29999)

// BIP-340 Schnorr signatures on secp256k1 (libsecp256k1)
bool schnorrPubkey(const uint8_t secret[32], uint8_t pub[32]);
bool schnorrSign(const uint8_t secret[32], const uint8_t* msg, size_t n, const uint8_t aux[32], uint8_t sig[64]);
bool schnorrVerify(const uint8_t pub[32], const uint8_t* msg, size_t n, const uint8_t sig[64]);

class NostrKey {
 public:
  NostrKey();                                    // a new random key
  explicit NostrKey(const uint8_t secret[32]);  // (tests)
  bool ok() const { return ok_; }
  const std::string& pubkeyHex() const { return pubHex_; }
  // a signed event as JSON; tagsJson is the tags array, e.g. [["t","abc"]]
  std::string event(int kind, const std::string& tagsJson, const std::string& content, int64_t createdAt) const;

 private:
  uint8_t secret_[32] = {};
  std::string pubHex_;
  bool ok_ = false;
};

std::string nostrEscape(const std::string& s);  // a JSON string as NIP-01 serialises it, quotes included
std::string nostrEventId(const std::string& pubkeyHex, int64_t createdAt, int kind, const std::string& tagsJson,
                         const std::string& content);  // hex SHA-256 of the canonical form
std::string nostrTopicTag(const std::string& topic);

class NostrLink : public SignalLink {
 public:
  NostrLink(const std::string& url, std::shared_ptr<const NostrKey> key, Handler onMessage);
  ~NostrLink() override;
  void subscribe(const std::string& topic) override;
  void publish(const std::string& topic, const std::vector<uint8_t>& payload) override;
  bool connected() const override { return connected_.load(); }
  std::string name() const override { return url_; }
  std::string problem() const override;

 private:
  void run();
  void handle(const std::string& msg, WebSocket& ws);
  void setProblem(const std::string& p);
  std::string url_;
  std::shared_ptr<const NostrKey> key_;
  Handler onMessage;
  std::thread thread_;
  std::atomic<bool> stop_{false}, connected_{false};
  mutable std::mutex mu_;
  std::map<std::string, std::string> tags_;  // tag -> topic
  std::deque<std::string> out_;              // events to send
  std::deque<std::pair<double, std::string>> recent_;  // events sent lately (sent again after identifying)
  bool subsDirty_ = false;
  std::string subId_;
  std::string problem_;
  int notices_ = 0;
};
