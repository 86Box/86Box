/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Encryption of QCOW2 disk images.
 *
 *          LUKS1 (cryptsetup's on-disk format 1.2.3) as QEMU embeds it in
 *          QCOW2 images, and QEMU's legacy AES method. Only the AES cipher
 *          is implemented, in XTS, CBC and ECB modes with plain, plain64
 *          and ESSIV initialization vectors; key slots may use SHA-1,
 *          SHA-256 or SHA-512. These are QEMU's and cryptsetup's defaults
 *          and common choices; images that use other ciphers are refused.
 *
 *          The primitives are written for clarity and compatibility, not
 *          resistance to side channels: they protect data at rest in an
 *          image file, on a host the user controls.
 *
 * Authors: 86Box contributors
 *
 *          Copyright 2026 86Box contributors.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <86box/qcow2_crypto.h>
#if defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
#    include <cpuid.h>
#    include <immintrin.h>
#    define QCOW2_SHA_NI 1
#endif

#define LUKS_MAGIC_LEN      6
#define LUKS_HEADER_LEN     592u
#define LUKS_SLOTS          8
#define LUKS_SLOT_ACTIVE    0x00ac71f3u
#define LUKS_DIGEST_LEN     20u
#define LUKS_SALT_LEN       32u
#define LUKS_MAX_KEY        64u
#define LUKS_MAX_STRIPES    65536u
#define LUKS_MAX_ITERATIONS 0x7fffffffu

enum {
    MODE_ECB = 0,
    MODE_CBC,
    MODE_XTS
};

enum {
    IV_NONE = 0,
    IV_PLAIN,
    IV_PLAIN64,
    IV_ESSIV
};

typedef struct aes_key_t {
    uint32_t enc[60];
    uint32_t dec[60];
    int      rounds;
} aes_key_t;

struct qcow2_crypto_t {
    int       mode;
    int       ivgen;
    aes_key_t key;   /* Data key; for XTS the first half. */
    aes_key_t tweak; /* XTS: second half. ESSIV: key from the hash of the data key. */
    char      description[64];
};

/* Wipes key material in a way the compiler does not drop. */
static void
wipe(void *p, size_t length)
{
    volatile uint8_t *v = (volatile uint8_t *) p;

    while (length--)
        *v++ = 0;
}

static uint32_t
load_be32(const uint8_t *p)
{
    return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | p[3];
}

static void
store_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t) (v >> 24);
    p[1] = (uint8_t) (v >> 16);
    p[2] = (uint8_t) (v >> 8);
    p[3] = (uint8_t) v;
}

static uint64_t
load_be64(const uint8_t *p)
{
    return ((uint64_t) load_be32(p) << 32) | load_be32(p + 4);
}

static void
store_be64(uint8_t *p, uint64_t v)
{
    store_be32(p, (uint32_t) (v >> 32));
    store_be32(p + 4, (uint32_t) v);
}

/* AES (FIPS-197). */

static uint8_t  sbox[256];
static uint8_t  inv_sbox[256];
static uint32_t te[4][256];
static uint32_t td[4][256];
static int      aes_ready;

static uint8_t
gf_mul(uint8_t a, uint8_t b)
{
    uint8_t r = 0;

    while (b) {
        if (b & 1)
            r ^= a;
        a = (uint8_t) ((a << 1) ^ ((a & 0x80) ? 0x1b : 0));
        b >>= 1;
    }
    return r;
}

static uint32_t
ror32(uint32_t v, unsigned n)
{
    return (v >> n) | (v << (32 - n));
}

static void
aes_init_tables(void)
{
    uint8_t p = 1;
    uint8_t q = 1;

    if (aes_ready)
        return;

    /* The S-box from the multiplicative inverse in GF(2^8) and the affine
       transformation; p runs through the powers of 3 and q through their
       inverses. */
    do {
        uint8_t x;

        p = (uint8_t) (p ^ (p << 1) ^ ((p & 0x80) ? 0x1b : 0));
        q = (uint8_t) (q ^ (q << 1));
        q = (uint8_t) (q ^ (q << 2));
        q = (uint8_t) (q ^ (q << 4));
        if (q & 0x80)
            q ^= 0x09;
        x       = (uint8_t) (q ^ ((q << 1) | (q >> 7)) ^ ((q << 2) | (q >> 6)) ^ ((q << 3) | (q >> 5)) ^ ((q << 4) | (q >> 4)));
        sbox[p] = (uint8_t) (x ^ 0x63);
    } while (p != 1);
    sbox[0] = 0x63;

    for (int i = 0; i < 256; i++)
        inv_sbox[sbox[i]] = (uint8_t) i;

    for (int i = 0; i < 256; i++) {
        const uint8_t  s  = sbox[i];
        const uint8_t  si = inv_sbox[i];
        const uint32_t e  = ((uint32_t) gf_mul(s, 2) << 24) | ((uint32_t) s << 16) | ((uint32_t) s << 8) | gf_mul(s, 3);
        const uint32_t d  = ((uint32_t) gf_mul(si, 14) << 24) | ((uint32_t) gf_mul(si, 9) << 16) | ((uint32_t) gf_mul(si, 13) << 8) | gf_mul(si, 11);

        for (int t = 0; t < 4; t++) {
            te[t][i] = t ? ror32(e, 8u * (unsigned) t) : e;
            td[t][i] = t ? ror32(d, 8u * (unsigned) t) : d;
        }
    }

    aes_ready = 1;
}

