#pragma once
#include <sdkconfig.h>

#ifdef ROAMER_SOURCE_BUILT_NETWORK
// These settings must be present in the CMake-generated SDK configuration,
// shared by the application and the source-built networking components.
static_assert(CONFIG_LWIP_TCP_WND_DEFAULT>=17232,"TCP receive window tuning missing");
static_assert(CONFIG_LWIP_TCP_RECVMBOX_SIZE>=14,"TCP mailbox tuning missing");
static_assert(CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN>=16384,"Keep full-sized server TLS records");
static_assert(CONFIG_MBEDTLS_SSL_OUT_CONTENT_LEN==4096,"TLS sending buffer memory budget changed");
static_assert(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE,"TLS certificate verification bundle required");
static_assert(CONFIG_ESP32S3_DEFAULT_CPU_FREQ_MHZ==240,"Keep the audio decoder at 240 MHz");
#endif
