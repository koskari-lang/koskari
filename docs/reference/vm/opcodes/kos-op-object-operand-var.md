# KOS_OP_OBJECT_OPERAND_VAR
- **Style**: EXTRA (OPERAND, VAR, NOARG, NOARG). Row a0 = the operator selector, a1 = the right
  operand's name.
- **Stack**: `[..., left] → [..., result]`. Apply the operator to TOS and the value the
  name resolves to, and replace TOS with the result.
- **Errors**: `NameError` when the name is unbound; otherwise what the operator raises.
- **Compiler form:** Fused by `ByteCodeProcessor` from `VAR y, OBJECT_OPERAND` at
  an operand count of two. Lowers to [OBJECT_OPERAND_FAST](kos-op-object-operand-fast.md) when the name has a
  fast slot.

**Example:** `(- (f) y)` where `y` has no fast slot, after the call.

| index | opcode | arg | arg view | comment |
|------:|--------|-----|----------|---------|
| 1     | OBJECT_OPERAND_VAR | 0 | (SUBTRACT, v#1 ('y'), 0, 0) | stack: [..., f() - y] |