static uint32_t
sub_word(uint32_t w)
{
    return ((uint32_t) sbox[w >> 24] << 24) | ((uint32_t) sbox[(w >> 16) & 0xff] << 16) | ((uint32_t) sbox[(w >> 8) & 0xff] << 8) | sbox[w & 0xff];
}

static int
aes_set_key(aes_key_t *k, const uint8_t *key, size_t length)
{
    const int nk   = (int) (length / 4);
    uint8_t   rcon = 1;
    int       words;

    if ((length != 16) && (length != 24) && (length != 32))
        return QCOW2_CRYPTO_ERR_UNSUPPORTED;
    aes_init_tables();

    k->rounds = nk + 6;
    words     = 4 * (k->rounds + 1);
    for (int i = 0; i < nk; i++)
        k->enc[i] = load_be32(key + 4 * i);
    for (int i = nk; i < words; i++) {
        uint32_t t = k->enc[i - 1];

        if (!(i % nk)) {
            t    = sub_word((t << 8) | (t >> 24)) ^ ((uint32_t) rcon << 24);
            rcon = gf_mul(rcon, 2);
        } else if ((nk > 6) && ((i % nk) == 4))
            t = sub_word(t);
        k->enc[i] = k->enc[i - nk] ^ t;
    }

    /* Round keys of the equivalent inverse cipher. */
    for (int r = 0; r <= k->rounds; r++) {
        for (int j = 0; j < 4; j++) {
            const uint32_t w = k->enc[4 * (k->rounds - r) + j];

            if ((r == 0) || (r == k->rounds))
                k->dec[4 * r + j] = w;
            else
                k->dec[4 * r + j] = td[0][sbox[w >> 24]] ^ td[1][sbox[(w >> 16) & 0xff]] ^ td[2][sbox[(w >> 8) & 0xff]] ^ td[3][sbox[w & 0xff]];
        }
    }
    return QCOW2_CRYPTO_OK;
}

static void
aes_encrypt(const aes_key_t *k, const uint8_t *in, uint8_t *out)
{
    const uint32_t *rk = k->enc;
    uint32_t        s0 = load_be32(in) ^ rk[0];
    uint32_t        s1 = load_be32(in + 4) ^ rk[1];
    uint32_t        s2 = load_be32(in + 8) ^ rk[2];
    uint32_t        s3 = load_be32(in + 12) ^ rk[3];
    uint32_t        t0;
    uint32_t        t1;
    uint32_t        t2;
    uint32_t        t3;

    for (int r = 1; r < k->rounds; r++) {
        rk += 4;
        t0 = te[0][s0 >> 24] ^ te[1][(s1 >> 16) & 0xff] ^ te[2][(s2 >> 8) & 0xff] ^ te[3][s3 & 0xff] ^ rk[0];
        t1 = te[0][s1 >> 24] ^ te[1][(s2 >> 16) & 0xff] ^ te[2][(s3 >> 8) & 0xff] ^ te[3][s0 & 0xff] ^ rk[1];
        t2 = te[0][s2 >> 24] ^ te[1][(s3 >> 16) & 0xff] ^ te[2][(s0 >> 8) & 0xff] ^ te[3][s1 & 0xff] ^ rk[2];
        t3 = te[0][s3 >> 24] ^ te[1][(s0 >> 16) & 0xff] ^ te[2][(s1 >> 8) & 0xff] ^ te[3][s2 & 0xff] ^ rk[3];
        s0 = t0;
        s1 = t1;
        s2 = t2;
        s3 = t3;
    }

    rk += 4;
    t0 = (((uint32_t) sbox[s0 >> 24] << 24) | ((uint32_t) sbox[(s1 >> 16) & 0xff] << 16) | ((uint32_t) sbox[(s2 >> 8) & 0xff] << 8) | sbox[s3 & 0xff]) ^ rk[0];
    t1 = (((uint32_t) sbox[s1 >> 24] << 24) | ((uint32_t) sbox[(s2 >> 16) & 0xff] << 16) | ((uint32_t) sbox[(s3 >> 8) & 0xff] << 8) | sbox[s0 & 0xff]) ^ rk[1];
    t2 = (((uint32_t) sbox[s2 >> 24] << 24) | ((uint32_t) sbox[(s3 >> 16) & 0xff] << 16) | ((uint32_t) sbox[(s0 >> 8) & 0xff] << 8) | sbox[s1 & 0xff]) ^ rk[2];
    t3 = (((uint32_t) sbox[s3 >> 24] << 24) | ((uint32_t) sbox[(s0 >> 16) & 0xff] << 16) | ((uint32_t) sbox[(s1 >> 8) & 0xff] << 8) | sbox[s2 & 0xff]) ^ rk[3];
    store_be32(out, t0);
    store_be32(out + 4, t1);
    store_be32(out + 8, t2);
    store_be32(out + 12, t3);
}

