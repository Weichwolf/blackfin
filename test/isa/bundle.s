/* SPDX-License-Identifier: GPL-3.0-only */
/* Assemble with GNU as -mcpu=bf531, then objcopy -O binary -j .text. */
.text
  R0 = R1 + R2 (NS) || [P0++] = R2 || R3 = [I0];
  R4 = ROT R0 BY 1 || [P1] = R4 || R5 = [I1];
  MNOP || [P1] = R1 || R1 = [I0];
  R7 = R6 +|- R5 (S) || R4 = [P1] || NOP;
  R2 = ROT R7 BY -3;
  CC = AZ;
  R4.L = R3.H << 0 || [P0] = R4 || NOP;
  R4 = ABS R6 || [P0] = R4 || NOP;
  R4.L = ONES R6 || [P0] = R4 || NOP;
  R1 = DEPOSIT (R1, R4) || R4 = [P0] || NOP;
  R0 = R4.L * R1.L (IS) || R4 = [P0] || NOP;
  R0 = R1 +|+ R2, R1 = R1 -|- R2 || R2 = [P1] || NOP;
  R0 = ALIGN16(R1,R2) || R2 = [P0] || NOP;
  R0 += 1;
  R0 += 1;
  R0 = R1 + R2 (NS) || [P0++] = R0 || NOP;
  R0 = R1 + R2 (NS) || R2 = [P0] || [I0++] = R2;
