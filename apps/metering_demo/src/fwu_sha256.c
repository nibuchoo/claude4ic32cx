/*******************************************************************************
  Small portable SHA-256 (FIPS 180-4) for firmware image checks.
 *******************************************************************************/

#include <string.h>
#include "fwu_sha256.h"

static const uint32_t K[64] =
{
    0x428a2f98UL, 0x71374491UL, 0xb5c0fbcfUL, 0xe9b5dba5UL, 0x3956c25bUL, 0x59f111f1UL, 0x923f82a4UL, 0xab1c5ed5UL,
    0xd807aa98UL, 0x12835b01UL, 0x243185beUL, 0x550c7dc3UL, 0x72be5d74UL, 0x80deb1feUL, 0x9bdc06a7UL, 0xc19bf174UL,
    0xe49b69c1UL, 0xefbe4786UL, 0x0fc19dc6UL, 0x240ca1ccUL, 0x2de92c6fUL, 0x4a7484aaUL, 0x5cb0a9dcUL, 0x76f988daUL,
    0x983e5152UL, 0xa831c66dUL, 0xb00327c8UL, 0xbf597fc7UL, 0xc6e00bf3UL, 0xd5a79147UL, 0x06ca6351UL, 0x14292967UL,
    0x27b70a85UL, 0x2e1b2138UL, 0x4d2c6dfcUL, 0x53380d13UL, 0x650a7354UL, 0x766a0abbUL, 0x81c2c92eUL, 0x92722c85UL,
    0xa2bfe8a1UL, 0xa81a664bUL, 0xc24b8b70UL, 0xc76c51a3UL, 0xd192e819UL, 0xd6990624UL, 0xf40e3585UL, 0x106aa070UL,
    0x19a4c116UL, 0x1e376c08UL, 0x2748774cUL, 0x34b0bcb5UL, 0x391c0cb3UL, 0x4ed8aa4aUL, 0x5b9cca4fUL, 0x682e6ff3UL,
    0x748f82eeUL, 0x78a5636fUL, 0x84c87814UL, 0x8cc70208UL, 0x90befffaUL, 0xa4506cebUL, 0xbef9a3f7UL, 0xc67178f2UL
};

#define ROR(x, n)   (((x) >> (n)) | ((x) << (32U - (n))))

static void lFWU_Sha256Block(uint32_t h[8], const uint8_t *p)
{
    uint32_t w[64], a, b, c, d, e, f, g, k, t1, t2;
    uint32_t i;

    for (i = 0U; i < 16U; i++)
    {
        w[i] = ((uint32_t)p[4U * i] << 24) | ((uint32_t)p[4U * i + 1U] << 16) |
               ((uint32_t)p[4U * i + 2U] << 8) | (uint32_t)p[4U * i + 3U];
    }
    for (i = 16U; i < 64U; i++)
    {
        uint32_t s0 = ROR(w[i - 15U], 7U) ^ ROR(w[i - 15U], 18U) ^ (w[i - 15U] >> 3);
        uint32_t s1 = ROR(w[i - 2U], 17U) ^ ROR(w[i - 2U], 19U) ^ (w[i - 2U] >> 10);
        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }

    a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; k = h[7];
    for (i = 0U; i < 64U; i++)
    {
        t1 = k + (ROR(e, 6U) ^ ROR(e, 11U) ^ ROR(e, 25U)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        t2 = (ROR(a, 2U) ^ ROR(a, 13U) ^ ROR(a, 22U)) + ((a & b) ^ (a & c) ^ (b & c));
        k = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += k;
}

void fwu_sha256(const uint8_t *data, size_t len, uint8_t digest[32])
{
    fwu_sha256_kick(data, len, digest, NULL);
}

void fwu_sha256_kick(const uint8_t *data, size_t len, uint8_t digest[32], void (*kick)(void))
{
    uint32_t h[8] = { 0x6a09e667UL, 0xbb67ae85UL, 0x3c6ef372UL, 0xa54ff53aUL,
                      0x510e527fUL, 0x9b05688cUL, 0x1f83d9abUL, 0x5be0cd19UL };
    uint8_t tail[128];
    size_t full = len & ~(size_t)63U;
    size_t rest = len - full;
    size_t tailLen = (rest < 56U) ? 64U : 128U;
    uint64_t bits = (uint64_t)len * 8U;
    size_t i;

    for (i = 0U; i < full; i += 64U)
    {
        if ((kick != NULL) && ((i & 0xFFFFU) == 0U))
        {
            kick();
        }
        lFWU_Sha256Block(h, &data[i]);
    }

    (void) memset(tail, 0, sizeof(tail));
    (void) memcpy(tail, &data[full], rest);
    tail[rest] = 0x80U;
    for (i = 0U; i < 8U; i++)
    {
        tail[tailLen - 1U - i] = (uint8_t)(bits >> (8U * i));
    }
    lFWU_Sha256Block(h, tail);
    if (tailLen == 128U)
    {
        lFWU_Sha256Block(h, &tail[64]);
    }

    for (i = 0U; i < 8U; i++)
    {
        digest[4U * i]      = (uint8_t)(h[i] >> 24);
        digest[4U * i + 1U] = (uint8_t)(h[i] >> 16);
        digest[4U * i + 2U] = (uint8_t)(h[i] >> 8);
        digest[4U * i + 3U] = (uint8_t)h[i];
    }
}