static void
aes_decrypt(const aes_key_t *k, const uint8_t *in, uint8_t *out)
{
    const uint32_t *rk = k->dec;
    uint32_t        s0 = load_be32(in) ^ rk[0];
    uint32_t        s1 = load_be32(in + 4) ^ rk[1];
    uint32_t        s2 = load_be32(in + 8) ^ rk[2];
    uint32_t        s3 = load_be32(in + 12) ^ rk[3];
    uint32_t        t0;
    uint32_t        t1;
    uint32_t        t2;
    uint32_t        t3;

    for (int r = 1; r < k->rounds; r++) {
        rk += 4;
        t0 = td[0][s0 >> 24] ^ td[1][(s3 >> 16) & 0xff] ^ td[2][(s2 >> 8) & 0xff] ^ td[3][s1 & 0xff] ^ rk[0];
        t1 = td[0][s1 >> 24] ^ td[1][(s0 >> 16) & 0xff] ^ td[2][(s3 >> 8) & 0xff] ^ td[3][s2 & 0xff] ^ rk[1];
        t2 = td[0][s2 >> 24] ^ td[1][(s1 >> 16) & 0xff] ^ td[2][(s0 >> 8) & 0xff] ^ td[3][s3 & 0xff] ^ rk[2];
        t3 = td[0][s3 >> 24] ^ td[1][(s2 >> 16) & 0xff] ^ td[2][(s1 >> 8) & 0xff] ^ td[3][s0 & 0xff] ^ rk[3];
        s0 = t0;
        s1 = t1;
        s2 = t2;
        s3 = t3;
    }

    rk += 4;
    t0 = (((uint32_t) inv_sbox[s0 >> 24] << 24) | ((uint32_t) inv_sbox[(s3 >> 16) & 0xff] << 16) | ((uint32_t) inv_sbox[(s2 >> 8) & 0xff] << 8) | inv_sbox[s1 & 0xff]) ^ rk[0];
    t1 = (((uint32_t) inv_sbox[s1 >> 24] << 24) | ((uint32_t) inv_sbox[(s0 >> 16) & 0xff] << 16) | ((uint32_t) inv_sbox[(s3 >> 8) & 0xff] << 8) | inv_sbox[s2 & 0xff]) ^ rk[1];
    t2 = (((uint32_t) inv_sbox[s2 >> 24] << 24) | ((uint32_t) inv_sbox[(s1 >> 16) & 0xff] << 16) | ((uint32_t) inv_sbox[(s0 >> 8) & 0xff] << 8) | inv_sbox[s3 & 0xff]) ^ rk[2];
    t3 = (((uint32_t) inv_sbox[s3 >> 24] << 24) | ((uint32_t) inv_sbox[(s2 >> 16) & 0xff] << 16) | ((uint32_t) inv_sbox[(s1 >> 8) & 0xff] << 8) | inv_sbox[s0 & 0xff]) ^ rk[3];
    store_be32(out, t0);
    store_be32(out + 4, t1);
    store_be32(out + 8, t2);
    store_be32(out + 12, t3);
}

void
qcow2_aes_block(const uint8_t *key, size_t key_length, int decrypt, const uint8_t *in, uint8_t *out)
{
    aes_key_t k;

    if (aes_set_key(&k, key, key_length) != QCOW2_CRYPTO_OK)
        return;
    if (decrypt)
        aes_decrypt(&k, in, out);
    else
        aes_encrypt(&k, in, out);
    wipe(&k, sizeof(k));
}

/* Hashes: SHA-1 (FIPS 180-4), SHA-256 and SHA-512. */

typedef struct hash_ctx_t {
    int      hash;
    uint64_t length; /* Bytes so far; enough for every input here. */
    size_t   fill;
    uint8_t  block[128];
    uint32_t h32[8];
    uint64_t h64[8];
} hash_ctx_t;

static const uint32_t k256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

static const uint64_t k512[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL
};

static uint32_t
rol32(uint32_t v, unsigned n)
{
    return (v << n) | (v >> (32 - n));
}

static uint64_t
ror64(uint64_t v, unsigned n)
{
    return (v >> n) | (v << (64 - n));
}

static void
sha1_block(uint32_t *h, const uint8_t *p)
{
    uint32_t w[80];
    uint32_t a = h[0];
    uint32_t b = h[1];
    uint32_t c = h[2];
    uint32_t d = h[3];
    uint32_t e = h[4];

    for (int i = 0; i < 16; i++)
        w[i] = load_be32(p + 4 * i);
    for (int i = 16; i < 80; i++)
        w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    for (int i = 0; i < 80; i++) {
        uint32_t f;
        uint32_t k;
        uint32_t t;

        if (i < 20) {
            f = (b & c) | (~b & d);
            k = 0x5a827999;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ed9eba1;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8f1bbcdc;
        } else {
            f = b ^ c ^ d;
            k = 0xca62c1d6;
        }
        t = rol32(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rol32(b, 30);
        b = a;
        a = t;
    }

    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
}

#define SHA256_ROUND(a, b, c, d, e, f, g, h, i)                                                           \
    do {                                                                                                  \
        const uint32_t t1_ = h + (ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25)) + ((e & f) ^ (~e & g))       \
            + k256[i] + w[i];                                                                             \
        const uint32_t t2_ = (ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22)) + ((a & b) ^ (a & c) ^ (b & c)); \
        d += t1_;                                                                                         \
        h = t1_ + t2_;                                                                                    \
    } while (0)

