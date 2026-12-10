// SPDX-License-Identifier: GPL-3.0-only
.text
startup_fixture:
  R3 = -7;
  P2.L = 0x2348;
  P2.H = 0x1234;
  W[P2] = R3.H;
  P2 += -2;
  W[P2] = R3.L;
  LC0 = R3;
  R5 = LC0;
  I3.L = 0x4128;
  I3.H = 0xabcd;
  [I3] = R5;
  CSYNC;
  NOP;
