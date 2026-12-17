# KOS_OP_POSITION
- **Style**: COMPILE. Compile-time only.
- **Stack**: No change.
- **Invariants**: Position is recorded in the code object's position table during finalize. The POSITION instruction itself is never in the bytecode.
- **Behavior**: Source position marker. Finalize records the position (line, col) in the position table and **strips** the POSITION instruction.
- **Compiler form:** Pre-compile arg may be (line, col) or a position token; finalize records position in the position table and strips POSITION. Post-compile: **omitted**.

**Example:** A POSITION, a CONST and a RETURN assemble to two instructions; line 1, col 0 is recorded in the position table for index 0.

| index | opcode  | arg | arg view | comment |
|------:|---------|-----|----------|---------|
| 0     | CONST   | 0   | 0 (1)    | stack: [..., 1] |
| 1     | RETURN  | 1   | 1        | |


## 4. Stack

