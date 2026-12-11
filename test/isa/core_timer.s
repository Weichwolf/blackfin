// SPDX-License-Identifier: GPL-3.0-only
.text
  P0.L = 0x3000;
  P0.H = 0xffe0;
  R0 = [P0 + 0xc];
  R1 = 15;
  [P0 + 0xc] = R1;
  R2 = [P0 + 4];
  R1 = 8;
  [P0 + 4] = R1;
  R1 = 3;
  [P0 + 0xc] = R1;
  R1 = 0x101 (Z);
  [P0 + 8] = R1;
  R1 = 7;
  [P0] = R1;
  R3 = [P0 + 0xc];
  R1 = 99 (Z);
  [P0 + 4] = R1;
  [P0 + 0xc] = R1;
  R4 = [P0 + 4];
  R5 = [P0];
  R6 = [P0 + 0xc];
  R1 = 5;
  [P0] = R1;
  R7 = [P0];

.section .text.interrupt,"ax",@progbits
  P0.L = 0x3000;
  P0.H = 0xffe0;
  P1.L = 0x2018;
  P1.H = 0xffe0;
  R0 = 0x1180 (Z);
  [P1] = R0;
  R1 = 0x40 (Z);
  STI R1;
  R1 = 10;
  [P0 + 0xc] = R1;
  P2.L = 0x1130;
  P2.H = 0;
  RETI = P2;
  R1 = 3;
  [P0] = R1;
  RTI;
.org 0x30
  R6 += 1;
  R6 += 1;
  R6 += 1;
.ifdef direct_branch_at_expiry
  JUMP.S .Lcontinued;
.else
  R6 += 1;
.endif
.Lcontinued:
  R6 += 1;
  R6 += 1;
  JUMP.S .Lfinished;
.org 0x80
  R7 = R6;
  R2 = [P0 + 0xc];
  R3 = [P0];
  R4 = RETI;
  RTI;
.Lfinished:
  NOP;

.section .text.user_read,"ax",@progbits
  R0 = [P0 + 0xc];
