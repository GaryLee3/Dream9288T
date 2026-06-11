volatile unsigned int results[8];

static unsigned int __attribute__((noinline)) mix_step(unsigned int value, unsigned int salt) {
  value ^= salt + 0x9e3779b9u;
  value = (value << 5) | (value >> 27);
  value += (salt << 3) ^ (value >> 11);
  return value;
}

int main(void) {
  unsigned int a = 0x12345678u;
  unsigned int b = 0x00c33c33u;
  unsigned int c = 0;
  unsigned int i;

  for (i = 0; i < 16; ++i) {
    a = mix_step(a + i, b);
    if ((a & 0x80000000u) != 0) {
      b ^= (a >> 3) + i;
    } else {
      b += (a << 1) ^ i;
    }
    c += (a ^ b) + i;
  }

  results[0] = a;
  results[1] = b;
  results[2] = c;
  results[3] = a ^ b ^ c;
  results[4] = (a < b) ? a : b;
  return (int)results[3];
}
