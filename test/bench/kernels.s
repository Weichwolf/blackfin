/* SPDX-License-Identifier: GPL-3.0-only */
/* Assemble with GNU as -mcpu=bf531. Each kernel starts at guest 0x1000. */

/* R0 = nearest-even Q1.15, R3 = 0x3fff, clobbers R1. */
.macro round_q15
  R1 = R0;
  R1 >>>= 15;
  R1 <<= 31;
  R1 >>= 31;
  R0 = R0 + R3;
  R0 = R0 + R1;
  R0 >>>= 15;
.endm

.macro saturate_q15
  R0 = MAX(R0, R5);
  R0 = MIN(R0, R6);
.endm

/* K1/K6: P0 = current sample, P1 = taps, P2 = output, P3 = sample count. */
.section .k1,"ax"
  R7 = 0;
  P5.L = 0x2028;
  P5.H = 0xffe0;
  R0 = 0x1800 (Z);
  [P5] = R0;
  R0 = 0x400 (Z);
  STI R0;
  P5.L = 0x1030;
  P5.H = 0;
  RETI = P5;
  RTI;
.org 0x30
  P4 = 64;
  R3 = 0x3fff (Z);
  R4 = P1;
  LSETUP (.Lfir_sample, .Lfir_write) LC1 = P3;
.Lfir_sample:
  A0 = 0;
  P5 = P0;
  P1 = R4;
  LSETUP (.Lfir_tap, .Lfir_mac) LC0 = P4;
.Lfir_tap:
  R0 = [P5--];
  R1 = [P1++];
.Lfir_mac:
  A0 += R0.L * R1.L (IS);
  R0 = A0.W;
  round_q15;
  P0 += 4;
.Lfir_write:
  [P2++] = R0;
  IDLE;

/* K6 IVG10 at guest 0x1800. */
.section .irq,"ax"
  [--SP] = ASTAT;
  R7 += 1;
  ASTAT = [SP++];
  RTI;

/* K2: P0 = input, P1 = b0/b1/a1/b2/a2, P2 = output, P3 = samples,
 * P4 = four adjacent pairs of delay values. */
.section .k2,"ax"
  R0 = P1;
  I0 = R0;
  R0 = P4;
  I1 = R0;
  P5 = 4;
  R3 = 0x3fff (Z);
  R5 = -32768 (X);
  R6 = 32767 (Z);
  LSETUP (.Lbiquad_sample, .Lbiquad_write) LC1 = P3;
.Lbiquad_sample:
  R7 = [P0++];
  R0 = I0;
  P1 = R0;
  R0 = I1;
  P4 = R0;
  LSETUP (.Lbiquad_stage, .Lbiquad_advance) LC0 = P5;
.Lbiquad_stage:
  R0 = [P4];
  R0 <<= 15;
  R1 = [P1++];
  A0 = R7.L * R1.L (IS);
  R1 = A0.W;
  R0 = R0 + R1;
  round_q15;
  saturate_q15;
  R4 = R0;

  R0 = [P4 + 4];
  R0 <<= 15;
  R1 = [P1++];
  R2 = [P1++];
  A0 = R7.L * R1.L (IS);
  A0 -= R4.L * R2.L (IS);
  R1 = A0.W;
  R0 = R0 + R1;
  round_q15;
  saturate_q15;
  [P4] = R0;

  R1 = [P1++];
  R2 = [P1++];
  A0 = R7.L * R1.L (IS);
  R0 = (A0 -= R4.L * R2.L) (IS);
  round_q15;
  saturate_q15;
  [P4 + 4] = R0;
  R7 = R4;
.Lbiquad_advance:
  P4 += 8;
.Lbiquad_write:
  [P2++] = R7;
  IDLE;

/* K3: P0 = packed complex input, P1 = bit-reversed destinations,
 * P2 = butterfly addresses and coefficients, P3 = transforms,
 * I0 = archive of each complete result, I1 = workspace base. */
