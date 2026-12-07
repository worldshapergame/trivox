#include "net/tls.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#if !defined(MBEDTLS_THREADING_C)
// every relay and broker has its own thread, and they share the random generator and PSA's key store
#error "Mbed TLS is built without thread safety: src/net/config/trivox_mbedtls_config.h was not read"
#endif
#include <mbedtls/net_sockets.h>  // (error codes only)
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>
#include "core/util.h"
#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#else
#include <dirent.h>
#endif

namespace {
struct Shared {
  bool ready = false;
  mbedtls_x509_crt roots;
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
  int rootCount = 0;
};
Shared g;
std::once_flag gOnce;

int countRoots() {
  int n = 0;
  for (const mbedtls_x509_crt* c = &g.roots; c && c->raw.p; c = c->next) n++;
  return n;
}

// a PEM bundle, or a file holding one certificate (PEM or DER)
bool addFile(const std::string& path) {
  std::vector<uint8_t> d;
  if (!readFile(path, d) || d.empty()) return false;
  int before = countRoots();
  if (d.size() > 10 && memcmp(d.data(), "-----BEGIN", 10) != 0 && d[0] == 0x30) {
    mbedtls_x509_crt_parse_der(&g.roots, d.data(), d.size());
  } else {
    d.push_back(0);  // PEM is parsed as text
    mbedtls_x509_crt_parse(&g.roots, d.data(), d.size());
  }
  return countRoots() > before;
}

#ifndef _WIN32
bool addDir(const std::string& dir) {
  DIR* dp = opendir(dir.c_str());
  if (!dp) return false;
  bool any = false;
  while (dirent* e = readdir(dp)) {
    if (e->d_name[0] == '.') continue;
    any |= addFile(dir + "/" + e->d_name);
  }
  closedir(dp);
  return any;
}
#endif

void loadRoots() {
  const char* env = getenv("SSL_CERT_FILE");
  if (env && *env) {
    addFile(env);
    return;
  }
#if defined(_WIN32)
  if (HCERTSTORE st = CertOpenSystemStoreW(0, L"ROOT")) {
    PCCERT_CONTEXT c = nullptr;
    while ((c = CertEnumCertificatesInStore(st, c)) != nullptr)
      if (c->dwCertEncodingType & X509_ASN_ENCODING) mbedtls_x509_crt_parse_der(&g.roots, c->pbCertEncoded, c->cbCertEncoded);
    CertCloseStore(st, 0);
  }
#elif defined(__ANDROID__)
  // Android 14+ keeps the roots in an updatable module; older versions in the system image
  if (!addDir("/apex/com.android.conscrypt/cacerts")) addDir("/system/etc/security/cacerts");
#else
  const char* bundles[] = {"/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt",
                           "/etc/ssl/ca-bundle.pem", "/etc/pki/ca-trust/extracted/pem/tls-ca-bundle.pem",
                           "/etc/ssl/cert.pem"};
  for (const char* b : bundles)
    if (addFile(b)) return;
  addDir("/etc/ssl/certs");
#endif
}

void setup() {
  mbedtls_x509_crt_init(&g.roots);
  mbedtls_entropy_init(&g.entropy);
  mbedtls_ctr_drbg_init(&g.drbg);
  if (psa_crypto_init() != PSA_SUCCESS) {  // TLS 1.3 works through PSA
    logError("[tls] PSA crypto did not start");
    return;
  }
  const char pers[] = "trivox tls";
  if (mbedtls_ctr_drbg_seed(&g.drbg, mbedtls_entropy_func, &g.entropy, (const unsigned char*)pers, sizeof(pers) - 1) != 0) {
    logError("[tls] no random source");
    return;
  }
  loadRoots();
  g.rootCount = countRoots();
  if (g.rootCount == 0) logError("[tls] no trusted root certificates found");
  g.ready = true;
}

std::string errText(int r) {
  char b[160];
  mbedtls_strerror(r, b, sizeof(b));
  return b;
}

#ifdef _WIN32
// When a root is missing from the local store, Windows fetches it during its own chain check (roots are installed
// on demand): ask Windows about the chain the server sent, for this host name.
bool windowsTrusts(const mbedtls_x509_crt* chain, const std::string& host) {
  if (!chain) return false;
  HCERTSTORE mem = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
  if (!mem) return false;
  PCCERT_CONTEXT leaf = nullptr;
  for (const mbedtls_x509_crt* c = chain; c && c->raw.p; c = c->next)
    CertAddEncodedCertificateToStore(mem, X509_ASN_ENCODING, c->raw.p, (DWORD)c->raw.len, CERT_STORE_ADD_ALWAYS,
                                     c == chain ? &leaf : nullptr);
  bool ok = false;
  if (leaf) {
    CERT_CHAIN_PARA para;
    memset(&para, 0, sizeof(para));
    para.cbSize = sizeof(para);
    LPSTR usage[] = {(LPSTR)szOID_PKIX_KP_SERVER_AUTH};
    para.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
    para.RequestedUsage.Usage.cUsageIdentifier = 1;
    para.RequestedUsage.Usage.rgpszUsageIdentifier = usage;
    PCCERT_CHAIN_CONTEXT cc = nullptr;
    if (CertGetCertificateChain(nullptr, leaf, nullptr, mem, &para, 0, nullptr, &cc) && cc) {
      std::wstring wh(host.begin(), host.end());
      SSL_EXTRA_CERT_CHAIN_POLICY_PARA sp;
      memset(&sp, 0, sizeof(sp));
      sp.cbSize = sizeof(sp);
      sp.dwAuthType = AUTHTYPE_SERVER;
      sp.pwszServerName = &wh[0];
      CERT_CHAIN_POLICY_PARA pp;
      memset(&pp, 0, sizeof(pp));
      pp.cbSize = sizeof(pp);
      pp.pvExtraPolicyPara = &sp;
      CERT_CHAIN_POLICY_STATUS ps;
      memset(&ps, 0, sizeof(ps));
      ps.cbSize = sizeof(ps);
      ok = CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, cc, &pp, &ps) && ps.dwError == 0;
      CertFreeCertificateChain(cc);
    }
    CertFreeCertificateContext(leaf);
  }
  CertCloseStore(mem, 0);
  return ok;
}
#endif
}  // namespace

