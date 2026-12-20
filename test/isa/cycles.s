/* SPDX-License-Identifier: GPL-3.0-only */
/* Assemble with GNU as -mcpu=bf531, then objcopy -O binary -j .text. */
.text
  R0 = 0x30;
  R1 = 9;
  CYCLES2 = R1;
  R1.L = 0xfffe;
  R1.H = 0xffff;
  CYCLES = R1;
  R2 = CYCLES2;
  R3 = CYCLES;
  R4 = CYCLES2;
  R5 = 0x32;
  SYSCFG = R5;
  R5 = CYCLES;
  R6 = CYCLES2;
  R7 = CYCLES;
  SYSCFG = R0;
  R0 = CYCLES2;
  R1 = CYCLES;

.section .text.timing,"ax",@progbits
  R1 = 0x32;
  SYSCFG = R1;
  CC = R1;
  IF CC JUMP .Ltaken;
  NOP;
.Ltaken:
  IF !CC JUMP .Ldone (BP);
  R0 *= R1;
.Ldone:
  R2 = CYCLES;

.section .text.guarded_call,"ax",@progbits
  CC = R0 == 0;
  IF CC JUMP .Ljoin;
  CALL (P0);
.Ljoin:
  R1 += 3;
  JUMP (P1);

.section .text.far_target,"ax",@progbits
  CC = R0 == 0;
  IF CC JUMP .Lfar_join;
  CALL (P0);
  NOP;
  JUMP (P1);
.Lfar_join:
  R1 += 3;
  JUMP (P1);

.section .text.overlapping_target,"ax",@progbits
  CC = R0 == 0;
  IF CC JUMP .Loverlap;
  CALL (P0);
  .short 0xe108; /* First halfword of P0.L = 0x6419. */
.Loverlap:
  R1 += 3;
  JUMP (P1);

.section .text.guarded_conditional,"ax",@progbits
  .rept 9
  R4 += 1;
  .endr
  R0 += 1;
  CC = R0 == 2;
  IF CC JUMP .Lconditional_taken;
  R1 += 2;
  R3 += 1;
.Lconditional_taken:
  R2 += 4;
  R2 += 1;
  R1 += 3;

.section .text.guarded_direct,"ax",@progbits
  R0 += 1;
  [P0] = R0;
  CALL .Ldirect_target;
  R1 += 2;
  R3 += 1;
  JUMP.S .Ldirect_exit;
.Ldirect_target:
  R2 += 4;
  RTS;
.Ldirect_exit:
  NOP;

.section .text.register_run,"ax",@progbits
  R0 += 1;
  R1 += 3;
  R2 += 1;
  R0 += 2;
  .rept 9
  R3 += 1;
  .endr
  R4.L = R0.L * R1.L (IS);
  R5.L = R0.L * R1.L (IS);

.section .text.guarded_dsp,"ax",@progbits
  R0 += 1;
  R1 = PACK(R0.L, R0.L);
  R2 = R1 +|+ R1;
  R3 = R2 +|+ R1;

.section .text.loop_edge,"ax",@progbits
  LSETUP (.Ledge_top, .Ledge_bottom) LC0 = P1;
.Ledge_top:
  R0 += 1;
  R1 += 2;
.Ledge_bottom:
  [P0] = R1;

.section .text.loop_grant,"ax",@progbits
  LSETUP (.Lgrant_top, .Lgrant_bottom) LC0 = P0;
.Lgrant_top:
  R0 += 1;
  R1 = [P1++];
.Lgrant_bottom:
  R2 = R2 + R1;
  NOP;

.section .text.conditional_loop_grant,"ax",@progbits
  LSETUP (.Lconditional_top, .Lconditional_bottom) LC0 = P0;
.Lconditional_top:
  R0 += 1;
  R2 = CYCLES;
  R3 = CYCLES2;
  R1 = [P1++];
  CC = R0 == 3;
.Lconditional_bottom:
  IF CC JUMP .Lconditional_done;
  NOP;
.Lconditional_done:
  NOP;

.section .text.mac_reduction,"ax",@progbits
  LSETUP (.Lreduce_top, .Lreduce_bottom) LC0 = P2;
.Lreduce_top:
  R0 = [P0--];
  R1 = [P1++];
.Lreduce_bottom:
  A0 += R0.L * R1.H (IS);
  R2 = ASTAT;

.section .text.local_jump,"ax",@progbits
  JUMP.S .Lshort_join;
  R0 += 1;
.Lshort_join:
  R1 += 3;
  JUMP.S .Llong_join;
  R2.L = 0x1234;
.Llong_join:
  R3 += 1;
  JUMP (P1);

.section .text.indirect,"ax",@progbits
  P0 = R0;
  R1 += 1;
  CALL (P0);
  P0 = R0;
  R1 += 1;
  JUMP (PC + P0);
  R0 += 1;
  R1 += 1;
  RTS;
