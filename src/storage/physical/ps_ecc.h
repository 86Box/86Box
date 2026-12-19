/* SPDX-License-Identifier: GPL-2.0-or-later
 * WD 32-bit MFM data-field ECC. Controller byte stream order.
 * Caller owns header CRC, address mark detection, command policy and retries.
 */
#ifndef PS_ECC_H
#define PS_ECC_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { PS_ECC_BYTES=4, PS_ECC_SHD_BITS=5, PS_ECC_MAX_BITS=11 };

/* data is the 128/256/512/1024-byte payload alone. check may immediately
 * follow data. A normal write generates four bytes. WRITE LONG stores the
 * four host bytes verbatim instead. READ LONG returns the raw bytes before
 * correction. LONG command transfer width is a host adapter property. */
int ps_ecc_generate(const uint8_t *data,unsigned bytes,uint8_t check[4]);

/* Generated XOR read check, e.g. for comparing successive retry syndromes.
 * Both functions above and below return 1 for valid arguments, 0 otherwise. */
int ps_ecc_syndrome(const uint8_t *data,unsigned bytes,const uint8_t check[4],
                    uint32_t *syndrome);

/* span=0 checks only. Otherwise correct at most one burst bounded by span.
 * Return -1 on invalid argument or uncorrectable syndrome, 0 when clean,
 * positive burst length in bits on success. Only a positive result mutates
 * the caller's payload/check buffers. Never use corrected bytes to silently
 * repair recorded media. As with hardware, multiple bursts can miscorrect. */
int ps_ecc_correct(uint8_t *data,unsigned bytes,uint8_t check[4],unsigned span);

#ifdef __cplusplus
}
#endif
#endif
