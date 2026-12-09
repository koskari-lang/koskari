# KOS_OP_OBJECT_SEND
- **Style**: NOARG.
- **Stack**: `[..., iterator, value]` -> `[..., element]`. One step of the iterator with the value sent in. May suspend.
- **Semantics**: A Koskari generator takes the value as the result of its `yield`. A transform -- `map`, `filter`, `zip`, or one from `koskari.itertools` -- takes no value, and raises `TypeError` for one that is not `None`. A Python sync iterator takes it through `send`, an async one through `asend`. A value of `None` is a plain next for any iterator. At the iterator's end `StopIteration` is raised, carrying the return value when there is one. A Python iterator with no method for a value that is not `None` raises `TypeError`.
- **Implementation**: `koskari/lib/opcode/OBJECT_SEND.c`

| index | opcode | arg | arg view | comment |
|------:|--------|-----|----------|---------|
| 0     | VAR    | 0   | 0 (it)   | stack: [..., iterator] |
| 1     | CONST  | 1   | 1 (7)    | stack: [..., iterator, 7] |
| 2     | OBJECT_SEND | 0 |        | stack: [..., element] or raise StopIteration |
