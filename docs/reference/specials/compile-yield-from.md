# compile/yield-from
**Symbol:** `compile/yield-from`

**Syntax:** `(yield-from EXPR)` -- exactly one argument.

**Use-case:** Delegate to another iterable or async-iterable and yield each
produced value through the current async generator, analogous to Python's
`yield from`. Prefer this over `compile/for-each` plus `compile/yield` when you
only forward an entire sequence (for example `(items data)` for
`dict.items()`).

**Behaviour:** Compiles `EXPR` onto the stack, emits `YIELD_FROM` with operand
`0`, then emits `CONST None`, so the form's value is `None`. At runtime the
delegate may be a sync iterator or generator, a Python async iterator or async
generator, or a Koskari generator; a bare coroutine is refused. Each value the
delegate produces is yielded through the current generator until the delegate
is exhausted, and send, throw and close reach the delegate. Closing the
delegating generator closes the delegate first, before the delegating
generator's own `finally` runs: a Koskari generator by a `GeneratorExit`
raised at its suspension point, a Python object through its `aclose`,
awaited, when it has one; a sync iterator without one through its
`close`, when it has that; an async iterator with neither method is only
released. A delegate cleanup that
awaits completes within the close, and one that raises is raised from the
`yield-from` in place of the `GeneratorExit`. A delegating generator that is
dropped is closed when Python finalizes it. Under a running event loop the
loop closes it, and a delegate cleanup that awaits completes. With no loop it
is closed at once and nothing can be awaited: a cleanup that awaits gets
`KoskariSyncViolation` raised at the `await`, the cleanup outside it still
runs, and a refusal nothing catches is reported as
`RuntimeError: async generator ignored GeneratorExit`. Like
`compile/yield`, a `yield-from` makes the enclosing function a generator.
Opcode behaviour is documented in
[YIELD_FROM](../vm/opcodes/kos-op-yield-from.md).

**Examples:**

```koskari
(yield-from (items data))

;; Same consumer-visible values as:
(for-each [pair (items data)]
  (yield pair))
```
