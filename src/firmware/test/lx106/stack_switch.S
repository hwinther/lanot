/* void call_on_stack(void *top, void (*function)(void *), void *argument): runs a function on another stack. */
  .text
  .align 4
  .global call_on_stack
  .type call_on_stack, @function
call_on_stack:
  addi a1, a1, -16
  s32i a0, a1, 0
  s32i a12, a1, 4
  mov a12, a1
  mov a1, a2
  mov a2, a4
  callx0 a3
  mov a1, a12
  l32i a0, a1, 0
  l32i a12, a1, 4
  addi a1, a1, 16
  ret
