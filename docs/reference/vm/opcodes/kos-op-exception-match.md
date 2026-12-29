# KOS_OP_EXCEPTION_MATCH
- **Style**: NOARG.
- **Stack**: Pop TOS (exception type or tuple of types). Push True if current exception matches that value, else False. An operand that is neither a class deriving from BaseException nor a tuple of such classes raises TypeError while an exception is being handled.
- **Invariants**: Used in handler. Compiler typically emits BUILD_ARGS before this to pack multiple types into one tuple.
- **Compiler form:** `ByteCodeProcessor` fuses EXCEPTION_MATCH followed by JUMP_FALSE into one CHECK_EXCEPTION.

**Example:** Match current exception against one type; push True/False. Shown as emitted, before that fusion.

| index | opcode          | arg | arg view | comment |
|------:|-----------------|-----|----------|---------|
| 2     | CONST           | 0   | 0 (ValueError) | stack: [..., typ] |
| 3     | EXCEPTION_MATCH | 0   | 0        | stack: [..., result] |
| 4     | JUMP_FALSE      | 7   | 7 (-> 7) | if no match, next handler |


## 12. Variables by name

