#ifndef OTAFIX_DFU_SIGNATURE_H
#define OTAFIX_DFU_SIGNATURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(SIGNED_FW) && !defined(DFU_VERIFY_SIGNATURES)
#define DFU_VERIFY_SIGNATURES 1
#endif

#if defined(DFU_VERIFY_SIGNATURES) && !defined(DFU_ACCEPT_SIGNED_FORMAT)
#define DFU_ACCEPT_SIGNED_FORMAT 1
#endif

// Verify ECDSA P-256 over the SHA-256 digest of the message. Each signature
// component is big-endian, as is each coordinate of the configured public key.
bool dfu_signature_verify(const uint8_t *data, size_t size, const uint8_t signature[64]);

#endif
