# KOS_OP_CAPTURE_CC
- **Style**: COUNT, 0 or 1.
- **Stack**: Captures the continuation of the CC form, from the instruction
  after POP_CC onwards; pushes it (KosPyContinuation) onto
  stack. With arg 0 (`let/cc`) the stack effect is `[...] → [..., continuation]`.
  With arg 1 (`call/cc`) the callee on TOS is set aside for the capture and put
  back beneath the continuation, `[..., fn] → [..., fn, continuation]`, so the
  captured stack holds the form's enclosing operands and not the callee; the
  CALL 1 that follows applies fn to the continuation. Invoking the continuation
  resumes at the instruction after POP_CC with the value pushed onto the stack.
- **Example:** See the PUSH_CC disassembly table: at index 1, CAPTURE_CC pushes
  the continuation. Invoking it (e.g. CALL 1 with 42) resumes at index 5 with
  stack [..., 42].


## 22. Dynamic wind

See [compile/capture-cc](../../specials/compile-capture-cc.md) and
[compile/dyn-wind](../../specials/compile-dyn-wind.md).

