# compile/await
**Symbol:** `compile/await`

**Syntax:** `(await)` or `(await EXPR)`

**Use-case:** Koskari runs code under an async evaluator: ordinary Python calls that return a coroutine or awaitable are **auto-awaited** at the CALL boundary, so their final value is what you usually see on the stack. You rarely need an explicit await for those paths. `compile/await` exists for values that are **not** eagerly awaited -- most importantly values produced by the **`defer`**
builtin (`defer(fn, *args, **kwds)` in Python; see [koskari.lib](../api/koskari-lib.md) and [Demand, async, and defer](../../guide/demand-async-and-defer.md)). A defer is a single-shot await handle: the wrapped call runs at **defer construction** (without auto-await on its result), but the VM does **not** auto-await the defer itself, so you can pass the handle around and choose **when** to await delegation or a cached sync result. Use `(await EXPR)` when `EXPR` evaluates to such a defer (or any other awaitable you need to await explicitly at this program point).

With **no arguments**, `compile/await` emits a **bare** cooperative suspend (`AWAIT` with stack count `0`) and nothing else. On resume the form's value is `None`; a value sent into the suspended coroutine is discarded.

**Behaviour:** With one argument, compiles `EXPR` onto the stack, then emits `AWAIT` with operand **1** (one stack element). The opcode pops TOS, awaits it, and pushes the resolved value. With zero arguments, emits `AWAIT` with operand **0** alone; the resume pushes `None`.

A coroutine, or a step of an async generator (`__anext__`, `asend`, `athrow`, `aclose`), can be awaited once, before anything has started it. Awaiting one that something else has already started -- an asyncio task running it, a Python coroutine awaiting it, a `send` from Python -- raises `RuntimeError`, as in Python ("coroutine is being awaited already", or, for a step, "cannot reuse already awaited __anext__()/asend()" or "cannot reuse already awaited aclose()/athrow()"), and the coroutine or step stays with whoever started it. Await the task instead of the coroutine it runs. Awaiting a coroutine from inside its own run -- by itself or by something it called -- raises `ValueError` ("coroutine already executing"), as in Python.

A step that nothing has started can also be taken by calling its `send`, `throw` or `close` from Koskari. The call takes the whole step where it is written: an await inside the generator suspends the caller, and the call never returns what the generator awaited. It answers as the coroutine protocol does once the step is over: `send` and `throw` raise `StopIteration` carrying the element, or `StopAsyncIteration` at the generator's end, and `close` closes the generator and returns `None`. The step is then spent. A step something else has started is refused with the same `RuntimeError` an await of it gets. On the demand path a step that has to wait raises `KoskariSyncViolation`.

A coroutine, a defer or a step of an async generator is awaited, never iterated. `next`, `iter`, `for-each`, `yield-from` and unpacking raise `TypeError` for one and leave it unstarted. Python code sees the same: `next(coroutine)` and `iter(coroutine)` raise `TypeError`, and `coroutine.__await__()` returns a separate iterator that carries `send`, `throw` and `close`. None of the three has a `__next__`.

**Examples:**

```koskari
;; Await a defer stored in d (defer was used so d is not auto-awaited)
(await d)

;; Cooperative suspend only; value of the form is None
(await)
```
