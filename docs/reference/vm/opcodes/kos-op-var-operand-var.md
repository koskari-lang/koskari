# KOS_OP_VAR_OPERAND_VAR
- **Style**: EXTRA (OPERAND, VAR, VAR, NOARG). Row a0 = the operator selector, a1 = the left
  operand's name, a2 = the right operand's name.
- **Stack**: `[...] → [..., result]`. Resolve both names, left first, apply the operator,
  and push the result.
- **Errors**: `NameError` when either name is unbound; otherwise what the operator
  raises.
- **Compiler form:** Fused by `ByteCodeProcessor` from
  `VAR x, VAR y, OBJECT_OPERAND` at an operand count of two. Lowers to
  [FAST_OPERAND_FAST](kos-op-fast-operand-fast.md) when both names have fast slots. Three or more names stay
  [OBJECT_OPERAND](kos-op-object-operand.md).

**Example:** `(- x y)` by name.

| index | opcode | arg | arg view | comment |
|------:|--------|-----|----------|---------|
| 1     | VAR_OPERAND_VAR | 0 | (SUBTRACT, v#0 ('x'), v#1 ('y'), 0) | stack: [..., x - y] |
