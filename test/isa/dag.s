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
