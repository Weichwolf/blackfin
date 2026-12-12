// SPDX-License-Identifier: GPL-3.0-only
.text
  P0.L = 0x0400;
  P0.H = 0x003f;
  R6 = 0;
  ASTAT = R6;
  R7 = -1;
  A0.X = R7.L;
  A0 = 0 || R6 = [P0] || NOP;
  R0 = 0xffff (Z);
  R2 = 0x0190 (Z);
  R1 = -16;
  A0.W = R1;
  R0 = (A0 += R0.L * R2.L) (FU);
  R3 = A0.W;
  R4 = A0.X;
  R5 = ASTAT;
after_overflow:
  A0 = 0;
  R0 = 1;
  A0.W = R0;
  R0 = (A0 += R0.L * R2.L) (FU);
  R3 = A0.W;
  R4 = A0.X;
  R5 = ASTAT;
fixture_end:

.section .text.dual,"ax",@progbits
  R1 = (A1 = R0.H * R1.H), R0 = (A0 = R0.L * R1.L) (FU);
  A1 += R0.L * R1.L, A0 -= R0.L * R1.L (FU);

.section .text.round,"ax",@progbits
  R2.H = (A1 += R0.H * R1.H), R2.L = (A0 += R0.L * R1.L) (FU);

.section .text.parts,"ax",@progbits
  A1 = A0 = 0;
  A1 = R0;
  A0.L = R0.L;
  A0.H = R1.H;
  A0.X = R0.L;
  R2 = A0.X;
  R3 = A1.X;
  R4 = A0.W;
  R5 = A1.W;
  R0.L = A0.X;
  A1.X = R1.L;
  R1.L = A1.X;

.section .text.saturate,"ax",@progbits
  A1 += R0.H * R1.H, A0 -= R0.L * R1.L (FU);

.section .text.bundle,"ax",@progbits
  R0 = (A0 += R2.L * R3.L) (FU) || [P0] = R0 || NOP;

.section .text.mixed,"ax",@progbits
  A1 = R0.H * R0.L (M), A0 = R0.H * R0.H;
  A1 += R0.H * R0.L (M);
  A1 = A1 >>> 15;
  R1 = (A0 += A1);
  A1 = A1 >> 16;
  A0 = A0 << 30;
  R2 = (A0 += A1);
  R0 = (A0 = R1.L * R2.L);
  R2.L = A0;

.section .text.add-only,"ax"
  A0 += A1;

.section .text.signbits,"ax"
  R2.L = SIGNBITS R0;
  R3.L = SIGNBITS R1.L;
  R4.L = SIGNBITS R1.H;
  R5.L = SIGNBITS A0;
  R6.L = SIGNBITS A1;
  R0.L = SIGNBITS R1 || R1 = [P0] || NOP;

.section .text.integer-mac,"ax"
  R0 = (A0 += R2.L * R1.L) (IS);
  A1 = R1.H * R2.H (M), A0 = R1.L * R2.L (IS);
  R3.H = (A1 += R1.H * R2.H) (IS);

.section .text.unsigned-integer-mac,"ax"
  R0 = (A0 += R2.H * R2.H) (IU);
  R0 = (A0 -= R1.H * R2.H) (IU);
  R1 = (A1 += R1.H * R2.H) (M, IU);
  R0.L = (A0 = R1.L * R2.L) (IU);

.section .text.unsigned-truncated,"ax"
  R0.H = R0.H * R1.H, R0.L = R0.L * R1.L (TFU) || P0 = [FP - 0x2c] || NOP;
  R2.H = R3.L * R4.L (M, TFU);
  R5.L = (A0 += R3.L * R4.L) (TFU);
  R5.H = (A1 += R3.H * R4.H) (M, TFU);

.section .text.moves,"ax",@progbits
  A0.X = R0;
  R1 = A0.X;
  A1.W = R1;
  R2 = A1.W;
  ASTAT = R3;
  R4 = ASTAT;
  RETS = R5;
  RTS;
