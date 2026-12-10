// SPDX-License-Identifier: GPL-3.0-only
.text
  R0 = B[P0++] (X);
  R1 = W[P0++] (Z);
  R2 = W[P0 - 2] (X);
  R3 = [P0 + 4];
  R4 = [FP - 8];
  P1 = [P0 + 0];
  B[P1] = R1;
  W[P1 + 2] = R2;
  [P1 + 4] = P0;
  CC = R0 == R2;
  IF CC JUMP .Lbad (BP);
  CC = R0 < 0;
  IF !CC JUMP .Lbad;
  R0 += -1;
  P2 = P1 + (P2 << 2);
  JUMP.S .Lend;
.Lbad:
  R0 = 0;
.Lend:
  SSYNC;
  IDLE;
  R0 = 0;

.section .frames,"ax"
  LINK 12;
  [--SP] = (R7:6, P5:4);
  R6 = 0;
  P4 = 0;
  (R7:6, P5:4) = [SP++];
  UNLINK;

.section .pmod,"ax"
  [P0 ++ P5] = R0;
  W[P0 ++ P2] = R1.H;
  R2.L = W[P0 ++ P1];
  R3.H = W[P0 ++ P1];
  R4 = W[P0 ++ P2] (Z);
  R5 = W[P0 ++ P0] (X);
  R6 = [P0 ++ P2];
  W[P0 ++ P0] = R7.L;
