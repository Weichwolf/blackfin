// SPDX-License-Identifier: GPL-3.0-only
.text
fixture:
  nop;
  rts;
  R4 = -1;
  R7 = 63;
  P5 = -64;
  SP = 0;
  FP = 63;
  R2 = -32768 (X);
  P3 = 0xff80 (Z);
  I2.L = 0x1234;
  L1.H = 0xabcd;
  M3.H = 0xfe01;
  B1.L = 0x8080;