static void
sha256_block(uint32_t *hs, const uint8_t *p)
{
    uint32_t w[64];
    uint32_t a = hs[0];
    uint32_t b = hs[1];
    uint32_t c = hs[2];
    uint32_t d = hs[3];
    uint32_t e = hs[4];
    uint32_t f = hs[5];
    uint32_t g = hs[6];
    uint32_t h = hs[7];

    for (int i = 0; i < 16; i++)
        w[i] = load_be32(p + 4 * i);
    for (int i = 16; i < 64; i++) {
        const uint32_t s0 = ror32(w[i - 15], 7) ^ ror32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = ror32(w[i - 2], 17) ^ ror32(w[i - 2], 19) ^ (w[i - 2] >> 10);

        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    /* Eight rounds per pass with the variables renamed instead of moved. */
    for (int i = 0; i < 64; i += 8) {
        SHA256_ROUND(a, b, c, d, e, f, g, h, i);
        SHA256_ROUND(h, a, b, c, d, e, f, g, i + 1);
        SHA256_ROUND(g, h, a, b, c, d, e, f, i + 2);
        SHA256_ROUND(f, g, h, a, b, c, d, e, i + 3);
        SHA256_ROUND(e, f, g, h, a, b, c, d, i + 4);
        SHA256_ROUND(d, e, f, g, h, a, b, c, i + 5);
        SHA256_ROUND(c, d, e, f, g, h, a, b, i + 6);
        SHA256_ROUND(b, c, d, e, f, g, h, a, i + 7);
    }

    hs[0] += a;
    hs[1] += b;
    hs[2] += c;
    hs[3] += d;
    hs[4] += e;
    hs[5] += f;
    hs[6] += g;
    hs[7] += h;
}

#ifdef QCOW2_SHA_NI
/* SHA-256 with the x86 SHA extensions: the key derivation of a LUKS key
   slot runs millions of compressions. */
__attribute__((target("sha,sse4.1"))) static void
sha256_block_ni(uint32_t *hs, const uint8_t *p)
{
    const __m128i mask = _mm_set_epi64x(0x0c0d0e0f08090a0bLL, 0x0405060700010203LL);
    __m128i       m[4];
    __m128i       msg;
    __m128i       tmp;
    __m128i       state0;
    __m128i       state1;
    __m128i       abef;
    __m128i       cdgh;

    tmp    = _mm_shuffle_epi32(_mm_loadu_si128((const __m128i *) hs), 0xb1);
    state1 = _mm_shuffle_epi32(_mm_loadu_si128((const __m128i *) (hs + 4)), 0x1b);
    state0 = _mm_alignr_epi8(tmp, state1, 8);
    state1 = _mm_blend_epi16(state1, tmp, 0xf0);
    abef   = state0;
    cdgh   = state1;

    for (int g = 0; g < 16; g++) {
        __m128i *cur = &m[g & 3];

        if (g < 4)
            *cur = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *) (p + 16 * g)), mask);
        msg    = _mm_add_epi32(*cur, _mm_loadu_si128((const __m128i *) (k256 + 4 * g)));
        state1 = _mm_sha256rnds2_epu32(state1, state0, msg);
        if ((g >= 3) && (g <= 14)) {
            __m128i *next = &m[(g + 1) & 3];

            tmp   = _mm_alignr_epi8(*cur, m[(g - 1) & 3], 4);
            *next = _mm_sha256msg2_epu32(_mm_add_epi32(*next, tmp), *cur);
        }
        msg    = _mm_shuffle_epi32(msg, 0x0e);
        state0 = _mm_sha256rnds2_epu32(state0, state1, msg);
        if ((g >= 1) && (g <= 12))
            m[(g - 1) & 3] = _mm_sha256msg1_epu32(m[(g - 1) & 3], *cur);
    }

    state0 = _mm_add_epi32(state0, abef);
    state1 = _mm_add_epi32(state1, cdgh);
    tmp    = _mm_shuffle_epi32(state0, 0x1b);
    state1 = _mm_shuffle_epi32(state1, 0xb1);
    _mm_storeu_si128((__m128i *) hs, _mm_blend_epi16(tmp, state1, 0xf0));
    _mm_storeu_si128((__m128i *) (hs + 4), _mm_alignr_epi8(state1, tmp, 8));
}

static int
have_sha_ni(void)
{
    static int   checked;
    static int   present;
    unsigned int a;
    unsigned int b;
    unsigned int c;
    unsigned int d;

    if (!checked) {
        present = __get_cpuid(1, &a, &b, &c, &d) && (c & bit_SSE4_1) && (c & bit_SSSE3)
            && __get_cpuid_count(7, 0, &a, &b, &c, &d) && (b & (1u << 29));
        checked = 1;
    }
    return present;
}
#endif

static void
sha512_block(uint64_t *h, const uint8_t *p)
{
    uint64_t w[80];
    uint64_t s[8];

    for (int i = 0; i < 16; i++)
        w[i] = load_be64(p + 8 * i);
    for (int i = 16; i < 80; i++) {
        const uint64_t s0 = ror64(w[i - 15], 1) ^ ror64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        const uint64_t s1 = ror64(w[i - 2], 19) ^ ror64(w[i - 2], 61) ^ (w[i - 2] >> 6);

        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    memcpy(s, h, sizeof(s));
    for (int i = 0; i < 80; i++) {
        const uint64_t S1 = ror64(s[4], 14) ^ ror64(s[4], 18) ^ ror64(s[4], 41);
        const uint64_t ch = (s[4] & s[5]) ^ (~s[4] & s[6]);
        const uint64_t t1 = s[7] + S1 + ch + k512[i] + w[i];
        const uint64_t S0 = ror64(s[0], 28) ^ ror64(s[0], 34) ^ ror64(s[0], 39);
        const uint64_t mj = (s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]);

        s[7] = s[6];
        s[6] = s[5];
        s[5] = s[4];
        s[4] = s[3] + t1;
        s[3] = s[2];
        s[2] = s[1];
        s[1] = s[0];
        s[0] = t1 + S0 + mj;
    }
    for (int i = 0; i < 8; i++)
        h[i] += s[i];
}

