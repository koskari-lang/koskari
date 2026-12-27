# compile/yield-from
**Symbol:** `compile/yield-from`

**Syntax:** `(yield-from EXPR)` -- exactly one argument.

**Use-case:** Delegate to another iterable or async-iterable and yield each
produced value through the current async generator, analogous to Python's
`yield from`. Prefer this over `compile/for-each` plus `compile/yield` when you
only forward an entire sequence (for example `(items data)` for
`dict.items()`).

**Behaviour:** Compiles `EXPR` onto the stack and emits `YIELD_FROM` with
operand `0`. The form's value is the delegate's return value, as Python's
`yield from` evaluates to it: what a Koskari or Python generator gave to
`return`, the value of the `StopIteration` a sync iterator raised, and `None`
for an async delegate and for a delegate that returns nothing. A
generator whose last form is a `yield-from`
therefore returns its delegate's return value; end it with `(return None)`
to return nothing. At runtime the
delegate may be any iterator: a Koskari generator or transform, a Python sync
or async iterator or generator, or an instance of a class written in Koskari.
An operand that is not an iterator is called when it is callable, and
otherwise asked for one through `__aiter__` when it has that and through
`__iter__` when it does not; a bare coroutine is refused. A delegate that
answers both the sync and the async protocol is stepped through its async
methods, and through its sync methods on the demand path. The methods of a
class written in Koskari follow the rules of
[Iterators written as classes](../../guide/demand-async-and-defer.md#iterators-written-as-classes):
the sync ones never suspend, the async ones may. Each value the
delegate produces is yielded through the current generator until the delegate
is exhausted, and send, throw and close reach the delegate. A sent value that
is not None goes to the delegate's `send` or `asend`, and a delegate with
neither raises `TypeError`. Closing the
delegating generator closes the delegate first, before the delegating
generator's own `finally` runs: a Koskari generator by a `GeneratorExit`
raised at its suspension point, any other delegate through the `close` or
`aclose` of the protocol it is stepped by, `aclose` being awaited; a
delegate with no such method is only released. A delegate cleanup that
awaits completes within the close, and one that raises is raised from the
`yield-from` in place of the `GeneratorExit`. A delegating generator that is
dropped is closed when Python finalizes it. Under a running event loop the
loop closes it, and a delegate cleanup that awaits completes. With no loop it
is closed at once and nothing can be awaited: a cleanup that awaits gets
`KoskariSyncViolation` raised at the `await`, the cleanup outside it still
runs, and a refusal nothing catches is reported as
`RuntimeError: async generator ignored GeneratorExit`. Like
`compile/yield`, a `yield-from` makes the enclosing function a generator,
and one that no function encloses is refused at compile time with
`CompilerError: yield-from outside function`.
Opcode behaviour is documented in
[YIELD_FROM](../vm/opcodes/kos-op-yield-from.md).

Looking up the delegate's `close` or `throw` can itself raise, as when the
name is a property that fails. An `AttributeError` means the delegate has no
such method. Any other error is raised from the `yield-from`, following PEP
380, so closing the delegating generator can raise it. CPython departs from
the PEP here: it reports a failed `close` lookup through
`sys.unraisablehook` and finishes the close, and it raises a failed `throw`
lookup at the caller without resuming the generator.

**Examples:**

```koskari
(yield-from (items data))

;; Same consumer-visible values as:
(for-each [pair (items data)]
  (yield pair))
```

```koskari
(def inner []
  (yield 1)
  (return "done"))

(def outer []
  (var result (yield-from (inner)))
  (yield result))

(list (outer))   ; [1, "done"]
```
