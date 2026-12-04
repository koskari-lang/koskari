# KOS_OP_OBJECT_CLOSE
- **Style**: NOARG.
- **Stack**: `[..., iterator]` -> `[..., None]`. The iterator closed. May suspend.
- **Semantics**: A Koskari generator or transform has `GeneratorExit` raised at its `yield`, and its cleanup runs to completion, an awaiting one included. A Python sync iterator is closed through `close`, an async one through `aclose`; one with neither is left as it is. A generator that yields in answer raises `RuntimeError`. Closing an iterator that is already closed, or that never started, runs nothing.
- **Implementation**: `koskari/lib/opcode/OBJECT_CLOSE.c`

| index | opcode | arg | arg view | comment |
|------:|--------|-----|----------|---------|
| 0     | VAR    | 0   | 0 (it)   | stack: [..., iterator] |
| 1     | OBJECT_CLOSE | 0 |       | stack: [..., None] |