static size_t
hash_block_size(int hash)
{
    return (hash == QCOW2_HASH_SHA512) ? 128 : 64;
}

size_t
qcow2_hash_length(int hash)
{
    switch (hash) {
        case QCOW2_HASH_SHA1:
            return 20;
        case QCOW2_HASH_SHA256:
            return 32;
        case QCOW2_HASH_SHA512:
            return 64;
        default:
            return 0;
    }
}

int
qcow2_hash_from_name(const char *name)
{
    if (!strcmp(name, "sha1"))
        return QCOW2_HASH_SHA1;
    if (!strcmp(name, "sha256"))
        return QCOW2_HASH_SHA256;
    if (!strcmp(name, "sha512"))
        return QCOW2_HASH_SHA512;
    return -1;
}

static void
hash_init(hash_ctx_t *c, int hash)
{
    static const uint32_t sha1_iv[5]   = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0 };
    static const uint32_t sha256_iv[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                           0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    static const uint64_t sha512_iv[8] = { 0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL,
                                           0xa54ff53a5f1d36f1ULL, 0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
                                           0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL };

    memset(c, 0, sizeof(*c));
    c->hash = hash;
    if (hash == QCOW2_HASH_SHA1)
        memcpy(c->h32, sha1_iv, sizeof(sha1_iv));
    else if (hash == QCOW2_HASH_SHA256)
        memcpy(c->h32, sha256_iv, sizeof(sha256_iv));
    else
        memcpy(c->h64, sha512_iv, sizeof(sha512_iv));
}

static void
hash_compress(hash_ctx_t *c, const uint8_t *block)
{
    if (c->hash == QCOW2_HASH_SHA1)
        sha1_block(c->h32, block);
    else if (c->hash == QCOW2_HASH_SHA256) {
#ifdef QCOW2_SHA_NI
        if (have_sha_ni())
            sha256_block_ni(c->h32, block);
        else
#endif
            sha256_block(c->h32, block);
    } else
        sha512_block(c->h64, block);
}

static void
hash_update(hash_ctx_t *c, const void *data, size_t length)
{
    const uint8_t *p  = (const uint8_t *) data;
    const size_t   bs = hash_block_size(c->hash);

    c->length += length;
    while (length) {
        size_t n = bs - c->fill;

        if (n > length)
            n = length;
        memcpy(c->block + c->fill, p, n);
        c->fill += n;
        p += n;
        length -= n;
        if (c->fill == bs) {
            hash_compress(c, c->block);
            c->fill = 0;
        }
    }
}

static void
hash_digest(const hash_ctx_t *c, uint8_t *digest)
{
    if (c->hash == QCOW2_HASH_SHA512) {
        for (int i = 0; i < 8; i++)
            store_be64(digest + 8 * i, c->h64[i]);
    } else {
        for (size_t i = 0; i < qcow2_hash_length(c->hash) / 4; i++)
            store_be32(digest + 4 * i, c->h32[i]);
    }
}

static void
hash_final(hash_ctx_t *c, uint8_t *digest)
{
    const size_t   bs   = hash_block_size(c->hash);
    const size_t   lenb = (bs == 128) ? 16 : 8;
    const uint64_t bits = c->length * 8;

    c->block[c->fill++] = 0x80;
    if (c->fill > bs - lenb) {
        memset(c->block + c->fill, 0, bs - c->fill);
        hash_compress(c, c->block);
        c->fill = 0;
    }
    memset(c->block + c->fill, 0, bs - c->fill);
    store_be64(c->block + bs - 8, bits);
    hash_compress(c, c->block);
    hash_digest(c, digest);
}

void
qcow2_hash(int hash, const void *data, size_t length, uint8_t *digest)
{
    hash_ctx_t c;

    hash_init(&c, hash);
    hash_update(&c, data, length);
    hash_final(&c, digest);
}

/* PBKDF2 with HMAC (RFC 8018, RFC 2104). The keyed inner and outer states
   are computed once; every iteration then costs two compressions. */
