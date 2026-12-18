# KOS_OP_OBJECT_THROW
- **Style**: NOARG.
- **Stack**: `[..., iterator, exception]` -> `[..., element]`. The exception, an instance or a class, raised inside the iterator. May suspend.
- **Semantics**: A Koskari generator has the exception raised at its `yield`. A transform -- `map`, `filter`, `zip`, or one from `koskari.itertools` -- has the exception raised at the instruction and stays open, except that `GeneratorExit` closes it. A Python sync iterator takes it through `throw`, an async one through `athrow`; one with neither gets the exception raised at the instruction. What the iterator yields in answer is pushed. An iterator that ends raises `StopIteration`, and one already finished raises the exception.
- **Implementation**: `koskari/lib/opcode/OBJECT_THROW.c`

| index | opcode | arg | arg view | comment |
|------:|--------|-----|----------|---------|
| 0     | VAR    | 0   | 0 (it)   | stack: [..., iterator] |
| 1     | VAR    | 1   | 1 (exc)  | stack: [..., iterator, exc] |
| 2     | OBJECT_THROW | 0 |       | stack: [..., element] or raise |
