#pragma once

#include <stdbool.h>

// mbedtls error codes as esp-tls records them (negated, so positive), spelled
// out so this builds without mbedtls (host tests); utils.c checks them against
// mbedtls's own
#define TLS_ERR_X509_CERT_VERIFY_FAILED 0x2700
#define TLS_ERR_X509_FATAL_ERROR 0x3000

// Whether a failed TLS handshake failed on the server's certificate, from what
// esp-tls recorded for it (esp_tls_get_and_clear_last_error). With a pinned
// certificate mbedtls reports CERT_VERIFY_FAILED and the verify flags; with
// the CA bundle, whose verify callback rejects the chain, it reports
// FATAL_ERROR instead (mbedtls turns every callback error into that) and no
// flags.
bool tls_error_is_certificate(int mbedtls_code, int verify_flags);
