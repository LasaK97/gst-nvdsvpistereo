
/*
 * Unit test for sbs_split_nv12. No framework: asserts plus a pass line.
 * Build: g++ -std=c++17 test_sbs_split.cpp sbs_split.cpp -o test_sbs_split
 * Run:   ./test_sbs_split
 */
#include "sbs_split.h"

#include <cassert>
#include <cstdint>
#include <cstdio>

static void test_padded_pitch()
{
  /* 1920x600 SBS with a padded NVMM pitch (e.g. 2048) to verify that the split
   * uses the supplied pitch value and not the frame width. */
  uint8_t y_base[4], uv_base[4]; /* only the addresses matter here */
  NvSbsEyeView left, right;

  sbs_split_nv12(y_base, uv_base, /*pitch=*/2048, /*w=*/1920, /*h=*/600, &left, &right);

  assert(left.width == 960 && right.width == 960);
  assert(left.height == 600 && right.height == 600);
  assert(left.pitch == 2048 && right.pitch == 2048);

  /* Left eye is the plane base. */
  assert(left.y == y_base);
  assert(left.uv == uv_base);

  /* Right eye is offset by eye_w = 960 bytes in BOTH planes. */
  assert(right.y == y_base + 960);
  assert(right.uv == uv_base + 960);
}

static void test_offset_is_half_width_not_pitch()
{
  /* The horizontal offset must be width/2, independent of the pitch value. */
  uint8_t y_base[4], uv_base[4];
  NvSbsEyeView left, right;

  sbs_split_nv12(
    y_base, uv_base, /*pitch=*/4096, /*w=*/3840, /*h=*/1200, &left, &right); /* HD1200 SBS */

  assert(left.width == 1920 && right.width == 1920);
  assert(right.y == y_base + 1920);
  assert(right.uv == uv_base + 1920);
  assert(left.pitch == 4096 && right.pitch == 4096);
}

int main()
{
  test_padded_pitch();
  test_offset_is_half_width_not_pitch();
  printf("sbs_split: all tests passed\n");
  return 0;
}