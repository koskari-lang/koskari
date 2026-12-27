# compile/yield
**Symbol:** `compile/yield`

**Syntax:** `(yield VAL ...)` -- variadic.

| Form | Result |
|------|--------|
| `(yield)` | yields `None` |
| `(yield VAL)` | yields `VAL` |
| `(yield VAL ...)` | yields a `tuple` of the values |
| `(yield VAL ... *: SEQ)` | yields a `tuple` of the values and the elements of `SEQ` |
| `(yield K: V ...)` | yields a `values` object over the keyword pairs |
| `(yield VAL ... K: V ... **: MAP)` | yields a `values` object over the positionals and the keywords |

**Use-case:** Yield from a generator (or coroutine). Suspends the current
frame and returns the value to the consumer; the consumer's next step
resumes it. `yield` is variadic. With no argument it yields `None`; with one it
yields that value; with two or more positional arguments it yields a `tuple`;
and with keyword arguments it yields a multi-value `values` object.

**Bare form:** the lone symbol `yield` expands to `(yield)`, so the
Python-style spelling yields `None`. Governed by the
[`compiler/bare-control-words`](../../guide/pragma.md#compiler) pragma of the
module being compiled (`convert` by default, or `warn` / `error`); because the
bare symbol always expands, `yield` can never name a variable.

**Behaviour:** The arguments are those of a call: positional values,
`NAME: VALUE` keywords, `*:` to spread an iterable and `**:` to spread a
mapping, in any mix a call accepts. Their shape decides the result:

| Arguments | Result |
|-----------|--------|
| none | `None` |
| one positional | that value |
| two or more positionals | a `tuple` |
| any `*:`, no keyword and no `**:` | a `tuple`, whatever its length |
| any keyword or `**:` | a `values` object over all of the arguments |

Positional arguments alone compile to `YIELD N`, where `N` is their count:
`YIELD 0` yields `None`, `YIELD 1` yields the single value, and `YIELD N` (for
`N > 1`) packages the values as a tuple. With a `*:` the tuple is built first,
the spread elements in their place among the positionals, and `YIELD 1`
yields it; a `*:` over one element gives a one-element tuple and over none
the empty tuple. With a keyword or a `**:` the `values` object is built as
[`#values`](object-operators/index.md#values) builds it, and `YIELD 1`
yields it. The `values` class is not looked up, so a variable named `values`
in scope has no effect on the result.

At runtime, `yield` suspends the generator. A `dyn-wind` or `dyn-with`
around the yield is left, its after segment or `__exit__` run innermost
first, before the consumer has the value, and the next step enters it
again. A `parameterize` binding, and the exception a `try` handler is
handling, are taken out while the generator is suspended and put back at
the next step. A `try` and a plain `with` stay entered: no `finally` and
no plain `with`'s `__exit__` runs at a yield. See [Dynamic extents in
generators](../../guide/dynamic-extents.md#dynamic-extents-in-generators).
The value goes to the generator's consumer: a `for-each`, a `next`, a
delegating `yield-from`, or a Python consumer. When the generator is
resumed, the `yield` form evaluates to the value sent in, or `None` when
none is sent; an exception thrown in is raised at the `yield`.

A function with a `yield` in its body makes an async generator. Koskari
code steps one with `next` or `for-each`, sends a value in with
`(it.asend VALUE)`, throws with `(it.athrow EXC)`, and closes it with
`(it.aclose)`; each is awaited in place. The generator has no `send`,
`throw` or `close` method, and calling one raises `AttributeError`.

Only a function is a generator. A `yield` that no function encloses is
refused at compile time with `CompilerError: yield outside function`:
at the top level of a module or a script, in a REPL entry, and in a
form given to `evaluate` or `compile`, whether it stands alone or
inside a `let`, a conditional, a loop, a `try`, a `with` or a class
body there. A `yield` in a class body written inside a function is
that function's.

A generator let go before it has finished is closed for it, as Python
closes an abandoned generator: `GeneratorExit` is raised at the `yield`
it rests at, so its `finally` blocks and `with` exits run. A `for-each`
left by `break` or `return` lets go of its generator in this way. Where
the close runs depends on whether an event loop is running:

| Let go                  | Closed                                        | A cleanup that awaits |
|-------------------------|-----------------------------------------------|-----------------------|
| under an event loop     | by the loop, as a task of its own, some time after the drop | completes while the loop keeps running |
| with no event loop      | at the drop                                   | stops at the await; Python reports `RuntimeError: async generator ignored GeneratorExit` as an unraisable exception |
| while a step is waiting | at the drop, with or without a loop           | as with no event loop |
| after it yielded in answer to a close | at the drop, with or without a loop | as with no event loop |

The `koskari` command and `asyncio.run` each run such a loop. When the
loop ends it closes the generators it has not yet closed, and cancels a
close still waiting at an `await`, as it does for a Python generator:
that cleanup stops there. With no loop, an error the cleanup raises is
reported as unraisable too, since no caller is left to receive it. A generator that was never stepped has
no cleanup to run. Cleanup that has to happen at a known point belongs
to an explicit `(iter-close it)`, not to the drop.

The body of a [`reset`](compile-reset.md) and the handler of a
[`shift`](compile-shift.md) or an [`abort`](compile-abort.md) each run in
a frame of their own and are not part of a
generator around them: a `yield` written in any of them is refused at
compile time with `SpecialError`. A generator defined inside one is its own
function and yields as usual.

A `StopIteration` or `StopAsyncIteration` that escapes a generator's
body is not the generator's own end signal. As in Python (PEP 479, PEP
525), it leaves the generator as `RuntimeError("generator raised
StopIteration")` or `RuntimeError("generator raised
StopAsyncIteration")`, with the original exception as `__cause__`, on
every surface: a Python `next` or `list`, a Python `async for`, and a
Koskari `for-each` over the same generator. A function awaited from
Python that raises `StopIteration` likewise raises
`RuntimeError("coroutine raised StopIteration")`. A generator ends
normally only by returning; an unguarded `(next it)` in its body that
runs out is an error, not the end of the generator.

**Examples:**

```koskari
(yield)                     ;; -> None
(yield (compute-next))      ;; -> the computed value
(yield a b c)               ;; -> #(a b c)  (a tuple)
(yield a *: more)           ;; -> #(a ...)  (a tuple, whatever its length)
(yield a: a b: b c: c)      ;; -> values(a=a, b=b, c=c)
(yield a b: b **: more)     ;; -> values(a, b=b, ...)
```
