# KOS_OP_OBJECT_CLOSE
- **Style**: NOARG.
- **Stack**: `[..., iterator]` -> `[...]`. The iterator closed. May suspend.
- **Semantics**: A Koskari generator has `GeneratorExit` raised at its `yield`, and its cleanup runs to completion, an awaiting one included. A transform -- `map`, `filter`, `zip`, or one from `koskari.itertools` -- is closed and lets go of its sources without closing them: a source nothing else holds is collected, and one held elsewhere stays open. A Python sync iterator is closed through `close`, an async one through `aclose`; one with neither is left as it is. A generator that yields in answer raises `RuntimeError`, and is closed again when it is let go. Closing an iterator that is already closed, or that never started, runs nothing.
- **Implementation**: `koskari/lib/opcode/OBJECT_CLOSE.c`

| index | opcode | arg | arg view | comment |
|------:|--------|-----|----------|---------|
| 0     | VAR    | 0   | 0 (it)   | stack: [..., iterator] |
| 1     | OBJECT_CLOSE | 0 |       | stack: [...] |