int tlsTrustedRoots() {
  std::call_once(gOnce, setup);
  return g.rootCount;
}

struct TlsConn::Impl {
  TcpConn tcp;
  mbedtls_ssl_context ssl;
  mbedtls_ssl_config conf;
  bool live = false;   // ssl/conf set up
  bool open = false;   // handshake done
  int waitMs = 0;      // how long a read may wait (see recv below)

  Impl() {
    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&conf);
  }
  ~Impl() {
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
  }
  static int send(void* ctx, const unsigned char* buf, size_t len) {
    Impl* p = (Impl*)ctx;
    return p->tcp.sendAll(buf, len) ? (int)len : MBEDTLS_ERR_NET_SEND_FAILED;
  }
  // nothing within the wait: "try again later", so a read can wait a little at a time without losing its place
  static int recv(void* ctx, unsigned char* buf, size_t len) {
    Impl* p = (Impl*)ctx;
    int k = p->tcp.recvSome(buf, len, p->waitMs);
    if (k > 0) return k;
    if (k == 0) return MBEDTLS_ERR_SSL_WANT_READ;
    return 0;  // closed
  }
};

TlsConn::TlsConn() = default;
TlsConn::~TlsConn() { close(); }

bool TlsConn::open() const { return p_ && p_->open; }

