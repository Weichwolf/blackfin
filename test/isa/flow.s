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

.section .text.pc_relative, "ax"
.global pc_relative_entry
pc_relative_entry:
  P0 = 8 (X);
  CALL (PC + P0);
  P1 = 10 (X);
  JUMP (PC + P1);
return_path:
  JUMP.S finish_relative;
subroutine_relative:
  R0 += 1;
  RTS;
  R0 = -1 (X);
target_relative:
  P2 = -10 (X);
  JUMP (PC + P2);
  R0 = -2 (X);
finish_relative:
  NOP;

.section .counted,"ax"
  LSETUP (.Ltop, .Lend) LC0;
.Ltop:
  R0 += 1;
  R1 += 1;
.Lend:
  R2 += 1;
  R3 += 1;

.section .short_guards,"ax"
  CC = R0 == 0;
  IF CC JUMP .Lsetup;
  R1 += 1;
.Lsetup:
  I0.L = 0x8000;
  I0.H = 0;
  NOP;
  M0 = R1;
  B0 = I0;
  L0 = R2;
  R3 = [I0++];
  R4 = I0;
  IDLE;
