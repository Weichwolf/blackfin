/* SPDX-License-Identifier: GPL-3.0-only */
/* Assemble with GNU as -mcpu=bf531, then objcopy -O binary -j .text. */
.text
  R0 = R1 + R2;
  R0 = R1 - R2;
  R0 = R1 & R2;
  R0 = R1 | R2;
  R0 = R1 ^ R2;
  R0 *= R1;
  R0 = R1.B (X);
  R0 = R1.B (Z);
  R0 = R1.L (X);
  R0 = R1.L (Z);
  R0 = -R1;
  R0 = ~R1;
  R0.H = R1.H + R2.L (NS);
  R0.L = R1.H + R2.L (S);
  R0.H = R1.L - R2.H (S);
  R0 = R1 << 8;
  R0 = R1 >> 8;
  R0 = R1 >>> 8;
  R0 <<= 8;
  R0 >>= 8;
  R0 >>>= 8;
  CC = BITTST (R0, 2);
  CC = !BITTST (R0, 2);
  BITTGL (R0, 2);
  BITCLR (R0, 2);
  P0 -= P1;
  P0 = P1 >> 2;
  P0 = (P0 + P1) << 2;
  IF CC P0 = R1;
  IF !CC R0 = P1;
  IF !CC R0 = P1;
  R0 = CC;
  CC = R1;
  CC = !CC;
