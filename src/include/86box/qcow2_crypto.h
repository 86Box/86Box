/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Encryption of QCOW2 disk images: LUKS1 key slots and the
 *          legacy AES method, with the primitives they need.
 *
 * Authors: 86Box contributors
 *
 *          Copyright 2026 86Box contributors.
 */
#ifndef EMU_QCOW2_CRYPTO_H
#define EMU_QCOW2_CRYPTO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define QCOW2_CRYPTO_SECTOR 512u

enum {
    QCOW2_HASH_SHA1 = 0,
    QCOW2_HASH_SHA256,
    QCOW2_HASH_SHA512
};

/* Results; they match the QCOW2_ERR_* values of qcow2.h. */
#define QCOW2_CRYPTO_OK              0
#define QCOW2_CRYPTO_ERR_PARAM       -1
#define QCOW2_CRYPTO_ERR_UNSUPPORTED -5
#define QCOW2_CRYPTO_ERR_CORRUPT     -6
#define QCOW2_CRYPTO_ERR_NO_MEMORY   -7
#define QCOW2_CRYPTO_ERR_PASSPHRASE  -13

typedef struct qcow2_crypto_t qcow2_crypto_t;

/* Unlocks a LUKS1 header and its key material, as stored in the area that
   the full disk encryption header extension points to. Fails with
   QCOW2_CRYPTO_ERR_PASSPHRASE when no key slot accepts the passphrase. */
extern int qcow2_crypto_open_luks(const uint8_t *area, size_t area_length, const char *passphrase,
                                  size_t passphrase_length, qcow2_crypto_t **crypto);

/* The legacy method (crypt_method 1): AES-128-CBC keyed with the first 16
   bytes of the passphrase, plain64 IVs. */
extern int  qcow2_crypto_open_aes(const char *passphrase, size_t passphrase_length, qcow2_crypto_t **crypto);
extern void qcow2_crypto_free(qcow2_crypto_t *crypto);

/* Whole 512-byte sectors; sector is the IV input of the first one. */
extern void qcow2_crypto_encrypt(const qcow2_crypto_t *crypto, uint64_t sector, uint8_t *buffer, size_t sectors);
extern void qcow2_crypto_decrypt(const qcow2_crypto_t *crypto, uint64_t sector, uint8_t *buffer, size_t sectors);

/* A description such as "aes-256-xts-plain64". */
extern const char *qcow2_crypto_describe(const qcow2_crypto_t *crypto);

/* Primitives, exposed for the tests. */
extern size_t qcow2_hash_length(int hash);
extern int    qcow2_hash_from_name(const char *name);
extern void   qcow2_hash(int hash, const void *data, size_t length, uint8_t *digest);
extern void   qcow2_pbkdf2(int hash, const void *password, size_t password_length, const uint8_t *salt,
                           size_t salt_length, uint32_t iterations, uint8_t *key, size_t key_length);
/* Encrypts or decrypts one 16-byte block with a 16, 24 or 32-byte key. */
extern void qcow2_aes_block(const uint8_t *key, size_t key_length, int decrypt, const uint8_t *in, uint8_t *out);

#ifdef __cplusplus
}
#endif

#endif /*EMU_QCOW2_CRYPTO_H*/
