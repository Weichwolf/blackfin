// SPDX-License-Identifier: GPL-3.0-only
.text
flow_fixture:
  P1 = 4;
  LSETUP (.Louter, .Lbottom) LC0 = P1 >> 1;
.Louter:
  P2 = 2;
  LSETUP (.Lbottom, .Lbottom) LC1 = P2;
.Lbottom:
  CALL .Lstore;
  JUMP.L .Ldone;
.Lstore:
  [P0++] = R0;
  RTS;
.Ldone:
  [P0--] = P0;
  [P0] = P2;

.section .loop_regs,"ax"
  LT0 = R0;
  R1 = LT0;
  LSETUP (.Lsingle, .Lsingle) LC0;
.Lsingle:
  [P0++] = R0;

.section .linked,"ax"
  R0 = 1;
  CC = R0 == 1;
  IF CC JUMP .Lmiddle (BP);
  R1 = 1;
  R2 = 2;
.Lmiddle:
  R3 = 3;
  R4 = 4;
  R5 = 5;
  IDLE;
