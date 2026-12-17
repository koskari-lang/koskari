# KOS_OP_FAST_OPERAND_CONST
- **Style**: EXTRA (OPERAND, FASTVAR, CONST, NOARG). Row a0 = the operator selector, a1 = the left
  operand's fast slot, a2 = the right operand, a pool constant.
- **Stack**: `[...] → [..., result]`. Apply the operator to the slot's value and the
  constant, and push the result. The slot is unchanged.
- **Errors**: `NameError` when the slot is empty; otherwise what the operator raises.
- **Compiler form:** Post-compile only: the `convert_fast` lowering of
  [VAR_OPERAND_CONST](kos-op-var-operand-const.md) when the name has a fast slot.

**Example:** `(+ x 1)` with `x` in fast slot 0.

| index | opcode | arg | arg view | comment |
|------:|--------|-----|----------|---------|
| 1     | FAST_OPERAND_CONST | 0 | (ADD, fast 0 ("x"), c#0 (1), 0) | stack: [..., x + 1] |
