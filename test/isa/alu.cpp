// SPDX-License-Identifier: GPL-3.0-only
#include "blackfin/core.hpp"
#include "jit/llvm/prepare.hpp"
#include "runtime.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <span>

namespace {

using blackfin::Register;
using blackfin::State;
using blackfin::Stop;

constexpr std::uint32_t entry = 0x1000;
constexpr std::uint32_t r0 = 0x8000ab84;
constexpr std::uint32_t p0 = 0x10000011;
constexpr std::uint32_t p1 = 0x80000009;

// GNU as 2.42, -mcpu=bf531, from alu.s.
constexpr auto code = std::to_array<std::uint8_t>(
    {0x11, 0x50, 0x11, 0x52, 0x11, 0x54, 0x11, 0x56, 0x11, 0x58, 0xc8, 0x40, 0x08, 0x43, 0x48, 0x43,
     0x88, 0x42, 0xc8, 0x42, 0x88, 0x43, 0xc8, 0x43, 0x22, 0xc4, 0x0a, 0x80, 0x02, 0xc4, 0x0a, 0xa0,
     0x23, 0xc4, 0x0a, 0x60, 0x82, 0xc6, 0x41, 0x80, 0x82, 0xc6, 0xc1, 0x81, 0x82, 0xc6, 0xc1, 0x01,
     0x40, 0x4f, 0x40, 0x4e, 0x40, 0x4d, 0x10, 0x49, 0x10, 0x48, 0x10, 0x4b, 0x10, 0x4c, 0x08, 0x44,
     0xc8, 0x44, 0xc8, 0x45, 0x81, 0x07, 0x41, 0x06, 0x41, 0x06, 0x00, 0x02, 0x09, 0x02, 0x18, 0x02,
     0x80, 0xc6, 0x19, 0xa0, 0x80, 0xc6, 0xe1, 0x91, 0x80, 0xc6, 0xe9, 0x21, 0x80, 0xc6, 0x11, 0x50,
     0x80, 0xc6, 0x09, 0x60, 0x08, 0x41, 0x48, 0x41, 0x08, 0x40, 0x48, 0x40, 0x88, 0x40, 0x80, 0x40,
     0x07, 0xc4, 0x08, 0x80, 0x06, 0xc6, 0x01, 0xc0, 0x07, 0xc4, 0x01, 0x40, 0x07, 0xc4, 0x01, 0x00,
     0x40, 0xc2, 0x01, 0x20, 0x44, 0xc2, 0x01, 0x80, 0x44, 0xc2, 0x01, 0x64, 0x08, 0xc2, 0x01, 0x20,
     0x0c, 0xc2, 0x01, 0xa2, 0x00, 0xc2, 0x01, 0x20, 0x04, 0xc6, 0x08, 0xc0, 0x04, 0xc6, 0x01, 0x40,
     0x07, 0xc4, 0x08, 0xc0, 0x07, 0xc4, 0x08, 0xe0, 0x02, 0xc6, 0x10, 0x82, 0x02, 0xc6, 0x01, 0x80,
     0x02, 0xc6, 0x11, 0x00, 0x02, 0xc6, 0x11, 0x40, 0x02, 0xc6, 0x11, 0xc0, 0x48, 0x42, 0x08, 0x42,
     0x00, 0x42, 0x08, 0x4f, 0x08, 0x42, 0x08, 0x42, 0x08, 0x42, 0x08, 0x42, 0x08, 0x42, 0x08, 0x42,
     0x08, 0x42, 0x08, 0x42, 0x08, 0x42, 0x08, 0x42, 0x08, 0x42, 0x08, 0x42, 0x08, 0x42, 0x08, 0x42,
     0x08, 0x42, 0x08, 0x42, 0xc0, 0x42, 0x8c, 0xc2, 0x10, 0xa0, 0x88, 0xc2, 0x0a, 0x20, 0x8c, 0xc2,
     0x0a, 0x80, 0x80, 0xc2, 0x0a, 0x20, 0x84, 0xc2, 0x0a, 0xa0, 0x0a, 0xc6, 0x08, 0x80, 0x0a, 0xc6,
     0x08, 0xc0, 0x0a, 0xc6, 0x08, 0x00, 0x0a, 0xc6, 0x08, 0x40, 0x08, 0xc3, 0x0a, 0x20, 0x0c, 0xc3,
     0x0a, 0xc0, 0x00, 0xc3, 0x0a, 0x26, 0x04, 0xc3, 0x0a, 0x00, 0x1c, 0xc3, 0x0a, 0xc0});

struct Test {
  std::size_t offset;
  std::size_t size;
  std::uint32_t result;
  std::uint32_t flags;
  bool pointer{false};
  std::uint32_t r1{0xf123ab81};
  std::uint32_t r2{0x40002000};
  std::uint32_t astat{0x0103302f};
  std::uint32_t initial_r0{r0};
  std::optional<std::uint32_t> second_result = std::nullopt;
};

// Register outputs from GNU Blackfin 14.2 and the BF53x shift specifications.
constexpr std::array tests{
    // R0 = R1 + R2;
    Test{.offset = 0x00,
         .size = 2,
         .result = 0x80000000,
         .flags = 0x0303202a,
         .r1 = 0x7fffffff,
         .r2 = 0x1},
    // R0 = R1 - R2;
    Test{.offset = 0x02,
         .size = 2,
         .result = 0x7fffffff,
         .flags = 0x0303302c,
         .r1 = 0x80000000,
         .r2 = 0x1},
    // R0 = R1 & R2;
    Test{.offset = 0x04, .size = 2, .result = 0x40002000, .flags = 0x02032020, .astat = 0x303302f},
    // R0 = R1 | R2;
    Test{.offset = 0x06, .size = 2, .result = 0xf123ab81, .flags = 0x00032022},
    // R0 = R1 ^ R2;
    Test{.offset = 0x08, .size = 2, .result = 0xb1238b81, .flags = 0x00032022},
    // R0 *= R1;
    Test{.offset = 0x0a, .size = 2, .result = 0xa9f39984, .flags = 0x0103302f},
    // R0 = R1.B (X);
    Test{.offset = 0x0c, .size = 2, .result = 0xffffff81, .flags = 0x00032022},
    // R0 = R1.B (Z);
    Test{.offset = 0x0e, .size = 2, .result = 0x00000081, .flags = 0x00032020},
    // R0 = R1.L (X);
    Test{.offset = 0x10, .size = 2, .result = 0xffffab81, .flags = 0x00032022},
    // R0 = R1.L (Z);
    Test{.offset = 0x12, .size = 2, .result = 0x0000ab81, .flags = 0x00032020},
    // R0 = -R1;
    Test{.offset = 0x14, .size = 2, .result = 0x80000000, .flags = 0x0303202a, .r1 = 0x80000000},
    // R0 =~ R1;
    Test{.offset = 0x16, .size = 2, .result = 0x0edc547e, .flags = 0x00032020},
    // R0.H = R1.H + R2.L (NS);
    Test{.offset = 0x18,
         .size = 4,
         .result = 0x8000ab84,
         .flags = 0x0303202a,
         .r1 = 0x7fff0000,
         .r2 = 0x1},
    // R0.L = R1.H + R2.L (S);
    Test{.offset = 0x1c,
         .size = 4,
         .result = 0x80007fff,
         .flags = 0x03032028,
         .r1 = 0x7fff0000,
         .r2 = 0x1},
    // R0.H = R1.L - R2.H (S);
    Test{.offset = 0x20,
         .size = 4,
         .result = 0x8000ab84,
         .flags = 0x0303302e,
         .r1 = 0x8000,
         .r2 = 0x10000},
    // R0 = R1 << 0x8;
    Test{.offset = 0x24, .size = 4, .result = 0x23ab8100, .flags = 0x0303302c},
    // R0 = R1 >> 0x8;
    Test{.offset = 0x28, .size = 4, .result = 0x00f123ab, .flags = 0x00033024},
    // R0 = R1 >>> 0x8;
    Test{.offset = 0x2c, .size = 4, .result = 0xfff123ab, .flags = 0x00033026},
    // R0 <<= 0x8;
    Test{.offset = 0x30, .size = 2, .result = 0x00ab8400, .flags = 0x00033024},
    // R0 >>= 0x8;
    Test{.offset = 0x32, .size = 2, .result = 0x008000ab, .flags = 0x00033024},
    // R0 >>>= 0x8;
    Test{.offset = 0x34, .size = 2, .result = 0xff8000ab, .flags = 0x00033026},
    // CC = BITTST (R0, 0x2);
    Test{.offset = 0x36, .size = 2, .result = 0x8000ab84, .flags = 0x0103302f},
    // CC = !BITTST (R0, 0x2);
    Test{.offset = 0x38, .size = 2, .result = 0x8000ab84, .flags = 0x0103300f},
    // BITTGL (R0, 0x2);
    Test{.offset = 0x3a, .size = 2, .result = 0x8000ab80, .flags = 0x00032022},
    // BITCLR (R0, 0x2);
    Test{.offset = 0x3c, .size = 2, .result = 0x8000ab80, .flags = 0x00032022},
    // P0 -= P1;
    Test{.offset = 0x3e, .size = 2, .result = 0x90000008, .flags = 0x0103302f, .pointer = true},
    // P0 = P1 >> 0x2;
    Test{.offset = 0x40, .size = 2, .result = 0x20000002, .flags = 0x0103302f, .pointer = true},
    // P0 = (P0 + P1) << 0x2;
    Test{.offset = 0x42, .size = 2, .result = 0x40000068, .flags = 0x0103302f, .pointer = true},
    // IF CC P0 = R1;
    Test{.offset = 0x44, .size = 2, .result = 0xf123ab81, .flags = 0x0103302f, .pointer = true},
    // IF !CC R0 = P1;
    Test{.offset = 0x46, .size = 2, .result = 0x80000009, .flags = 0x0103300f, .astat = 0x103300f},
    // IF !CC R0 = P1;
    Test{.offset = 0x48, .size = 2, .result = 0x8000ab84, .flags = 0x0103302f},
    // R0 = CC;
    Test{.offset = 0x4a, .size = 2, .result = 1, .flags = 0x0103302f},
    Test{.offset = 0x4a, .size = 2, .result = 0, .flags = 0x0103300f, .astat = 0x0103300f},
    // CC = R1;
    Test{.offset = 0x4c,
         .size = 2,
         .result = r0,
         .flags = 0x0103302f,
         .r1 = 0x80000000,
         .astat = 0x0103300f},
    Test{.offset = 0x4c, .size = 2, .result = r0, .flags = 0x0103300f, .r1 = 0},
    // CC = !CC;
    Test{.offset = 0x4e, .size = 2, .result = r0, .flags = 0x0103300f},
    Test{.offset = 0x4e, .size = 2, .result = r0, .flags = 0x0103302f, .astat = 0x0103300f},
    // R0.H = R1.L << 3;
    Test{.offset = 0x50, .size = 4, .result = 0x91a0ab84, .flags = 0x00033026, .r1 = 0xf1231234},
    // R0.L = R1.H >> 4;
    Test{.offset = 0x54, .size = 4, .result = 0x80000f12, .flags = 0x00033024},
    // R0.H = R1.L >>> 3;
    Test{.offset = 0x58, .size = 4, .result = 0xf570ab84, .flags = 0x00033026},
    // R0.L = R1.H << 2 (S);
    Test{.offset = 0x5c, .size = 4, .result = 0x80008000, .flags = 0x0303302e, .r1 = 0x80000000},
    // R0.H = R1.L << 1 (S);
    Test{.offset = 0x60, .size = 4, .result = 0x7fffab84, .flags = 0x0303302c, .r1 = 0x7fff},
    // R0 = (R0 + R1) << 1;
    Test{.offset = 0x64, .size = 2, .result = 14, .flags = 0x00033024, .r1 = 4, .initial_r0 = 3},
    Test{.offset = 0x64,
         .size = 2,
         .result = 0,
         .flags = 0x03032029,
         .r1 = 1,
         .astat = 0x00032020,
         .initial_r0 = 0x7fffffff},
    // R0 = (R0 + R1) << 2;
    Test{.offset = 0x66,
         .size = 2,
         .result = 0x80000000,
         .flags = 0x0303202a,
         .r1 = 0,
         .astat = 0x00032020,
         .initial_r0 = 0x20000000},
    Test{.offset = 0x66,
         .size = 2,
         .result = 0,
         .flags = 0x02032021,
         .r1 = 1,
         .astat = 0x02032020,
         .initial_r0 = 0xffffffff},
    Test{.offset = 0x66,
         .size = 2,
         .result = 0,
         .flags = 0x00033025,
         .r1 = 0xfffffffc,
         .astat = 0x00033024,
         .initial_r0 = 4},
    // Register shifts use the full magnitude. Large logical shifts still set AZ.
    Test{.offset = 0x68, .size = 2, .result = 0xff8000ab, .flags = 0x00033026, .r1 = 8},
    Test{.offset = 0x68, .size = 2, .result = 0xffffffff, .flags = 0x00033026, .r1 = 32},
    Test{.offset = 0x68,
         .size = 2,
         .result = 0,
         .flags = 0x00033025,
         .r1 = 0xffffffff,
         .initial_r0 = 1},
    Test{.offset = 0x6a, .size = 2, .result = 0x008000ab, .flags = 0x00033024, .r1 = 8},
    Test{.offset = 0x6a, .size = 2, .result = 1, .flags = 0x00033024, .r1 = 31},
    Test{.offset = 0x6a, .size = 2, .result = 0, .flags = 0x00033025, .r1 = 32},
    Test{.offset = 0x6a,
         .size = 2,
         .result = 0,
         .flags = 0x02033025,
         .r1 = 0x10000,
         .astat = 0x0303302f},
    Test{.offset = 0x6c, .size = 2, .result = r0, .flags = 0x00033026, .r1 = 0},
    Test{.offset = 0x6c, .size = 2, .result = 0x00ab8400, .flags = 0x00033024, .r1 = 8},
    Test{.offset = 0x6c, .size = 2, .result = 0, .flags = 0x00033025, .r1 = 32},
    Test{.offset = 0x6c, .size = 2, .result = 0, .flags = 0x00033025, .r1 = 0x10000},
    Test{.offset = 0x6e, .size = 2, .result = 64, .flags = 0x00033024, .initial_r0 = 4},
    // R0 = ABS R1;
    Test{.offset = 0x70, .size = 4, .result = 0x0edc547f, .flags = 0x00033024},
    Test{.offset = 0x70, .size = 4, .result = 0x7fffffff, .flags = 0x0303302c, .r1 = 0x80000000},
    Test{.offset = 0x70, .size = 4, .result = 0, .flags = 0x00033025, .r1 = 0},
    Test{.offset = 0x70, .size = 4, .result = 1, .flags = 0x02033024, .r1 = 1, .astat = 0x0303302f},
    // R0.L = ONES R1;
    Test{.offset = 0x74, .size = 4, .result = 0x80000000, .flags = 0x0103302f, .r1 = 0},
    Test{.offset = 0x74, .size = 4, .result = 0x80000020, .flags = 0x0103302f, .r1 = 0xffffffff},
    Test{.offset = 0x74, .size = 4, .result = 0x80000002, .flags = 0x0103302f, .r1 = 0x00010001},
    // Signed MIN and MAX clear V and retain sticky overflow, carry, and CC.
    Test{.offset = 0x78, .size = 4, .result = r0, .flags = 0x00033026, .r1 = 1},
    Test{.offset = 0x78,
         .size = 4,
         .result = 0x80000000,
         .flags = 0x02033026,
         .r1 = 0x80000000,
         .astat = 0x0303302f},
    Test{.offset = 0x7c, .size = 4, .result = 0, .flags = 0x02033025, .r1 = 0, .astat = 0x0303302f},
    Test{.offset = 0x7c, .size = 4, .result = 0x7fffffff, .flags = 0x00033024, .r1 = 0x7fffffff},
    // Fractional truncation preserves NZ and replaces only the selected halves.
    Test{.offset = 0x80,
         .size = 4,
         .result = 0x40002000,
         .flags = 0x00033027,
         .r1 = 0x4000,
         .initial_r0 = 0x40004000},
    Test{.offset = 0x80,
         .size = 4,
         .result = 0x45677fff,
         .flags = 0x0303302f,
         .r1 = 0x8000,
         .initial_r0 = 0x45678000},
    Test{.offset = 0x80,
         .size = 4,
         .result = 0x4567ffff,
         .flags = 0x02033027,
         .r1 = 0xffff,
         .astat = 0x0303302f,
         .initial_r0 = 0x45670001},
    Test{.offset = 0x84,
         .size = 4,
         .result = 0x7fff1234,
         .flags = 0x0303302f,
         .r1 = 0x8000,
         .initial_r0 = 0x80001234},
    Test{.offset = 0x88,
         .size = 4,
         .result = 0xc000c000,
         .flags = 0x00033027,
         .r1 = 0x80004000,
         .initial_r0 = 0x80004000},
    Test{.offset = 0x88,
         .size = 4,
         .result = 0x7fff2000,
         .flags = 0x0303302f,
         .r1 = 0x80004000,
         .initial_r0 = 0x40008000},
    // Default fractional products saturate at the selected result width.
    Test{.offset = 0x8c,
         .size = 4,
         .result = 0x20000000,
         .flags = 0x00033027,
         .r1 = 0x4000,
         .initial_r0 = 0x4000},
    Test{.offset = 0x8c,
         .size = 4,
         .result = 0xc0000000,
         .flags = 0x02033027,
         .r1 = 0x4000,
         .astat = 0x0303302f,
         .initial_r0 = 0x8000},
    Test{.offset = 0x8c,
         .size = 4,
         .result = 0x7fffffff,
         .flags = 0x0303302f,
         .r1 = 0x8000,
         .initial_r0 = 0x8000},
    Test{.offset = 0x90,
         .size = 4,
         .result = 0x7fffffff,
         .flags = 0x0303302f,
         .r1 = 0x80004000,
         .initial_r0 = 0x40008000,
         .second_result = 0x20000000},
    Test{.offset = 0x94,
         .size = 4,
         .result = 0x45670000,
         .flags = 0x02033027,
         .r1 = 0xffff,
         .astat = 0x0303302f,
         .initial_r0 = 0x45670001},
    // PACK preserves flags, and DSP32 negate only sets overflow for saturation.
    Test{.offset = 0x98, .size = 4, .result = 0x8000f123, .flags = 0x0103302f},
    Test{.offset = 0x9c, .size = 4, .result = 0xab818000, .flags = 0x0103302f},
    Test{.offset = 0xa0, .size = 4, .result = 0xffff8001, .flags = 0x0103302e, .r1 = 0x7fff},
    Test{.offset = 0xa0,
         .size = 4,
         .result = 0x80000000,
         .flags = 0x00033026,
         .r1 = 0x80000000,
         .astat = 0x00033024},
    Test{.offset = 0xa4,
         .size = 4,
         .result = 0x7fffffff,
         .flags = 0x0303302c,
         .r1 = 0x80000000,
         .astat = 0x00033024},
    // DSP32 word shifts interpret the low six bits of the count register as signed.
    Test{.offset = 0xa8,
         .size = 4,
         .result = 0x89abcdef,
         .flags = 0x0303302e,
         .r2 = 0x10004,
         .initial_r0 = 0x89abcdef,
         .second_result = 0x9abcdef0},
    Test{.offset = 0xac,
         .size = 4,
         .result = 0x0f123ab8,
         .flags = 0x00033024,
         .initial_r0 = 0xfeedfffc},
    Test{.offset = 0xac, .size = 4, .result = 0, .flags = 0x00033025, .initial_r0 = 0x20},
    Test{.offset = 0xac,
         .size = 4,
         .result = 0x80000000,
         .flags = 0x0303302e,
         .r1 = 1,
         .initial_r0 = 31},
    Test{.offset = 0xac,
         .size = 4,
         .result = 0,
         .flags = 0x00033025,
         .r1 = 0,
         .initial_r0 = 0x12340040},
    Test{.offset = 0xb0, .size = 4, .result = 0xffffffff, .flags = 0x00033026, .r2 = 0x20},
    Test{.offset = 0xb0,
         .size = 4,
         .result = 0x40000000,
         .flags = 0x0303302c,
         .r1 = 0xa0000000,
         .r2 = 1},
    Test{.offset = 0xb0,
         .size = 4,
         .result = 0xffffffe0,
         .flags = 0x00033026,
         .r1 = 0xfffffffe,
         .r2 = 4},
    Test{.offset = 0xb4,
         .size = 4,
         .result = 0x7fffffff,
         .flags = 0x0303302c,
         .r1 = 0x40000000,
         .r2 = 1},
    Test{.offset = 0xb4,
         .size = 4,
         .result = 0x80000000,
         .flags = 0x0303302e,
         .r1 = 0xa0000000,
         .r2 = 1},
    Test{.offset = 0xb4,
         .size = 4,
         .result = 0xffffffe0,
         .flags = 0x00033026,
         .r1 = 0xfffffffe,
         .r2 = 4},
    Test{.offset = 0xb4,
         .size = 4,
         .result = 0xc0000000,
         .flags = 0x00033026,
         .r1 = 0x80000000,
         .r2 = 0x3f},
    // A rotate updates only CC, including when a zero count leaves CC intact.
    Test{.offset = 0xb8, .size = 4, .result = 0x80000001, .flags = 0x0103300f, .r1 = 2, .r2 = 0x3f},
    Test{.offset = 0xb8,
         .size = 4,
         .result = 0,
         .flags = 0x0103302f,
         .r1 = 0x80000000,
         .r2 = 0x20,
         .astat = 0x0103300f},
    Test{.offset = 0xb8, .size = 4, .result = 0xf123ab81, .flags = 0x0103302f, .r2 = 0x10040},
    // DIVS initializes AQ from the signs of the dividend and low half of the divisor.
    Test{.offset = 0xbc,
         .size = 2,
         .result = 0x0002468a,
         .flags = 0x0000302f,
         .r1 = 0xa5a50003,
         .astat = 0x0000306f,
         .initial_r0 = 0x00012345},
    Test{.offset = 0xbc,
         .size = 2,
         .result = 0xfffc2469,
         .flags = 0x0000306f,
         .r1 = 0xabcd0003,
         .astat = 0x0000302f,
         .initial_r0 = 0xfffe1234},
    // DIVQ subtracts or adds according to the old AQ and preserves the other flags.
    Test{.offset = 0xbe,
         .size = 2,
         .result = 0x000a2469,
         .flags = 0x0000302f,
         .r1 = 0x12340003,
         .astat = 0x0000302f,
         .initial_r0 = 0x00081234},
    Test{.offset = 0xbe,
         .size = 2,
         .result = 0x00022469,
         .flags = 0x0000302f,
         .r1 = 0x12340003,
         .astat = 0x0000306f,
         .initial_r0 = 0xfffe1234},
    Test{.offset = 0xbe,
         .size = 2,
         .result = 0x0009fffe,
         .flags = 0x0000306f,
         .r1 = 0x5678fffd,
         .astat = 0x0000302f,
         .initial_r0 = 0x0001ffff},
    Test{.offset = 0xc0,
         .size = 2,
         .result = 0x24690001,
         .flags = 0x0000302f,
         .astat = 0x0000306f,
         .initial_r0 = 0x12348000},
    Test{.offset = 0xc2,
         .size = 36,
         .result = 44100 / 257,
         .flags = 0x00002020,
         .r1 = 257,
         .astat = 0x0000302f,
         .initial_r0 = 44100},
    // The FU fullword pair reads both sources before writing either aliased destination.
    Test{.offset = 0xe6,
         .size = 4,
         .result = 0xfffe0001,
         .flags = 0x02003067,
         .r1 = 0,
         .r2 = 0xff80ffff,
         .astat = 0x0300306f,
         .initial_r0 = 0xffff,
         .second_result = 0xff7f0080},
    Test{.offset = 0xea,
         .size = 4,
         .result = 0xfffe0001,
         .flags = 0x00003067,
         .r1 = 0x0001ffff,
         .r2 = 0x4567ffff,
         .astat = 0x0100306f},
    Test{.offset = 0xee,
         .size = 4,
         .result = 0xc001cafe,
         .flags = 0x02003067,
         .r1 = 0xfffe1234,
         .r2 = 0x8877ffff,
         .astat = 0x0200306f,
         .initial_r0 = 0xc001cafe,
         .second_result = 0xfffd0002},
    Test{.offset = 0xf2,
         .size = 4,
         .result = 0x9876fffe,
         .flags = 0x00003067,
         .r1 = 0xffff,
         .r2 = 0xffff,
         .astat = 0x0100306f,
         .initial_r0 = 0x98761234},
    Test{.offset = 0xf6,
         .size = 4,
         .result = 0x00020000,
         .flags = 0x00003067,
         .r1 = 0x00030001,
         .r2 = 0x8000,
         .astat = 0x0000306f},
    // BF53x RND_MOD rounds both halfword ties up. GNU uses ties-to-even here.
    Test{.offset = 0xf6,
         .size = 4,
         .result = 0x00020001,
         .flags = 0x00003167,
         .r1 = 0x00030001,
         .r2 = 0x8000,
         .astat = 0x0000316f},
    // Deposits use at most sixteen foreground bits and discard bits above the word.
    Test{.offset = 0xfa,
         .size = 4,
         .result = 0xdeadba3f,
         .flags = 0x02002062,
         .r1 = 0x01230407,
         .astat = 0x0300306f,
         .initial_r0 = 0xdeadbeef},
    Test{.offset = 0xfa,
         .size = 4,
         .result = 0xf2345678,
         .flags = 0x00002062,
         .r1 = 0xffff1c08,
         .astat = 0x0000306f,
         .initial_r0 = 0x12345678},
    Test{.offset = 0xfa,
         .size = 4,
         .result = 0x1234aaaa,
         .flags = 0x00002060,
         .r1 = 0xaaaa001f,
         .astat = 0x0000306f,
         .initial_r0 = 0x12345678},
    Test{.offset = 0xfa,
         .size = 4,
         .result = 0x12345678,
         .flags = 0x00002060,
         .r1 = 0xffff1f00,
         .astat = 0x0000306f,
         .initial_r0 = 0x12345678},
    Test{.offset = 0xfe,
         .size = 4,
         .result = 0xffffff88,
         .flags = 0x02002062,
         .r1 = 0x00080404,
         .astat = 0x0300306f,
         .initial_r0 = 0x12345678},
    Test{.offset = 0xfe,
         .size = 4,
         .result = 0x0000007f,
         .flags = 0x00002060,
         .r1 = 0x00070404,
         .astat = 0x0000306f,
         .initial_r0 = 0xffffffff},
    // The BF53x manual specifies extension from the preserved bits when width is zero.
    Test{.offset = 0xfe,
         .size = 4,
         .result = 0xffff8123,
         .flags = 0x00002062,
         .r1 = 0x12341000,
         .astat = 0x0000306f,
         .initial_r0 = 0x00008123},
    Test{.offset = 0xfe,
         .size = 4,
         .result = 0,
         .flags = 0x00002061,
         .r1 = 0xffff0000,
         .astat = 0x0000306f,
         .initial_r0 = 0x12345678},
    Test{.offset = 0x102,
         .size = 4,
         .result = 0xdb,
         .flags = 0x02002060,
         .r1 = 0xffff0c08,
         .astat = 0x0300306f,
         .initial_r0 = 0xdeadbeef},
    Test{.offset = 0x106,
         .size = 4,
         .result = 0xfffffffd,
         .flags = 0x00002062,
         .r1 = 0xffff1c04,
         .astat = 0x0000306f,
         .initial_r0 = 0xdeadbeef},
    Test{.offset = 0x106,
         .size = 4,
         .result = 0xf,
         .flags = 0x00002060,
         .r1 = 0xffff1c08,
         .astat = 0x0000306f,
         .initial_r0 = 0xf2345678},
    // Signed integer products have no fractional scaling. Halfword destinations saturate.
    Test{.offset = 0x10a,
         .size = 4,
         .result = 0xfffffffe,
         .flags = 0x00003027,
         .r1 = 0xfffffffe,
         .r2 = 0x00030001,
         .astat = 0x0100302f},
    Test{.offset = 0x10e,
         .size = 4,
         .result = r0,
         .flags = 0x00003027,
         .r1 = 0x80000000,
         .r2 = 0x80000000,
         .astat = 0x0100302f,
         .second_result = 0x40000000},
    Test{.offset = 0x112,
         .size = 4,
         .result = 0xaabb7fff,
         .flags = 0x0300302f,
         .r1 = 0x80000000,
         .r2 = 0x80000000,
         .astat = 0x0100302f,
         .initial_r0 = 0xaabbccdd},
    Test{.offset = 0x116,
         .size = 4,
         .result = 0x8000ccdd,
         .flags = 0x0300302f,
         .r1 = 0x8000,
         .r2 = 2,
         .astat = 0x0100302f,
         .initial_r0 = 0xaabbccdd},
    Test{.offset = 0x11a,
         .size = 4,
         .result = r0,
         .flags = 0x00003027,
         .r1 = 0x80000000,
         .r2 = 0xffff0000,
         .astat = 0x0100302f,
         .second_result = 0x80008000},
};

std::uint32_t &reg(State &state, Register name) noexcept {
  return state.registers.values[static_cast<std::size_t>(name)];
}

bool check(const Test &test) {
  auto block = blackfin::PreparedBlock::prepare(
      entry, std::as_bytes(std::span(code)).subspan(test.offset, test.size));
  if (!block) { return false; }
  State state{.registers = {.pc = entry}};
  reg(state, Register::r0) = test.initial_r0;
  reg(state, Register::r1) = test.r1;
  reg(state, Register::r2) = test.r2;
  reg(state, Register::p0) = p0;
  reg(state, Register::p1) = p1;
  reg(state, Register::astat) = test.astat;
  const auto stop = block->run(state, {});
  const auto result = reg(state, test.pointer ? Register::p0 : Register::r0);
  const auto flags = reg(state, Register::astat);
  if (stop != Stop::completed || state.registers.pc != entry + test.size || result != test.result ||
      flags != test.flags ||
      (test.second_result && reg(state, Register::r1) != *test.second_result)) {
    std::cerr << std::hex << "ALU instruction at fixture offset 0x" << test.offset
              << " returned value 0x" << result << " and ASTAT 0x" << flags << " (expected 0x"
              << test.result << " and 0x" << test.flags << ")\n";
    return false;
  }
  return true;
}

}

int main() try {
  for (const auto &test : tests) {
    if (!check(test)) { return EXIT_FAILURE; }
  }
  return EXIT_SUCCESS;
} catch (...) { return EXIT_FAILURE; }