void
qcow2_pbkdf2(int hash, const void *password, size_t password_length, const uint8_t *salt, size_t salt_length,
             uint32_t iterations, uint8_t *key, size_t key_length)
{
    const size_t bs     = hash_block_size(hash);
    const size_t hl     = qcow2_hash_length(hash);
    uint8_t      k[128] = { 0 };
    uint8_t      pad[128];
    uint8_t      u[64];
    uint8_t      t[64];
    uint8_t      counter[4];
    hash_ctx_t   inner;
    hash_ctx_t   outer;
    hash_ctx_t   c;

    if (!hl)
        return;

    if (password_length > bs)
        qcow2_hash(hash, password, password_length, k);
    else
        memcpy(k, password, password_length);

    hash_init(&inner, hash);
    for (size_t i = 0; i < bs; i++)
        pad[i] = k[i] ^ 0x36;
    hash_update(&inner, pad, bs);
    hash_init(&outer, hash);
    for (size_t i = 0; i < bs; i++)
        pad[i] = k[i] ^ 0x5c;
    hash_update(&outer, pad, bs);

    for (uint32_t block = 1; key_length; block++) {
        const size_t n = (key_length < hl) ? key_length : hl;

        store_be32(counter, block);
        c = inner;
        hash_update(&c, salt, salt_length);
        hash_update(&c, counter, 4);
        hash_final(&c, u);
        c = outer;
        hash_update(&c, u, hl);
        hash_final(&c, u);
        memcpy(t, u, hl);

        /* Later iterations hash exactly one digest after the keyed
           block: pad it once and run the compressions alone. */
        memset(pad, 0, bs);
        pad[hl] = 0x80;
        store_be64(pad + bs - 8, (uint64_t) (bs + hl) * 8);
        for (uint32_t i = 1; i < iterations; i++) {
            memcpy(pad, u, hl);
            c = inner;
            hash_compress(&c, pad);
            hash_digest(&c, pad);
            c = outer;
            hash_compress(&c, pad);
            hash_digest(&c, u);
            for (size_t j = 0; j < hl; j++)
                t[j] ^= u[j];
        }

        memcpy(key, t, n);
        key += n;
        key_length -= n;
    }

    wipe(k, sizeof(k));
    wipe(pad, sizeof(pad));
    wipe(u, sizeof(u));
    wipe(t, sizeof(t));
    wipe(&inner, sizeof(inner));
    wipe(&outer, sizeof(outer));
    wipe(&c, sizeof(c));
}

/* Sector encryption. */

static void
make_iv(const qcow2_crypto_t *cr, uint64_t sector, uint8_t *iv)
{
    memset(iv, 0, 16);
    switch (cr->ivgen) {
        case IV_PLAIN:
            sector &= 0xffffffffULL;
            /* fall through */
        case IV_PLAIN64:
        case IV_ESSIV:
            for (int i = 0; i < 8; i++)
                iv[i] = (uint8_t) (sector >> (8 * i));
            if (cr->ivgen == IV_ESSIV)
                aes_encrypt(&cr->tweak, iv, iv);
            break;
        default:
            break;
    }
}

/* Multiplies the XTS tweak by x in GF(2^128), little-endian. */
static void
xts_next(uint8_t *t)
{
    uint8_t carry = 0;

    for (int i = 0; i < 16; i++) {
        const uint8_t next = (uint8_t) (t[i] >> 7);

        t[i]  = (uint8_t) ((t[i] << 1) | carry);
        carry = next;
    }
    if (carry)
        t[0] ^= 0x87;
}

static void
crypt_sector(const qcow2_crypto_t *cr, uint64_t sector, uint8_t *p, int decrypt)
{
    uint8_t iv[16];
    uint8_t block[16];

    make_iv(cr, sector, iv);
    switch (cr->mode) {
        case MODE_XTS:
            aes_encrypt(&cr->tweak, iv, iv);
            for (unsigned i = 0; i < QCOW2_CRYPTO_SECTOR; i += 16) {
                for (int j = 0; j < 16; j++)
                    block[j] = p[i + j] ^ iv[j];
                if (decrypt)
                    aes_decrypt(&cr->key, block, block);
                else
                    aes_encrypt(&cr->key, block, block);
                for (int j = 0; j < 16; j++)
                    p[i + j] = block[j] ^ iv[j];
                xts_next(iv);
            }
            break;

        case MODE_CBC:
            for (unsigned i = 0; i < QCOW2_CRYPTO_SECTOR; i += 16) {
                if (decrypt) {
                    memcpy(block, p + i, 16);
                    aes_decrypt(&cr->key, p + i, p + i);
                    for (int j = 0; j < 16; j++)
                        p[i + j] ^= iv[j];
                    memcpy(iv, block, 16);
                } else {
                    for (int j = 0; j < 16; j++)
                        p[i + j] ^= iv[j];
                    aes_encrypt(&cr->key, p + i, p + i);
                    memcpy(iv, p + i, 16);
                }
            }
            break;

        default:
            for (unsigned i = 0; i < QCOW2_CRYPTO_SECTOR; i += 16) {
                if (decrypt)
                    aes_decrypt(&cr->key, p + i, p + i);
                else
                    aes_encrypt(&cr->key, p + i, p + i);
            }
            break;
    }
}

void
qcow2_crypto_encrypt(const qcow2_crypto_t *crypto, uint64_t sector, uint8_t *buffer, size_t sectors)
{
    for (size_t i = 0; i < sectors; i++)
        crypt_sector(crypto, sector + i, buffer + i * QCOW2_CRYPTO_SECTOR, 0);
}

void
qcow2_crypto_decrypt(const qcow2_crypto_t *crypto, uint64_t sector, uint8_t *buffer, size_t sectors)
{
    for (size_t i = 0; i < sectors; i++)
        crypt_sector(crypto, sector + i, buffer + i * QCOW2_CRYPTO_SECTOR, 1);
}

