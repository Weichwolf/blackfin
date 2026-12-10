// SPDX-License-Identifier: GPL-3.0-only
.text
_start:
  SP.L = 0x9800;
  SP.H = 0;
  P2.L = 0x9700;
  P2.H = 0;
  USP = P2;
  P1.L = 0x203c;
  P1.H = 0xffe0;
  P0.L = 0x1040;
  P0.H = 0;
  [P1] = P0;
  R0 = 1;
  R0 <<= 15;
  STI R0;
  RAISE 15;
  P0.L = 0x1048;
  RETI = P0;
  RTI;
.org 0x40
.Linterrupt:
  [--SP] = RETI;
  P3 = USP;
  P4 = SP;
  RTI;
.Ldone:
  JUMP.S .Ldone;

.section .flags,"ax"
  ASTAT = R1;
  R0 <<= 1;
  R2 = ASTAT;
  BITSET (R0, 31);
  R3 = ASTAT;

.section .raise,"ax"
  RAISE 15;

.section .push,"ax"
  [--SP] = RETI;

.section .pop,"ax"
  M3 = [SP++];
  L2 = [SP++];
  B1 = [SP++];
  I0 = [SP++];
  A0.X = [SP++];
  ASTAT = [SP++];
  LT1 = [SP++];
  RETI = [SP++];

.section .cli,"ax"
  CLI R7;

.section .external,"ax"
  P0.L = 0x2028;
  P0.H = 0xffe0;
  R0 = 0x1040 (Z);
  [P0] = R0;
  R0 = 0x400 (Z);
  STI R0;
  P0.L = 0x1030;
  P0.H = 0;
  RETI = P0;
  RTI;
.org 0x30
  IDLE;
  R0 += 1;
  JUMP.S .Lexternal_done;
.org 0x40
  R2 += 1;
  RTI;
.org 0x48
.Lexternal_done:
  NOP;
