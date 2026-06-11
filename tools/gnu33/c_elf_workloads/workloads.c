typedef unsigned int u32;
typedef signed int s32;
typedef unsigned char u8;
typedef signed char s8;

__attribute__((section(".results"))) volatile u32 results[16];

static u32 __attribute__((noinline)) div_u32(u32 n, u32 d) {
  u32 q = 0;
  u32 r = 0;
  int i;

  for (i = 31; i >= 0; --i) {
    r = (r << 1) | ((n >> i) & 1u);
    if (r >= d) {
      r -= d;
      q |= 1u << i;
    }
  }

  return q;
}

static u32 __attribute__((noinline)) atan_inv_q28(u32 denom, int terms) {
  u32 denom2 = denom * denom;
  u32 term = div_u32(1u << 28, denom);
  u32 sum = 0;
  int k;

  for (k = 0; k < terms; ++k) {
    u32 part = div_u32(term, (u32)(2 * k + 1));
    if ((k & 1) != 0) {
      sum -= part;
    } else {
      sum += part;
    }
    term = div_u32(term, denom2);
  }

  return sum;
}

static u32 __attribute__((noinline)) pi_q28(void) {
  return (atan_inv_q28(5u, 16) << 4) - (atan_inv_q28(239u, 4) << 2);
}

