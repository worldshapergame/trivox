#pragma once
// What this device's network allows, learnt from public STUN servers (RFC 5389 binding requests, several servers at
// once from one socket): whether UDP reaches the internet, the address the world sees, how the router (or the phone
// carrier) maps it, and whether IPv6 works. The first server that answers is the one ICE then uses (net/transport).
//
// How the address is mapped decides who can connect to whom:
//  - open: the device has a public address of its own;
//  - moderate: the router keeps one outside address for each inside port, whoever it talks to (most home routers),
//    so the other side can always reach it once both have sent something;
//  - strict: a new outside address for every server or player (many carriers, some offices). Two strict networks
//    can't reach each other directly; a strict one and a moderate one usually can.
#include <cstdint>
#include <string>
#include <vector>

struct NatReport {
  enum Mapping { Unknown, Open, Moderate, Strict };
  bool udp = false;           // a STUN server answered over IPv4
  bool ipv6 = false;          // one answered over IPv6
  Mapping mapping = Unknown;
  std::string publicAddress;  // ip:port as the first server saw it
  std::string stunServer;     // host:port of the first server that answered
  int answered = 0, asked = 0;
};
const char* natName(NatReport::Mapping m);  // "open", "moderate", "strict", "unknown"

struct StunServer {
  std::string host;
  int port;
};
// TRIVOX_STUN=host:port[,host:port...] replaces the public ones; TRIVOX_STUN=none uses none
std::vector<StunServer> stunServers();

NatReport probeNat(int timeoutMs);  // blocks for up to timeoutMs

// one probe for the whole game, in the background; started again if the last is older than five minutes
void natProbeStart();
bool natProbeReady(NatReport* out);  // false until the first probe has ended
std::string stunServerForIce();      // the server that answered first ("" if none did, or the probe has not ended)

// STUN messages (exposed for tests)
std::string ipv6Text(const uint8_t addr[16]);  // "2001:db8::1" (RFC 5952)

std::vector<uint8_t> stunRequest(const uint8_t txid[12]);
// the mapped address from a binding success response for txid ("" if it isn't one)
std::string stunMappedAddress(const uint8_t* d, size_t n, const uint8_t txid[12]);
