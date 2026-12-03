#include "tls_error.h"

bool tls_error_is_certificate(int mbedtls_code, int verify_flags)
{
    return verify_flags != 0 || mbedtls_code == TLS_ERR_X509_CERT_VERIFY_FAILED ||
           mbedtls_code == TLS_ERR_X509_FATAL_ERROR;
}
