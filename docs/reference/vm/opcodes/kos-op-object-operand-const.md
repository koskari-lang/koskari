# KOS_OP_OBJECT_OPERAND_CONST
- **Style**: EXTRA (OPERAND, CONST, NOARG, NOARG). Row a0 = the operator selector, a1 = the right
  operand, a pool constant.
- **Stack**: `[..., left] → [..., result]`. Apply the operator to TOS and the constant,
  and replace TOS with the result.
- **Errors**: what the operator raises.
- **Compiler form:** Fused by `ByteCodeProcessor` from `CONST k, OBJECT_OPERAND`
  at an operand count of two.

**Example:** `(- (f) 3)`, after the call.

| index | opcode | arg | arg view | comment |
|------:|--------|-----|----------|---------|
| 1     | OBJECT_OPERAND_CONST | 0 | (SUBTRACT, c#0 (3), 0, 0) | stack: [..., f() - 3] |