static u32 __attribute__((noinline)) crc32_123456789(void) {
  static const u8 data[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  u32 crc = 0xffffffffu;
  int i;
  int bit;

  for (i = 0; i < 9; ++i) {
    crc ^= data[i];
    for (bit = 0; bit < 8; ++bit) {
      u32 mask = 0u - (crc & 1u);
      crc = (crc >> 1) ^ (0xedb88320u & mask);
    }
  }

  return ~crc;
}

static void __attribute__((noinline)) xtea_encrypt(u32 *out0, u32 *out1) {
  static const u32 key[4] = {0x00112233u, 0x44556677u, 0x8899aabbu, 0xccddeeffu};
  u32 v0 = 0x12345678u;
  u32 v1 = 0x9abcdef0u;
  u32 sum = 0u;
  const u32 delta = 0x9e3779b9u;
  int i;

  for (i = 0; i < 32; ++i) {
    v0 += ((((v1 << 4) ^ (v1 >> 5)) + v1) ^ (sum + key[sum & 3u]));
    sum += delta;
    v1 += ((((v0 << 4) ^ (v0 >> 5)) + v0) ^ (sum + key[(sum >> 11) & 3u]));
  }

  *out0 = v0;
  *out1 = v1;
}

static int clamp8(int value) {
  if (value < 0) {
    return 0;
  }
  if (value > 255) {
    return 255;
  }
  return value;
}

static u32 pack4(const u8 *values) {
  return ((u32)values[0]) | ((u32)values[1] << 8) | ((u32)values[2] << 16) | ((u32)values[3] << 24);
}

static void __attribute__((noinline)) jpegish_block(u32 *checksum, u32 *sum_pixels, u32 *first_pack,
                                                     u32 *last_pack) {
  static const u8 zigzag[64] = {
      0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
      12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
      35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
      58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
  static const u8 quant[64] = {
      16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55,
      14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22, 29, 51, 87, 80, 62,
      18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92,
      49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99};
  static const s8 coeff[64] = {
      26, -3, 0, -3, -2, -6, 2, -4, 1, -2, 1, 0, 0, 0, 0, 0,
      -1, 1,  0, 0,  0,  0,  0, 0,  0, 0,  0, 0, 0, 0, 0, 0,
      0,  0,  0, 0,  0,  0,  0, 0,  0, 0,  0, 0, 0, 0, 0, 0,
      0,  0,  0, 0,  0,  0,  0, 0,  0, 0,  0, 0, 0, 0, 0, 0};
  s32 block[64];
  s32 tmp[64];
  u8 pixels[64];
  u32 fnv = 2166136261u;
  u32 sum = 0u;
  int i;
  int x;
  int y;

  for (i = 0; i < 64; ++i) {
    block[i] = 0;
    tmp[i] = 0;
    pixels[i] = 0;
  }
  for (i = 0; i < 64; ++i) {
    block[zigzag[i]] = (s32)coeff[i] * (s32)quant[i];
  }

  for (y = 0; y < 8; ++y) {
    int p = y * 8;
    s32 b0 = block[p + 0];
    s32 b1 = block[p + 1];
    s32 b2 = block[p + 2];
    s32 b3 = block[p + 3];
    s32 b4 = block[p + 4];
    s32 b5 = block[p + 5];
    s32 b6 = block[p + 6];
    s32 b7 = block[p + 7];
    s32 a0 = b0 + b4;
    s32 a1 = b0 - b4;
    s32 a2 = (b2 >> 1) - b6;
    s32 a3 = b2 + (b6 >> 1);
    s32 a4 = (b1 >> 1) - b7;
    s32 a5 = b1 + (b7 >> 1);
    s32 a6 = (b3 >> 1) - b5;
    s32 a7 = b3 + (b5 >> 1);
    tmp[p + 0] = a0 + a3 + a5;
    tmp[p + 1] = a1 + a2 + a7;
    tmp[p + 2] = a1 - a2 + a6;
    tmp[p + 3] = a0 - a3 + a4;
    tmp[p + 4] = a0 - a3 - a4;
    tmp[p + 5] = a1 - a2 - a6;
    tmp[p + 6] = a1 + a2 - a7;
    tmp[p + 7] = a0 + a3 - a5;
  }

  for (x = 0; x < 8; ++x) {
    s32 b0 = tmp[x + 0];
    s32 b1 = tmp[x + 8];
    s32 b2 = tmp[x + 16];
    s32 b3 = tmp[x + 24];
    s32 b4 = tmp[x + 32];
    s32 b5 = tmp[x + 40];
    s32 b6 = tmp[x + 48];
    s32 b7 = tmp[x + 56];
    s32 a0 = b0 + b4;
    s32 a1 = b0 - b4;
    s32 a2 = (b2 >> 1) - b6;
    s32 a3 = b2 + (b6 >> 1);
    s32 a4 = (b1 >> 1) - b7;
    s32 a5 = b1 + (b7 >> 1);
    s32 a6 = (b3 >> 1) - b5;
    s32 a7 = b3 + (b5 >> 1);
    s32 vals[8];
    vals[0] = a0 + a3 + a5;
    vals[1] = a1 + a2 + a7;
    vals[2] = a1 - a2 + a6;
    vals[3] = a0 - a3 + a4;
    vals[4] = a0 - a3 - a4;
    vals[5] = a1 - a2 - a6;
    vals[6] = a1 + a2 - a7;
    vals[7] = a0 + a3 - a5;
    for (y = 0; y < 8; ++y) {
      u8 value = (u8)clamp8(((vals[y] + 32) >> 6) + 128);
      pixels[y * 8 + x] = value;
      fnv = (fnv ^ value) * 16777619u;
      sum += value;
    }
  }

  *checksum = fnv;
  *sum_pixels = sum;
  *first_pack = pack4(&pixels[0]);
  *last_pack = pack4(&pixels[60]);
}

int main(void) {
  u32 pi = pi_q28();
  u32 crc = crc32_123456789();
  u32 xtea0;
  u32 xtea1;
  u32 jpeg_checksum;
  u32 jpeg_sum;
  u32 first_pack;
  u32 last_pack;
  u32 mix;

  xtea_encrypt(&xtea0, &xtea1);
  jpegish_block(&jpeg_checksum, &jpeg_sum, &first_pack, &last_pack);
  mix = 0xc33e1f00u ^ pi ^ crc ^ xtea0 ^ xtea1 ^ jpeg_checksum ^ jpeg_sum ^ first_pack ^ last_pack;

  results[0] = pi;
  results[1] = crc;
  results[2] = xtea0;
  results[3] = xtea1;
  results[4] = jpeg_checksum;
  results[5] = jpeg_sum;
  results[6] = first_pack;
  results[7] = last_pack;
  results[8] = mix;

  return (int)mix;
}
