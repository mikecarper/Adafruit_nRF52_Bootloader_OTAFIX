/**
 * Copyright (c) 2017 - 2017, Nordic Semiconductor ASA
 *
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without modification,
 * are permitted provided that the following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this
 *    list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form, except as embedded into a Nordic
 *    Semiconductor ASA integrated circuit in a product or a software update for
 *    such product, must reproduce the above copyright notice, this list of
 *    conditions and the following disclaimer in the documentation and/or other
 *    materials provided with the distribution.
 *
 * 3. Neither the name of Nordic Semiconductor ASA nor the names of its
 *    contributors may be used to endorse or promote products derived from this
 *    software without specific prior written permission.
 *
 * 4. This software, with or without modification, must only be used with a
 *    Nordic Semiconductor ASA integrated circuit.
 *
 * 5. Any software provided in binary form under this license must not be reverse
 *    engineered, decompiled, modified and/or disassembled.
 *
 * THIS SOFTWARE IS PROVIDED BY NORDIC SEMICONDUCTOR ASA "AS IS" AND ANY EXPRESS
 * OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY, NONINFRINGEMENT, AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL NORDIC SEMICONDUCTOR ASA OR CONTRIBUTORS BE
 * LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE
 * GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT
 * OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 */
/**@file
 *
 * @defgroup nrf_dfu_init_template Template file with an DFU init packet handling example.
 * @{
 *
 * @ingroup nrf_dfu
 *
 * @brief This file contains a template on how to implement DFU init packet handling.
 *
 * @details The template shows how device type and revision can be used for a safety check of the
 *          received image. It shows how validation can be performed in two stages:
 *          - Stage 1: Pre-check of firmware image before transfer to ensure the firmware matches:
 *                     - Device Type.
 *                     - Device Revision.
 *                     Installed SoftDevice.
 *                     This template can be extended with additional checks according to needs.
 *                     For example, such a check could be the origin of the image (trusted source)
 *                     based on a signature scheme.
 *          - Stage 2: Post-check of the image after image transfer but before installing firmware.
 *                     For example, such a check could be an integrity check in form of hashing or
 *                     verification of a signature.
 *                     In this template, a simple CRC check is carried out.
 *                     The CRC check can be replaced with other mechanisms, like signing.
 *
 * @note Legacy DFU 0.5 uses a CRC16. Legacy DFU 0.8 signs the metadata and
 *       image SHA-256 with ECDSA P-256. The build's signing policy controls
 *       which packet formats are accepted.
 */

#include "dfu_init.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <dfu_types.h>
#include "nrf_error.h"

#include "crc16.h"
#include "dfu_signature.h"
#ifdef DFU_ACCEPT_SIGNED_FORMAT
#include "sha256.h"
#endif
#ifdef DFU_VERIFY_SIGNATURES
#include <tinycrypt/ecc.h>
#include <tinycrypt/ecc_dsa.h>
#endif

/* ADAFRUIT
 * - All firmware init data must have Device Type ADAFRUIT_DEVICE_TYPE (nrf52832 and nrf52840)
 * - SD + Bootloader upgrade must have correct Device Revision to make sure bootloader is not flashed
 * on the wrong device (e.g flah nRF52832's bootloader on nRF52840 board and vice versa)
 *   - nrf52832 dev-rev is 0xADAF
 *   - nrf52840 dev-rev is  52840
 */
#define ADAFRUIT_DEVICE_TYPE         0x0052

#if defined(NRF52840_XXAA)
  #define ADAFRUIT_DEV_REV           52840
#elif defined(NRF52833_XXAA)
  #define ADAFRUIT_DEV_REV           52833
#elif defined NRF52832_XXAA
  #define ADAFRUIT_DEV_REV           0xADAF
#else
  #error Unknown MCU
#endif

#ifdef DFU_ACCEPT_SIGNED_FORMAT

// The following is the layout of the extended init packet if using image length and sha256 to validate image
// and NIST P-256 + SHA256 to sign the init_package including the extended part
#define DFU_INIT_PACKET_POS_EXT_IDENTIFIER                  0       //< Position of the identifier for the ext package
#define DFU_INIT_PACKET_POS_EXT_IMAGE_LENGTH                4       //< Position of the image length
#define DFU_INIT_PACKET_POS_EXT_IMAGE_HASH256               8       //< Position of the 256
#define DFU_INIT_PACKET_POS_EXT_INIT_SIGNATURE_R            40      //< Position of the Signature R
#define DFU_INIT_PACKET_EXT_LENGTH_SIGNED                   40      //< Length of the extended init packet that is part of the signed data

