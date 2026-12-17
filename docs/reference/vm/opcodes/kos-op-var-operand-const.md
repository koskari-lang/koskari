# KOS_OP_VAR_OPERAND_CONST
- **Style**: EXTRA (OPERAND, VAR, CONST, NOARG). Row a0 = the operator selector, a1 = the left
  operand's name, a2 = the right operand, a pool constant.
- **Stack**: `[...] → [..., result]`. Resolve the name, apply the operator to its value and
  the constant, and push the result.
- **Errors**: `NameError` when the name is unbound; otherwise what the operator raises.
- **Compiler form:** Fused by `ByteCodeProcessor` from
  `VAR x, CONST k, OBJECT_OPERAND` at an operand count of two. Lowers to
  [FAST_OPERAND_CONST](kos-op-fast-operand-const.md) when the name has a fast slot.

**Example:** `(+ x 1)` by name.

| index | opcode | arg | arg view | comment |
|------:|--------|-----|----------|---------|
| 1     | VAR_OPERAND_CONST | 0 | (ADD, v#0 ('x'), c#1 (1), 0) | stack: [..., x + 1] |
