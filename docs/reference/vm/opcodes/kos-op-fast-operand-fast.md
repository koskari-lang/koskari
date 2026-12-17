# KOS_OP_FAST_OPERAND_FAST
- **Style**: EXTRA (OPERAND, FASTVAR, FASTVAR, NOARG). Row a0 = the operator selector, a1 = the
  left operand's fast slot, a2 = the right operand's.
- **Stack**: `[...] → [..., result]`. Apply the operator to the two slots' values and push
  the result. Both slots are unchanged.
- **Errors**: `NameError` when either slot is empty; otherwise what the operator
  raises.
- **Compiler form:** Post-compile only: the `convert_fast` lowering of
  [VAR_OPERAND_VAR](kos-op-var-operand-var.md) when both names have fast slots.

**Example:** `(- x y)` on fast slots 0 and 1.

| index | opcode | arg | arg view | comment |
|------:|--------|-----|----------|---------|
| 1     | FAST_OPERAND_FAST | 0 | (SUBTRACT, fast 0 ("x"), fast 1 ("y"), 0) | stack: [..., x - y] |
