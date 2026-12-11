/* SPDX-License-Identifier: GPL-3.0-only */
/* Assemble with GNU as -mcpu=bf531, then objcopy -O binary -j .text. */
.text
  R2 = [I1++];
  MNOP || [P0++] = R2 || R2 = [I1++];
  R3.H = W[I1--];
  W[I1--] = R3.H;
  R4.L = W[I1--];
  R5 = [I2++M3];
  [I2++M3] = R5;

.section .text.advance,"ax"
  I1 += M0;
  I1 += M1;

.section .text.reverse,"ax"
.rept 8
  P4 += P0 (BREV);
  I1 += M2 (BREV);
.endr
  I1 = P5;
  MNOP || I1 += M2 (BREV) || R2 = [I1];

.section .text.signed_steps,"ax"
  I1 -= M0;
  I1 += 2;
  I1 -= 2;
  I1 -= 4;
  I1 += 4;
  I1 -= M1;
  I2 -= M0;
  I2 += 4;
  MNOP || I1 -= 2 || R2 = [I1];
