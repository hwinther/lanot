/* QEMU has loaded the program and cleared the rest of memory. */
  .section .reset, "ax"
  .global _reset
_reset:
  j 2f
  .align 4
1:
  .word start
2:
  l32r a0, 1b
  jx a0

  .text
  .align 4
  .literal_position
start:
  movi a0, 0
  wsr.ps a0
  rsync
  movi a1, 0x607f0000
  call0 run_test

/* An exception ends the run with an exit code of its own. Unaligned access is one of them. */
  .macro vector name, code
  .section .vector.\name, "ax"
  movi a2, 1
  movi a3, \code
  simcall
  .endm
  vector kernel, 93
  vector user, 95
  vector double, 97