#define DFU_SHA256_DIGEST_LENGTH                32                  //< Length of SHA-256 digest

#define DFU_INIT_PACKET_USES_ECDS  (2)

static void dfu_sha256(const uint8_t *prefix, uint32_t prefix_len, const uint8_t *data, size_t size,
                       uint8_t digest[DFU_SHA256_DIGEST_LENGTH])
{
  sha256_ctx_t state;
  sha256_init(&state);
  if (prefix_len) sha256_update(&state, prefix, prefix_len);
  sha256_update(&state, data, size);
  sha256_final(&state, digest);
}

#endif

#if defined(DFU_KEY_TEMPLATE) && (!defined(SIGNED_FW) || !defined(DFU_VERIFY_SIGNATURES) || defined(FORCE_UF2))
#error A browser DFU key template must enforce signatures on every Nordic DFU path
#endif

#ifdef DFU_VERIFY_SIGNATURES
#ifdef DFU_KEY_TEMPLATE
// This record is filled by the browser from a verified board-specific
// template. An unpersonalized image has an invalid P-256 public key.
static const uint8_t pk[] = {
  'D', 'F', 'U', 'P', 'K', '2', '5', '6',
  // The remaining 64 bytes (X || Y) are initially zero.
  [71] = 0
};
#else
#if !defined(SIGNED_FW_QX) || !defined(SIGNED_FW_QY)
# error Missing definitions for SIGNED_FW_QX and/or SIGNED_FW_QY required for signed firmware verification
#endif

static const uint8_t pk[] = {SIGNED_FW_QX, SIGNED_FW_QY};
_Static_assert(sizeof((uint8_t[]){SIGNED_FW_QX}) == 32, "Public key X coordinate must be 32 bytes");
_Static_assert(sizeof((uint8_t[]){SIGNED_FW_QY}) == 32, "Public key Y coordinate must be 32 bytes");
#endif

bool dfu_signature_verify(const uint8_t *data, size_t size, const uint8_t signature[64])
{
  uint8_t digest[DFU_SHA256_DIGEST_LENGTH];
  dfu_sha256(NULL, 0, data, size, digest);
  const struct uECC_Curve_t *curve = uECC_secp256r1();
  const uint8_t *key = pk;
#ifdef DFU_KEY_TEMPLATE
  // Prevent LTO from folding the zero template key or dropping the prefix.
  __asm__ ("" : "+r"(key));
  key += 8;
#endif
  return uECC_valid_public_key(key, curve) == 0 &&
         uECC_verify(key, digest, sizeof(digest), signature, curve) == 1;
}

#endif

#define DFU_INIT_PACKET_EXT_LENGTH_MIN          2                   //< Minimum length of the extended init packet. Init packet and CRC16
#define DFU_INIT_PACKET_EXT_LENGTH_MAX          104                 //< Identifier (4 bytes) + Image length (4 bytes) + SHA-256 digest (32 bytes) + NIST P-256 using SHA-256 (64 bytes)
#define DFU_INIT_PACKET_PADDING_MAX             3                   //< Legacy transports word-align the final init fragment

// Commit only the data needed for the final image check after INIT succeeds.
static uint8_t m_validated_extension_length;
static union {
  uint16_t crc;
#ifdef DFU_ACCEPT_SIGNED_FORMAT
  struct {
    uint32_t size;
    uint8_t digest[DFU_SHA256_DIGEST_LENGTH];
  } signed_image;
#endif
} m_expected;

