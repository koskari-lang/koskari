# KOS_OP_OBJECT_OPERAND_FAST
- **Style**: EXTRA (OPERAND, FASTVAR, NOARG, NOARG). Row a0 = the operator selector, a1 = the
  right operand's fast slot.
- **Stack**: `[..., left] → [..., result]`. Apply the operator to TOS and the slot's
  value, and replace TOS with the result. The slot is unchanged.
- **Errors**: `NameError` when the slot is empty; otherwise what the operator raises.
- **Compiler form:** Post-compile only: the `convert_fast` lowering of
  [OBJECT_OPERAND_VAR](kos-op-object-operand-var.md) when the name has a fast slot.

**Example:** `(- (f) y)` with `y` in fast slot 1, after the call.

| index | opcode | arg | arg view | comment |
|------:|--------|-----|----------|---------|
| 1     | OBJECT_OPERAND_FAST | 0 | (SUBTRACT, fast 1 ("y"), 0, 0) | stack: [..., f() - y] |