.section .k3,"ax"
  LSETUP (.Lfft_start, .Lfft_finish) LC1 = P3;
.Lfft_start:
  P4 = P0;
  P5 = P1;
  FP.L = 256;
  FP.H = 0;
  LSETUP (.Lfft_permute, .Lfft_write) LC0 = FP;
.Lfft_permute:
  R0 = [P4++];
  FP = [P5++];
.Lfft_write:
  [FP] = R0;

  P4 = P2;
  P5.L = 1024;
  P5.H = 0;
  R5 = 16384 (Z);
  LSETUP (.Lfft_butterfly, .Lfft_lower) LC0 = P5;
.Lfft_butterfly:
  P5 = [P4++];
  FP = [P4++];
  R2 = [P4++];
  R0 = [P5];
  R1 = [FP];
  A0 = R1.L * R2.L (IS);
  R6 = (A0 -= R1.H * R2.H) (IS);
  A0 = R1.L * R2.H (IS);
  A0 += R1.H * R2.L (IS);
  R7 = A0.W;
  R6 = R6 + R5;
  R7 = R7 + R5;
  R6 >>>= 15;
  R7 >>>= 15;
  R3 = R0.L (X);
  R4 = R0;
  R4 >>>= 16;

  R0 = R3 + R6;
  R1 = R4 + R7;
  R0 >>>= 1;
  R1 >>>= 1;
  R0 = PACK(R1.L, R0.L);
  [P5] = R0;
  R0 = R3 - R6;
  R1 = R4 - R7;
  R0 >>>= 1;
  R1 >>>= 1;
  R0 = PACK(R1.L, R0.L);
.Lfft_lower:
  [FP] = R0;
  R0 = I1;
  P4 = R0;
  P5.L = 256;
  P5.H = 0;
  LSETUP (.Lfft_save, .Lfft_store) LC0 = P5;
.Lfft_save:
  R0 = [P4++];
.Lfft_store:
  [I0++] = R0;
.Lfft_finish:
  NOP;
  IDLE;

/* K4: P1 = handler table, P3 = transitions, R0/R1 = state/checksum. */
.section .k4,"ax"
  LSETUP (.Lcontrol_step, .Lcontrol_done) LC0 = P3;
.Lcontrol_step:
  P0 = R0;
  P0 = P1 + (P0 << 2);
  P0 = [P0];
  CALL (P0);
.Lcontrol_done:
  NOP;
  IDLE;
.org 0x40
.macro handler number
  R2 = \number;
  JUMP.S .Lcontrol_handler;
.endm
  handler 0;
  handler 1;
  handler 2;
  handler 3;
  handler 4;
  handler 5;
  handler 6;
  handler 7;
.Lcontrol_handler:
  [--SP] = RETS;
  R1 = R1 + R0;
  R3 = R0;
  R3 += 1;
  R1 = R1 ^ R3;
  R0 += 3;
  R3 = 7;
  R0 = R0 & R3;
  CALL .Lcontrol_common;
  RETS = [SP++];
  RTS;
.Lcontrol_common:
  R3 = R0;
  R4 = R0;
  R3 >>= 1;
  R4 <<= 31;
  R3 = R3 | R4;
  R1 = R1 ^ R3;
  R1 += 3;
  RTS;

/* K5: P0 = source, P1 = destination, P2 = words, P3 = passes. */
.section .k5,"ax"
  R1 = 0;
  R4 = P0;
  R5 = P1;
  LSETUP (.Lcopy_pass, .Lcopy_end) LC1 = P3;
.Lcopy_pass:
  P0 = R4;
  P1 = R5;
  LSETUP (.Lcopy_word, .Lcopy_checksum) LC0 = P2;
.Lcopy_word:
  R0 = [P0++];
  [P1++] = R0;
.Lcopy_checksum:
  R1 = R1 + R0;
.Lcopy_end:
  NOP;
  IDLE;