bool TlsConn::connect(const std::string& host, int port, int timeoutMs) {
  close();
  err_.clear();
  if (tlsTrustedRoots() == 0 || !g.ready) {
    err_ = "no trusted root certificates";
    return false;
  }
  auto t0 = std::chrono::steady_clock::now();
  p_ = std::make_unique<Impl>();
  Impl& p = *p_;
  p.tcp.setCancel(cancel_);
  if (!p.tcp.connect(host, port, timeoutMs)) {
    err_ = cancelled() ? "stopped" : "can't connect";
    p_.reset();
    return false;
  }
  int r = mbedtls_ssl_config_defaults(&p.conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
  if (r == 0) {
#ifdef _WIN32
    // checked below: by Mbed TLS against the local roots, then by Windows if those lack the root
    mbedtls_ssl_conf_authmode(&p.conf, MBEDTLS_SSL_VERIFY_OPTIONAL);
#else
    mbedtls_ssl_conf_authmode(&p.conf, MBEDTLS_SSL_VERIFY_REQUIRED);
#endif
    mbedtls_ssl_conf_ca_chain(&p.conf, &g.roots, nullptr);
    mbedtls_ssl_conf_rng(&p.conf, mbedtls_ctr_drbg_random, &g.drbg);
    mbedtls_ssl_conf_min_tls_version(&p.conf, MBEDTLS_SSL_VERSION_TLS1_2);
    r = mbedtls_ssl_setup(&p.ssl, &p.conf);
  }
  if (r == 0) r = mbedtls_ssl_set_hostname(&p.ssl, host.c_str());  // the name sent to the server and checked
  if (r != 0) {
    err_ = errText(r);
    p_.reset();
    return false;
  }
  p.live = true;
  mbedtls_ssl_set_bio(&p.ssl, &p, Impl::send, Impl::recv, nullptr);
  p.waitMs = 100;
  while ((r = mbedtls_ssl_handshake(&p.ssl)) != 0) {
    if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) {
      uint32_t v = mbedtls_ssl_get_verify_result(&p.ssl);
      if (v != 0 && v != (uint32_t)-1) {
        char b[256];
        mbedtls_x509_crt_verify_info(b, sizeof(b), "", v);
        err_ = std::string("certificate not trusted: ") + strTrim(b);
      } else {
        // which step it stopped at, for reports of errors that shouldn't happen
        err_ = errText(r) + strFormat(" (-0x%04x at handshake step %d)", (unsigned)-r, p.ssl.MBEDTLS_PRIVATE(state));
      }
      p_.reset();
      return false;
    }
    if (cancelled()) {
      err_ = "stopped";
      p_.reset();
      return false;
    }
    if (std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(timeoutMs)) {
      err_ = "the secure connection timed out";
      p_.reset();
      return false;
    }
  }
#ifdef _WIN32
  uint32_t v = mbedtls_ssl_get_verify_result(&p.ssl);
  if (v != 0 && !windowsTrusts(mbedtls_ssl_get_peer_cert(&p.ssl), host)) {
    char b[256];
    mbedtls_x509_crt_verify_info(b, sizeof(b), "", v);
    err_ = std::string("certificate not trusted: ") + strTrim(b);
    p_.reset();
    return false;
  }
#endif
  p.open = true;
  return true;
}

bool TlsConn::sendAll(const uint8_t* d, size_t n) {
  if (!open()) return false;
  while (n > 0) {
    int r = mbedtls_ssl_write(&p_->ssl, d, n);
    if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
    if (r <= 0) {
      p_->open = false;
      return false;
    }
    d += r;
    n -= (size_t)r;
  }
  return true;
}

int TlsConn::recvSome(uint8_t* buf, size_t n, int timeoutMs) {
  if (!open()) return -1;
  p_->waitMs = timeoutMs;
  int r = mbedtls_ssl_read(&p_->ssl, buf, n);
  if (r > 0) return r;
  if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE ||
      r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
    return 0;
  p_->open = false;  // closed by the server, or broken
  return -1;
}

void TlsConn::close() {
  if (p_ && p_->open) {
    p_->waitMs = 0;
    mbedtls_ssl_close_notify(&p_->ssl);
  }
  p_.reset();
}