const char *
qcow2_crypto_describe(const qcow2_crypto_t *crypto)
{
    return crypto ? crypto->description : "";
}

void
qcow2_crypto_free(qcow2_crypto_t *crypto)
{
    if (crypto) {
        wipe(crypto, sizeof(*crypto));
        free(crypto);
    }
}

/* Sets up a cipher from a key and a LUKS mode string such as
   "xts-plain64" or "cbc-essiv:sha256". */
static int
crypto_setup(qcow2_crypto_t *cr, const char *mode, const uint8_t *key, size_t key_length)
{
    char        chain[32];
    const char *iv;
    int         ret;

    snprintf(chain, sizeof(chain), "%s", mode);
    iv = strchr(chain, '-');
    if (iv)
        chain[iv++ - chain] = '\0';
    else
        iv = "";

    if (!strcmp(chain, "xts"))
        cr->mode = MODE_XTS;
    else if (!strcmp(chain, "cbc"))
        cr->mode = MODE_CBC;
    else if (!strcmp(chain, "ecb"))
        cr->mode = MODE_ECB;
    else
        return QCOW2_CRYPTO_ERR_UNSUPPORTED;

    if (!*iv)
        cr->ivgen = IV_NONE;
    else if (!strcmp(iv, "plain"))
        cr->ivgen = IV_PLAIN;
    else if (!strcmp(iv, "plain64"))
        cr->ivgen = IV_PLAIN64;
    else if (!strncmp(iv, "essiv:", 6)) {
        const int hash = qcow2_hash_from_name(iv + 6);
        uint8_t   salt[64];

        if ((hash < 0) || (qcow2_hash_length(hash) < 16) || (cr->mode == MODE_XTS))
            return QCOW2_CRYPTO_ERR_UNSUPPORTED;
        cr->ivgen = IV_ESSIV;
        qcow2_hash(hash, key, key_length, salt);
        ret = aes_set_key(&cr->tweak, salt, (qcow2_hash_length(hash) > 32) ? 32 : qcow2_hash_length(hash));
        wipe(salt, sizeof(salt));
        if (ret != QCOW2_CRYPTO_OK)
            return ret;
    } else
        return QCOW2_CRYPTO_ERR_UNSUPPORTED;

    if ((cr->mode == MODE_ECB) != (cr->ivgen == IV_NONE))
        return QCOW2_CRYPTO_ERR_UNSUPPORTED;

    if (cr->mode == MODE_XTS) {
        if (key_length & 1)
            return QCOW2_CRYPTO_ERR_UNSUPPORTED;
        ret = aes_set_key(&cr->key, key, key_length / 2);
        if (ret == QCOW2_CRYPTO_OK)
            ret = aes_set_key(&cr->tweak, key + key_length / 2, key_length / 2);
        if (ret == QCOW2_CRYPTO_OK)
            snprintf(cr->description, sizeof(cr->description), "aes-%u-%s", (unsigned) (key_length * 4), mode);
    } else {
        ret = aes_set_key(&cr->key, key, key_length);
        if (ret == QCOW2_CRYPTO_OK)
            snprintf(cr->description, sizeof(cr->description), "aes-%u-%s", (unsigned) (key_length * 8), mode);
    }
    return ret;
}

int
qcow2_crypto_open_aes(const char *passphrase, size_t passphrase_length, qcow2_crypto_t **crypto)
{
    uint8_t         key[16] = { 0 };
    qcow2_crypto_t *cr;
    int             ret;

    if (!passphrase || !crypto)
        return QCOW2_CRYPTO_ERR_PARAM;
    cr = (qcow2_crypto_t *) calloc(1, sizeof(qcow2_crypto_t));
    if (!cr)
        return QCOW2_CRYPTO_ERR_NO_MEMORY;

    memcpy(key, passphrase, (passphrase_length > sizeof(key)) ? sizeof(key) : passphrase_length);
    ret = crypto_setup(cr, "cbc-plain64", key, sizeof(key));
    wipe(key, sizeof(key));
    if (ret != QCOW2_CRYPTO_OK) {
        qcow2_crypto_free(cr);
        return ret;
    }
    *crypto = cr;
    return QCOW2_CRYPTO_OK;
}

/* The anti-forensic splitter's diffusion step (LUKS on-disk format,
   section 2.4). */
static void
af_diffuse(int hash, uint8_t *buf, size_t length)
{
    const size_t hl = qcow2_hash_length(hash);
    uint8_t      digest[64];
    uint8_t      counter[4];
    hash_ctx_t   c;

    for (size_t i = 0; i * hl < length; i++) {
        const size_t n = ((length - i * hl) < hl) ? (length - i * hl) : hl;

        store_be32(counter, (uint32_t) i);
        hash_init(&c, hash);
        hash_update(&c, counter, 4);
        hash_update(&c, buf + i * hl, n);
        hash_final(&c, digest);
        memcpy(buf + i * hl, digest, n);
    }
    wipe(digest, sizeof(digest));
}

static void
copy_field(char *dst, const uint8_t *src, size_t length)
{
    memcpy(dst, src, length);
    dst[length] = '\0';
}

