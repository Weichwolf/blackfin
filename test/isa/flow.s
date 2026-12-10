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
