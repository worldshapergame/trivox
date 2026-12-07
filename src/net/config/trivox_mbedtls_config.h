// Trivox's additions to Mbed TLS's stock configuration (read after include/mbedtls/mbedtls_config.h). Its name must
// differ from "mbedtls_config.h": Mbed TLS includes it by name from its own include/mbedtls/, where that name finds
// the stock file first and these lines would be silently left out.
#pragma once
// every relay and broker connection runs on its own thread: the shared parts (the random generator, PSA's key
// store used by TLS 1.3) must be guarded
#define MBEDTLS_THREADING_C
#define MBEDTLS_THREADING_PTHREAD
// connections use Trivox's own sockets (net/tcp.h)
#undef MBEDTLS_NET_C