int
qcow2_crypto_open_luks(const uint8_t *area, size_t area_length, const char *passphrase, size_t passphrase_length,
                       qcow2_crypto_t **crypto)
{
    static const uint8_t magic[LUKS_MAGIC_LEN] = { 'L', 'U', 'K', 'S', 0xba, 0xbe };
    char                 cipher[33];
    char                 mode[33];
    char                 hash_name[33];
    uint32_t             key_bytes;
    uint32_t             digest_iter;
    int                  hash;
    uint8_t             *material = NULL;
    uint8_t              slot_key[LUKS_MAX_KEY];
    uint8_t              mk[LUKS_MAX_KEY];
    uint8_t              digest[LUKS_DIGEST_LEN];
    qcow2_crypto_t      *cr  = NULL;
    int                  ret = QCOW2_CRYPTO_ERR_PASSPHRASE;

    if (!area || !passphrase || !crypto)
        return QCOW2_CRYPTO_ERR_PARAM;
    if ((area_length < LUKS_HEADER_LEN) || memcmp(area, magic, sizeof(magic)) || ((area[6] << 8 | area[7]) != 1))
        return QCOW2_CRYPTO_ERR_CORRUPT;

    copy_field(cipher, area + 8, 32);
    copy_field(mode, area + 40, 32);
    copy_field(hash_name, area + 72, 32);
    key_bytes   = load_be32(area + 108);
    digest_iter = load_be32(area + 164);

    if (strcmp(cipher, "aes")) {
        return QCOW2_CRYPTO_ERR_UNSUPPORTED;
    }
    hash = qcow2_hash_from_name(hash_name);
    if (hash < 0)
        return QCOW2_CRYPTO_ERR_UNSUPPORTED;
    if (!key_bytes || (key_bytes > LUKS_MAX_KEY) || !digest_iter || (digest_iter > LUKS_MAX_ITERATIONS))
        return QCOW2_CRYPTO_ERR_CORRUPT;

    cr = (qcow2_crypto_t *) calloc(1, sizeof(qcow2_crypto_t));
    if (!cr)
        return QCOW2_CRYPTO_ERR_NO_MEMORY;

    for (int s = 0; s < LUKS_SLOTS; s++) {
        const uint8_t *slot       = area + 208 + 48 * s;
        const uint32_t iterations = load_be32(slot + 4);
        const uint32_t km_offset  = load_be32(slot + 40);
        const uint32_t stripes    = load_be32(slot + 44);
        uint64_t       km_length;
        qcow2_crypto_t slot_cr;

        if (load_be32(slot) != LUKS_SLOT_ACTIVE)
            continue;
        if (!iterations || (iterations > LUKS_MAX_ITERATIONS) || !stripes || (stripes > LUKS_MAX_STRIPES)) {
            ret = QCOW2_CRYPTO_ERR_CORRUPT;
            break;
        }
        km_length = ((uint64_t) key_bytes * stripes + QCOW2_CRYPTO_SECTOR - 1) & ~(uint64_t) (QCOW2_CRYPTO_SECTOR - 1);
        if ((uint64_t) km_offset * QCOW2_CRYPTO_SECTOR + km_length > area_length) {
            ret = QCOW2_CRYPTO_ERR_CORRUPT;
            break;
        }

        qcow2_pbkdf2(hash, passphrase, passphrase_length, slot + 8, LUKS_SALT_LEN, iterations, slot_key, key_bytes);
        memset(&slot_cr, 0, sizeof(slot_cr));
        ret = crypto_setup(&slot_cr, mode, slot_key, key_bytes);
        if (ret != QCOW2_CRYPTO_OK) {
            wipe(&slot_cr, sizeof(slot_cr));
            break;
        }

        free(material);
        material = (uint8_t *) malloc((size_t) km_length);
        if (!material) {
            wipe(&slot_cr, sizeof(slot_cr));
            ret = QCOW2_CRYPTO_ERR_NO_MEMORY;
            break;
        }
        memcpy(material, area + (size_t) km_offset * QCOW2_CRYPTO_SECTOR, (size_t) km_length);
        qcow2_crypto_decrypt(&slot_cr, 0, material, (size_t) (km_length / QCOW2_CRYPTO_SECTOR));
        wipe(&slot_cr, sizeof(slot_cr));

        /* Merge the stripes into the master key candidate. */
        memset(mk, 0, sizeof(mk));
        for (uint32_t i = 0; i + 1 < stripes; i++) {
            for (uint32_t j = 0; j < key_bytes; j++)
                mk[j] ^= material[(size_t) i * key_bytes + j];
            af_diffuse(hash, mk, key_bytes);
        }
        for (uint32_t j = 0; j < key_bytes; j++)
            mk[j] ^= material[(size_t) (stripes - 1) * key_bytes + j];
        wipe(material, (size_t) km_length);

        qcow2_pbkdf2(hash, mk, key_bytes, area + 132, LUKS_SALT_LEN, digest_iter, digest, sizeof(digest));
        if (!memcmp(digest, area + 112, LUKS_DIGEST_LEN)) {
            ret = crypto_setup(cr, mode, mk, key_bytes);
            break;
        }
        ret = QCOW2_CRYPTO_ERR_PASSPHRASE;
    }

    free(material);
    wipe(slot_key, sizeof(slot_key));
    wipe(mk, sizeof(mk));
    if (ret != QCOW2_CRYPTO_OK) {
        qcow2_crypto_free(cr);
        return ret;
    }
    *crypto = cr;
    return QCOW2_CRYPTO_OK;
}
