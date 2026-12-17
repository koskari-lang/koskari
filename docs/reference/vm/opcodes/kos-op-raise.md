# KOS_OP_RAISE
- **Style**: COUNT. Arg = 0 or 1.
- **Stack**: 0 pops nothing and re-raises the exception being handled; `RuntimeError` when there is none. 1 pops TOS and raises it: an exception instance, or an exception class, which is called with no arguments to make one.
- **Errors**: `TypeError` when TOS is neither; `RuntimeError` for any other arg.

**Example:** Raise exception from TOS (arg = 1). Pool: 0 = ValueError("bad").

| index | opcode | arg | arg view | comment |
|------:|--------|-----|----------|---------|
| 0     | CONST  | 0   | 0 (ValueError(...)) | stack: [..., exc] |
| 1     | RAISE  | 1   | 1        | pop 1, raise exc; stack unwound |

