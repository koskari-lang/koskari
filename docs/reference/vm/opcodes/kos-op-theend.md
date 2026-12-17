# KOS_OP_THEEND
- **Style**: NOARG.
- **Stack**: Unreachable for normal execution.
- **Invariants**: Every code object ends with one. Reaching it raises `SystemError` and ends the evaluation; no handler in Koskari code sees it. THEEND must always be last in opcodes.incl.

**Example:** Sentinel at end of code; no legitimate execution path reaches it.

| index | opcode | arg | arg view | comment |
|------:|--------|-----|----------|---------|
| 0     | RETURN | 1   | 1        | normal exit |
| 1     | THEEND | 0   | 0        | unreachable; fatal if the pc reaches here |


---

## See also

- [VM overview](../index.md) -- notation, invariants, and opcode catalog
- `koskari/lib/opcodes.incl` -- Authoritative opcode enum and order
- `koskari.dis` -- Runtime disassembly of KosCode objects