uint32_t dfu_init_prevalidate(uint8_t * p_init_data,
                              uint32_t  init_data_len,
                              uint8_t   image_type,
                              uint32_t  image_size)
{
	uint32_t i = 0;
	m_validated_extension_length = 0;
#ifndef DFU_ACCEPT_SIGNED_FORMAT
	(void)image_size;
#endif

	// Length check to ensure valid data are parsed.
	if (p_init_data == NULL)
	{
		return NRF_ERROR_NULL;
	}

	if (init_data_len < sizeof(dfu_init_packet_t))
	{
		return NRF_ERROR_INVALID_LENGTH;
	}

	uint32_t const softdevice_offset = offsetof(dfu_init_packet_t, softdevice);
	uint16_t const softdevice_count =
		uint16_decode(p_init_data + offsetof(dfu_init_packet_t, softdevice_len));
	uint32_t const softdevice_length =
		(uint32_t)softdevice_count * sizeof(uint16_t);
	if (softdevice_count == 0 ||
		softdevice_length > init_data_len - softdevice_offset)
	{
		return NRF_ERROR_INVALID_LENGTH;
	}

	uint32_t const extended_packet_offset = softdevice_offset + softdevice_length;
	uint32_t const extended_packet_length = init_data_len - extended_packet_offset;
#if defined(SIGNED_FW)
	uint32_t const required_extended_length = DFU_INIT_PACKET_EXT_LENGTH_MAX;
#elif defined(DFU_ACCEPT_SIGNED_FORMAT)
	// DFU 0.5 ends in CRC16. DFU 0.8 has a 104-byte signed extension.
	// Each transport can append up to three bytes of word padding.
	uint32_t const required_extended_length = extended_packet_length <=
		DFU_INIT_PACKET_EXT_LENGTH_MIN + DFU_INIT_PACKET_PADDING_MAX ?
		DFU_INIT_PACKET_EXT_LENGTH_MIN : DFU_INIT_PACKET_EXT_LENGTH_MAX;
#else
	uint32_t const required_extended_length = DFU_INIT_PACKET_EXT_LENGTH_MIN;
#endif
	if (extended_packet_length < required_extended_length ||
		extended_packet_length > required_extended_length + DFU_INIT_PACKET_PADDING_MAX)
	{
		return NRF_ERROR_INVALID_LENGTH;
	}

	/** [DFU init application version] */
	// To support application versioning, this check should be updated.
	// This template allows for any application to be installed. However,
	// customers can place a revision number at the bottom of the application
	// to be verified by the bootloader. This can be done at a location
	// relative to the application, for example the application start
	// address + 0x0100.
	/** [DFU init application version] */

	// First check to verify the image to be transfered matches the device type.
	// If no Device type is present in DFU_DEVICE_INFO then any image will be accepted.
//    if ((DFU_DEVICE_INFO->device_type != DFU_DEVICE_TYPE_EMPTY) &&
//        (p_init_packet->device_type != DFU_DEVICE_INFO->device_type))
//    {
//        return NRF_ERROR_INVALID_DATA;
//    }

	// Second check to verify the image to be transfered matches the device revision.
	// If no Device revision is present in DFU_DEVICE_INFO then any image will be accepted.
	// if ((DFU_DEVICE_INFO->device_rev != DFU_DEVICE_REVISION_EMPTY) &&
	//    (p_init_packet->device_rev != DFU_DEVICE_INFO->device_rev))

	if (uint16_decode(p_init_data + offsetof(dfu_init_packet_t, device_type)) != ADAFRUIT_DEVICE_TYPE)
	{
		return NRF_ERROR_FORBIDDEN;
	}

	// Adafruit unlock code must match to upgrade SoftDevice and/or Bootloader
	if ( image_type & (DFU_UPDATE_SD | DFU_UPDATE_BL) )
	{
	  if (uint16_decode(p_init_data + offsetof(dfu_init_packet_t, device_rev)) != ADAFRUIT_DEV_REV)
	  {
		return NRF_ERROR_FORBIDDEN;
	  }
	}

	// Third check: Check the array of supported SoftDevices by this application.
	//              If the installed SoftDevice does not match any SoftDevice in the list then an
	//              error is returned.
	while (i < softdevice_count)
	{
		uint16_t const required_softdevice =
			uint16_decode(p_init_data + softdevice_offset + (i * sizeof(uint16_t)));
#if defined(S113)
		// Wildcard Legacy ZIPs may contain an S140 app linked at 0x26000.
		if (required_softdevice == MOTA_SOFTDEVICE_FWID &&
			required_softdevice == SD_FWID_GET(MBR_SIZE))
#elif defined(MOTA_GP37_FIELD)
		// Only a fully verified S140 may satisfy an explicit FWID.
		if (required_softdevice == DFU_SOFTDEVICE_ANY ||
			(ota_resident_has_s140() && required_softdevice == MOTA_SOFTDEVICE_FWID))
#elif defined(MOTA_PREAPP_PAGES)
		// The old FWID address has no meaning on a split-layout board.
		if (required_softdevice == DFU_SOFTDEVICE_ANY)
#else
		if (required_softdevice == DFU_SOFTDEVICE_ANY ||
			required_softdevice == SD_FWID_GET(MBR_SIZE))
#endif
		{
			// Found a match. Break the loop.
			break;
		}
		++i;
	}

	// No matching SoftDevice found - Return NRF_ERROR_INVALID_DATA.
	if (i >= softdevice_count)
		return NRF_ERROR_INVALID_DATA;

	uint8_t const *extension = p_init_data + extended_packet_offset;
#ifdef DFU_ACCEPT_SIGNED_FORMAT
	if (required_extended_length == DFU_INIT_PACKET_EXT_LENGTH_MAX)
	{
		if (uint32_decode(extension + DFU_INIT_PACKET_POS_EXT_IDENTIFIER) != DFU_INIT_PACKET_USES_ECDS ||
		    uint32_decode(extension + DFU_INIT_PACKET_POS_EXT_IMAGE_LENGTH) != image_size)
		{
			return NRF_ERROR_INVALID_DATA;
		}
#ifdef DFU_VERIFY_SIGNATURES
		// A configured key authenticates the header, size and expected image hash.
		if (!dfu_signature_verify(p_init_data, extended_packet_offset + DFU_INIT_PACKET_EXT_LENGTH_SIGNED,
		                          extension + DFU_INIT_PACKET_POS_EXT_INIT_SIGNATURE_R))
		{
			return NRF_ERROR_INVALID_DATA;
		}
#endif
		m_expected.signed_image.size = image_size;
		memcpy(m_expected.signed_image.digest, extension + DFU_INIT_PACKET_POS_EXT_IMAGE_HASH256,
		       sizeof(m_expected.signed_image.digest));
	}
#endif
#ifndef SIGNED_FW
	if (required_extended_length == DFU_INIT_PACKET_EXT_LENGTH_MIN)
	{
		m_expected.crc = uint16_decode(extension);
	}
#endif
	m_validated_extension_length = (uint8_t)required_extended_length;
	return NRF_SUCCESS;
}


