// Tests for tls_error.c: telling a rejected certificate from other TLS failures
#include <gtest/gtest.h>

extern "C" {
#include "tls_error.h"
}

// MBEDTLS_X509_BADCERT_NOT_TRUSTED
static const int kNotTrusted = 0x08;
// MBEDTLS_ERR_SSL_CONN_EOF, a server that hangs up
static const int kConnEof = 0x7280;

TEST(TlsError, APinnedCertificateThatNoLongerMatchesIsTheCertificate)
{
    EXPECT_TRUE(tls_error_is_certificate(TLS_ERR_X509_CERT_VERIFY_FAILED, kNotTrusted));
    EXPECT_TRUE(tls_error_is_certificate(TLS_ERR_X509_CERT_VERIFY_FAILED, 0));
}

// The CA bundle's verify callback rejects the chain; mbedtls reports that as
// FATAL_ERROR with no flags (#179's HTTPS tests: a self-signed server whose
// certificate changed was reported as "Connection failed")
TEST(TlsError, TheCaBundleRejectingTheServerIsTheCertificate)
{
    EXPECT_TRUE(tls_error_is_certificate(TLS_ERR_X509_FATAL_ERROR, 0));
}

TEST(TlsError, VerifyFlagsAloneAreTheCertificate)
{
    EXPECT_TRUE(tls_error_is_certificate(0, kNotTrusted));
}

TEST(TlsError, OtherFailuresAreNot)
{
    EXPECT_FALSE(tls_error_is_certificate(0, 0));  // refused, or no TLS error recorded
    EXPECT_FALSE(tls_error_is_certificate(kConnEof, 0));
}
