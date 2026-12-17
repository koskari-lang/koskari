# KOS_OP_POP_CC
- **Style**: NOARG.
- **Stack**: Pops CC block from dynamic chain, on the body's normal exit.
  Invoking the captured continuation resumes after this instruction and does
  not run it.
- **Example:** In the PUSH_CC table, a body that returned without calling the
  continuation would reach POP_CC at index 4 and go on at index 5; invoking the
  continuation goes to index 5 directly.