uint32_t dfu_init_postvalidate(uint8_t * p_image, uint32_t image_len, uint16_t * p_crc_out)
{
  return dfu_init_postvalidate_parts(NULL, 0, p_image, image_len, p_crc_out);
}

uint32_t dfu_init_postvalidate_parts(const uint8_t *prefix, uint32_t prefix_len,
                                    const uint8_t *p_image, uint32_t image_len, uint16_t *p_crc_out)
{
  uint16_t image_crc;

  if (p_crc_out == NULL)
  {
    return NRF_ERROR_NULL;
  }

  if (!m_validated_extension_length)
  {
    return NRF_ERROR_INVALID_STATE;
  }

  // The bootloader stores a CRC even when the package authenticates the image with SHA-256.
  if (prefix_len) image_crc = crc16_compute(prefix, prefix_len, NULL);
  image_crc = crc16_compute(p_image, image_len, prefix_len ? &image_crc : NULL);
#ifdef DFU_ACCEPT_SIGNED_FORMAT
  if (m_validated_extension_length == DFU_INIT_PACKET_EXT_LENGTH_MAX)
  {
    if (image_len + prefix_len != m_expected.signed_image.size)
    {
      return NRF_ERROR_INVALID_DATA;
    }
    uint8_t image_digest[DFU_SHA256_DIGEST_LENGTH];
    dfu_sha256(prefix, prefix_len, p_image, image_len, image_digest);
    if (memcmp(image_digest, m_expected.signed_image.digest, sizeof(image_digest)) != 0)
    {
      return NRF_ERROR_INVALID_DATA;
    }
  }
#endif
#ifndef SIGNED_FW
  if (m_validated_extension_length == DFU_INIT_PACKET_EXT_LENGTH_MIN && image_crc != m_expected.crc)
  {
    return NRF_ERROR_INVALID_DATA;
  }
#endif
  *p_crc_out = image_crc;
  return NRF_SUCCESS;
}
