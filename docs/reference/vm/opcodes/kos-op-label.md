# KOS_OP_LABEL
- **Style**: COMPILE. Compile-time only.
- **Stack**: No change.
- **Invariants**: Never present in bytecode.
- **Behavior**: Jump target placeholder. Finalize **strips** the LABEL and resolves each branch to it to the pc of the instruction after it.
- **Compiler form:** Pre-compile arg = label name, a str or int. Branches refer to this name; finalize resolves names to pcs and strips LABEL. Post-compile: **omitted**.

**Pre-compile example:** List of (opcode, arg) pairs. The label name `"done"` is used by JUMP; finalize resolves it and then strips the LABEL.

```
["JUMP", "done"],
["CONST", 99],
["LABEL", "done"],
["RETURN", 1],
```

**Post-compile:** LABEL is stripped, and JUMP's target is the instruction after it, the RETURN, now at index 2. Constant 99 is in the pool at index 0.

| index | opcode | arg | arg view | comment |
|------:|--------|-----|----------|---------|
| 0     | JUMP   | 2   | 2 (-> 2) | branch to "done" |
| 1     | CONST  | 0   | 0 (99)   | dead code; pool 0 = 99 |
| 2     | RETURN | 1   | 1        | (was index 3 before strip) |

