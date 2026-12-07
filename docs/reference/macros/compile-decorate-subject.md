# compile/decorate-subject

**Syntax:** `(decorate-subject DECORATOR SUBJECT)`, where the decorator's
shape selects the arm:

| Decorator | Behaviour |
|-----------|-----------|
| `(let BINDINGS)` | evaluates `SUBJECT` within the `let`, behaving like `(let BINDINGS SUBJECT)` |
| `(with BINDING)` | evaluates `SUBJECT` within the `with`, behaving like `(with BINDING SUBJECT)` |
| `(parameterize PARAMS)` | evaluates `SUBJECT` within the `parameterize`, behaving like `(parameterize PARAMS SUBJECT)` |
| `(call-with BINDING)` | a function that enters `(with BINDING ...)` around each call of `SUBJECT` |
| `(call-parameterize PARAMS)` | a function that enters `(parameterize PARAMS ...)` around each call |
| `entry-point` | binds `SUBJECT` as the module's `__entry__`, and delivers it unchanged |
| anything else | the value of `DECORATOR` called on `SUBJECT` |

**Behaviour:** Applies one decorator to a subject form. A body-less
extent form, `let`, `with`, or `parameterize`, takes the subject as its
body, so the extent spans the subject's evaluation. The `call-` forms instead wrap the subject in a forwarding
function that establishes the extent per invocation and copies the
callable's metadata through `decorate-wraps`, which is
`functools.update_wrapper`. The wrapper is a plain function whatever
the subject is, a coroutine function included: write
[`coroutine-fn`](../runtime/functions.md#async) above the `call-` form,
not below it.
[`entry-point`](compile-entry-point.md) binds the
subject as the module's `__entry__`, the function the launcher calls
when the module runs as a program, and delivers it unchanged. Any other
decorator expression is evaluated and called on the subject.

New shape arms are added with [`extend-syntax`](compile-extend-syntax.md)
and are tried before the invocation arm.

**Examples:**

```koskari
@let [[count 0]]
def tick []:
  incr! count
  count
```

`tick` closes over a private `count`. See
[Decorators](../../guide/decorators.md) for the families and the timing
of each.
