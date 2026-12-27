# compile/return
**Symbol:** `compile/return`

**Syntax:** `(return VAL ...)` -- variadic.

| Form | Result |
|------|--------|
| `(return)` | returns `None` |
| `(return VAL)` | returns `VAL` |
| `(return VAL ...)` | returns a `tuple` of the values |
| `(return VAL ... *: SEQ)` | returns a `tuple` of the values and the elements of `SEQ` |
| `(return K: V ...)` | returns a `values` object over the keyword pairs |
| `(return VAL ... K: V ... **: MAP)` | returns a `values` object over the positionals and the keywords |

**Bare form:** the lone symbol `return` (as in `unless ok: return`) expands to
`(return)`, so the Python-style spelling returns `None` from the current
function. The expansion is governed by the
[`compiler/bare-control-words`](../../guide/pragma.md#compiler) pragma of the
module being compiled: `convert` (the default) expands silently, `warn` expands
with a `SyntaxWarning`, and `error` refuses at compile time. Because the bare
symbol always expands, `return` can never name a variable.

**Use-case:** Return from the current function and transfer control back to the
caller. `return` is variadic. With no argument it returns `None`; with one it
returns that value; with two or more positional arguments it returns a `tuple`;
and with keyword arguments it returns a multi-value `values` object.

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

Positional arguments alone compile to `RETURN N`, where `N` is their count:
`RETURN 0` returns `None`, `RETURN 1` returns the single value, and `RETURN N` (for
`N > 1`) packages the values as a tuple. With a `*:` the tuple is built first,
the spread elements in their place among the positionals, and `RETURN 1`
returns it; a `*:` over one element gives a one-element tuple and over none
the empty tuple. With a keyword or a `**:` the `values` object is built as
[`#values`](object-operators/index.md#values) builds it, and `RETURN 1`
returns it. The `values` class is not looked up, so a variable named `values`
in scope has no effect on the result.

At runtime, `return` leaves every `try` and `with` open in the current
function, innermost first, running each `finally:` and exit, then gives the
value to the caller. A `return` in a `finally:` replaces the pending value.
In a generator, `return` ends the generator.

The body of a [`reset`](compile-reset.md) and the handler of a
[`shift`](compile-shift.md) or an [`abort`](compile-abort.md) each run in
a frame of their own: a `return` in
any of them gives the `reset` its value, and the function the `reset` is
written in carries on after it. In a resumed delimited continuation, a
`return` in the `reset`'s body gives that copy's value to the `(k ...)`
call.

**Consuming multiple values:** index the returned tuple with `result[0]`,
or destructure it with [`var`](compile-var.md) over a pattern or with
[`let-values`](../macros/compile-let-values.md):

```koskari
def swap [a b]:
  return b a

var [x y] (swap 1 2)   ;; x = 2, y = 1
```

**Examples:**

```koskari
(return)                    ;; -> None
(return result)             ;; -> result
(return a b c)              ;; -> #(a b c)  (a tuple)
(return a *: more)          ;; -> #(a ...)  (a tuple, whatever its length)
(return a: a b: b c: c)     ;; -> values(a=a, b=b, c=c)
(return a b: b **: more)    ;; -> values(a, b=b, ...)
```
