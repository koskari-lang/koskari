# A generator's return value

**Status:** built, 2026-12-23.

A Koskari generator that ends with `(return v)` has a return value. The
generator's RETURN reaches `iter_deliver_to_resume` (`eval.c`), which
raises `StopIteration(v)` into whatever is stepping it. Every consumer
that reads the end of an iterator takes the value, and `yield-from`
evaluates to it.

**See also:** [yield-from-close.md](../archive/yield-from-close.md) (the close
side of the same relay),
[generator-extent-freeze.md](../archive/generator-extent-freeze.md),
[demand-flattening.md](../archive/demand-flattening.md),
[../language/generators.md](../language/generators.md).

## Who sees the value

| Consumer | Sees the return value | Where |
| --- | --- | --- |
| Koskari `(next g)` on exhaustion | yes, `StopIteration.value` | `kos_raise_stop_iteration`, `eval.c` |
| Koskari `(next g default)` | no, the default | as Python's `next` |
| Koskari `(list g)`, `for-each` | no | the elements are the product |
| Koskari `(yield-from g)` | yes, the form's value | `YF_FINISH`, `opcode/YIELD_FROM.c` |
| Koskari `(await (g.__anext__))` | yes, the `StopAsyncIteration` argument | |
| Python `next` / `send` on `iter(g)` | yes, `StopIteration.value` | |
| Python `yield from iter(g)`, `yield from g` | yes | |
| Python `__anext__` / `asend` | yes, as the `StopAsyncIteration` argument | `stepper_finish_exhausted`, `iterate.c` |
| Python `async for` | no | the Python protocol has no value here |

## `yield-from`

`YIELD_FROM` pops the operand and, when the delegation ends, pushes the
delegate's return value; the compiler emits nothing after it. Each end
supplies the value:

| End | Value |
| --- | --- |
| a python generator's send slot, `PYGEN_RETURN` | the result in hand |
| a provider's step, `KOS_ITER_EXHAUSTED` | the payload, or None when there is none |
| a plain python sync iterator's next slot | the StopIteration's value (`iter_next_sync` with keep), None for a clean end |
| an answer delivered to an element kind, StopIteration pending | the exception's value (`iter_method_failed`) |
| an answer delivered to an element kind, StopAsyncIteration pending | None |

A generator whose last form is `(yield-from X)` returns X's return
value through the last-expression rule, where Python's returns None.
`(return None)` after it returns nothing. A statement-position
`yield-from` takes the `POP` every discarded form takes.

## Not taken

- `(yield-from EXPR send: VALUE)` is dropped.
- `(next g default)` does not distinguish the end from a default.
- `for-each` has no place for the value.
- The transforms are as they were: no transform is given a return
  value of its own, and none was changed.

# The end.
