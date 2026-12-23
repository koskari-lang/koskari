# Dynamic extents

An extent is the time during which a body is running. A form that owns
an extent usually has something to do when the body is entered and
something to do when it is left: release a lock, restore a setting,
close a file. A [demand call](#the-demand-extent) owns an extent with
nothing to do at either end: it sets what the code inside may do.

The forms that act on entering and leaving come in two families. They
differ in which ways of leaving and entering the body they respond to.

| Form | Entering | Leaving | Family |
|------|----------|---------|--------|
| [`try`](../reference/specials/compile-try.md) with `finally:` | nothing | runs the `finally:` body | local |
| [`with`](../reference/specials/with.md) | calls `__enter__` | calls `__exit__` | local |
| [`dyn-wind`](../reference/specials/compile-dyn-wind.md) | runs the before segment | runs the after segment | dynamic |
| [`dyn-with`](../reference/specials/dyn-with.md) | calls `__enter__` | calls `__exit__` | dynamic |
| [`parameterize`](../reference/specials/compile-parameterize.md) | binds the parameters | restores them | dynamic |

The local forms are Python's. They respond to the exits Python has: the
body completing, an exception, and a `return`, `break` or `continue`
that crosses the form. The dynamic forms respond to those and to the two
that Python's forms do not see: a continuation transfer, and a `yield`.

| The body is left or entered by | Local forms | Dynamic forms |
|--------------------------------|-------------|---------------|
| completion, an exception, `return`, `break`, `continue` | run | run |
| a continuation transfer out | do not run | run |
| a continuation transfer back in | do not run | run |
| a `yield`, and the step that resumes it | do not run | run |
| an `await` that suspends | do not run | do not run |

An `await` leaves nothing. A function suspended on one is still inside
every extent it had entered, and resumes inside them.

## Local exits

On a local exit the two families behave alike. A `dyn-wind` runs its
before segment, its body, and its after segment, and an exception from
the body passes through the after segment on its way out:

```koskari
def local-exit []:
    var log #[]
    try:
        dyn-wind:
            (log.append "body")
            (raise (ValueError "stop"))
        before:
            (log.append "before")
        after:
            (log.append "after")
    except [ValueError]:
        (log.append "caught")
    log

(local-exit)
;; => #["before" "body" "after" "caught"]
```

An after segment run because an exception is leaving the body runs as a
handler of that exception, as a `finally` block does in Python.
`sys.exc_info()` shows it there, a bare `raise` raises it again, and an
exception raised in its place carries it as `__context__`. Once the
segment is done the exception goes on out of the form. An after segment
run by a normal exit, a transfer or a `yield` handles nothing.

## Continuation transfers

Calling a continuation moves control from one place in the program to
another without returning through the code between them. The dynamic
extents between the two places are left and entered as the transfer
crosses them:

- extents the transfer leaves run their leaving action innermost first;
- extents the transfer enters run their entering action outermost first;
- each action runs with the extents outside its own form in place and
  nothing from its body.

An escape through two nested `dyn-wind` forms leaves the inner one, then
the outer one:

```koskari
def escape []:
    var log #[]
    call/cc:
        lambda [k]:
            dyn-wind:
                dyn-wind:
                    (k None)
                before:
                    (log.append "inner before")
                after:
                    (log.append "inner after")
            before:
                (log.append "outer before")
            after:
                (log.append "outer after")
    log

(escape)
;; => #["outer before" "inner before" "inner after" "outer after"]
```

A delimited continuation can be called more than once, and each call
enters a copy of the captured region. The `shift` below leaves the
`dyn-wind`, and each of the two calls of `k` enters it and leaves it
again:

```koskari
def twice []:
    var log #[]
    var r:
        reset:
            dyn-wind:
                (* 10 (shift k (+ (k 1) (k 2))))
            before:
                (log.append "before")
            after:
                (log.append "after")
    #[r log]

(twice)
;; => #[30 #["before" "after" "before" "after" "before" "after"]]
```

When an entering action raises during a transfer, its body was never
entered: nothing inside the form sees the exception, and the form's own
leaving action does not run. The extents the transfer had already
entered are left as for any exception, and the exception reaches the
call of the continuation.

A continuation captured inside an entering or leaving action while it
runs can be called for as long as that call of the action lasts: the
action is neither left nor entered again, and goes on from the capture.
Called once the call has returned, or after a `shift` made inside it
has taken it, the continuation finishes the action again and the form
goes on with what it held: an entering action enters the body, and a
leaving action leaves the form with its body's value, or with the
exception the body raised, which it handles again.

An action that a transfer ran returns to that transfer, which is no
part of a continuation captured inside it. Calling such a continuation
once the action is over raises `KoskariPromptUnreachable`. The error is
found while the continuation is being entered, as an error from a
`before` thunk run for the call is.

A `yield` cannot be written in a `dyn-wind` segment.
[`call/cc`](../reference/specials/compile-call-cc.md) and
[`shift`](../reference/specials/compile-shift.md) list the errors.

## Mixing Python's extents with dynamic extents

### `try` and `with` written in Koskari

A `finally:` body and a plain `with` are passed over by a transfer. The
examples use a manager that records its calls:

```koskari
class Noted []:
    def __init__ [self log name]:
        (set! self.log log)
        (set! self.name name)
    def __enter__ [self]:
        (self.log.append (+ self.name " enter"))
        self
    def __exit__ [self *: args]:
        (self.log.append (+ self.name " exit"))
        False
```

An escape through a `dyn-with`, a `with` and a `try` exits the
`dyn-with` only. The `with` manager stays entered and the `finally:`
body never runs:

```koskari
def escape-mixed []:
    var log #[]
    call/cc:
        lambda [k]:
            dyn-with [a (Noted log "dyn-with")]:
                with [b (Noted log "with")]:
                    try:
                        (k None)
                    finally:
                        (log.append "finally")
    log

(escape-mixed)
;; => #["dyn-with enter" "with enter" "dyn-with exit"]
```

A region that is entered again through its continuation holds copies of
its local forms. A copy is not entered a second time, since the transfer
runs nothing for it, but it does run its leaving action when the copy
exits locally. Below, the `shift` leaves the `dyn-wind` and passes over
the `with` and the `try`. The call of `k` enters the `dyn-wind` again,
and when the copy of the body completes, its `finally:` and its `with`
exit run on the way out:

```koskari
def resume-mixed []:
    var log #[]
    reset:
        dyn-wind:
            with [b (Noted log "with")]:
                try:
                    shift k:
                        (log.append "handler")
                        (k None)
                finally:
                    (log.append "finally")
        before:
            (log.append "before")
        after:
            (log.append "after")
    log

(resume-mixed)
;; => #["before" "with enter" "after" "handler"
;;      "before" "finally" "with exit" "after"]
```

`__enter__` ran once and `__exit__` ran once, but not around the same
stretch of the program: the manager stayed entered while the handler
ran, outside the body of the `with`. A continuation called twice would
run the `finally:` and the exit twice against one enter, and one never
called would run neither.

Choose by what the cleanup protects:

- a resource that must be released whenever control leaves the body, by
  any route, belongs in a `dyn-with` or a `dyn-wind`;
- a `with` or a `finally:` is enough in code that no continuation
  crosses, and it costs less;
- inside a `reset` whose continuation may be called more than once, a
  plain `with` enters its manager once and exits it once for each copy
  of its body, and a `dyn-with` enters and exits its manager around its
  first run and around each copy.

### Python code between two Koskari extents

Python code that Koskari calls has its own `with` blocks and `finally:`
clauses, and it may call back into Koskari.

A Koskari function called from Python returns an awaitable. Python code
that returns that awaitable has left its own blocks before the function
body runs. The Python functions in this section live in a module
`helpers.py` on `sys.path`, and the Koskari examples run after
`import helpers`:

```python
def guarded(log, fn):
    log.append("python enter")
    try:
        return fn()
    finally:
        log.append("python finally")
```

```koskari
def not-demanded []:
    var log #[]
    helpers.guarded log:
        lambda []:
            (log.append "body")
    log

(not-demanded)
;; => #["python enter" "python finally" "body"]
```

Wrapping the function in
[`demand`](demand-async-and-defer.md#demand-evaluation) makes the call
from Python run the body to completion, inside the Python block. The
body is then a nested evaluation: Koskari code, called by Python code,
called by Koskari code.

An exception raised in a nested evaluation leaves it as any exception
does. It passes through the Python frames, where an `except` clause may
handle it and each `finally:` and `with` runs, and then carries on
through the outer Koskari extents.

A `call/cc` continuation called in a nested evaluation leaves that
evaluation too. The dynamic extents inside it are left innermost first,
then the Python blocks between are unwound, then the transfer continues
through the outer evaluation's extents to the place the continuation
was captured:

```koskari
def through-python []:
    var log #[]
    call/cc:
        lambda [k]:
            helpers.guarded log:
                demand:
                    lambda []:
                        dyn-wind:
                            (k None)
                        before:
                            (log.append "before")
                        after:
                            (log.append "after")
    log

(through-python)
;; => #["python enter" "before" "after" "python finally"]
```

The transfer crosses the Python frames as an exception that is not an
`Exception`: an `except Exception:` clause does not see it, and a
`finally:` clause or a `with` block's exit runs as it passes. Python
code that catches `BaseException` and does not raise it again stops the
transfer, and the continuation's call returns to that Python code as a
handled exception would.

A delimited continuation does not reach across Python code. A `shift`
in a nested evaluation looks for its `reset` in that evaluation only,
and raises `KoskariPromptNotFound` when the `reset` is on the far side
of the Python frames. The continuation a `shift` captures cannot be
called from Python.

Python code can open a `parameterize` extent of its own with
`koskari.types.parameterize`;
[`parameterize`](../reference/specials/compile-parameterize.md)
describes it.

## Dynamic extents in generators

A generator's body does not run while the generator is suspended at a
`yield`, so a `yield` leaves the dynamic extents open around it, and the
step that resumes the generator enters them again. The value reaches the
consumer after the leaving actions have run.

```koskari
def counted [log]:
    dyn-wind:
        (yield 1)
        (yield 2)
    before:
        (log.append "in")
    after:
        (log.append "out")

def steps []:
    var log #[]
    for-each [x (counted log)]:
        (log.append x)
    log

(steps)
;; => #["in" "out" 1 "in" "out" 2 "in" "out"]
```

The before segment runs three times: when the body first reaches the
`dyn-wind`, and at each of the two steps that resume a `yield`. The
order among nested extents is a transfer's: a `yield` leaves innermost
first, and a step enters outermost first.

The local forms are passed over, as they are by a transfer. A `with`
stays entered across every `yield` in its body, and a `finally:` runs
when the generator's body leaves the `try`:

```koskari
def mixed [log]:
    dyn-with [a (Noted log "dyn-with")]:
        with [b (Noted log "with")]:
            try:
                (yield 1)
                (yield 2)
            finally:
                (log.append "finally")

def mixed-steps []:
    var log #[]
    for-each [x (mixed log)]:
        (log.append x)
    log

(mixed-steps)
;; => #["dyn-with enter" "with enter" "dyn-with exit" 1
;;      "dyn-with enter" "dyn-with exit" 2
;;      "dyn-with enter" "finally" "with exit" "dyn-with exit"]
```

A plain `with` in a generator is Python's behaviour: the manager is held
while the consumer runs. A `dyn-with` gives the resource back at each
`yield` and takes it again at each step.

Demand comes from the stepper too. A generator made inside a demand
call does not keep that call's extent: each step may suspend where the
code that steps it may. A demand generator, which `demand` makes from a
generator function, is a different kind of generator: it runs every
step in demand, whoever steps it. See
[demand and generators](demand-async-and-defer.md#demand-and-generators).

### The consumer's extents

A generator's extents and its consumer's are separate. The consumer's
extents stay entered while it steps the generator, and the generator's
are entered and left inside them at each step:

```koskari
def nested []:
    var log #[]
    dyn-wind:
        for-each [x (counted log)]:
            (log.append x)
    before:
        (log.append "consumer in")
    after:
        (log.append "consumer out")
    log

(nested)
;; => #["consumer in" "in" "out" 1 "in" "out" 2
;;      "in" "out" "consumer out"]
```

A `parameterize` in a generator is in effect for the generator's body
and not for its consumer: a `yield` takes the bindings out, and the next
step puts them back. A read in the generator of a parameter it has not
bound itself sees the binding of the code making the current step.

Each entering and leaving action runs in the extent of its own form, as
on a transfer. A `dyn-wind` segment does not see a `parameterize`
written inside that `dyn-wind`. It sees one written around the
`dyn-wind` in the generator, and for a parameter the generator has not
bound there, the binding a read in the generator's body sees.

### Who steps the generator

Every step enters the extents, whatever makes it: a `for-each`, `next`,
a send, a throw, a `yield-from` in another generator, or Python code.

```python
def collect(gen):
    return [value for value in gen]
```

```koskari
def python-steps []:
    var log #[]
    var seen (helpers.collect (counted log))
    #[seen log]

(python-steps)
;; => #[#[1 2] #["in" "out" "in" "out" "in" "out"]]
```

A Python generator that steps a Koskari generator keeps its own `with`
blocks entered across its own `yield` statements, as Python does, while
the Koskari generator's dynamic extents are left and entered at each
step.

A step reads the `parameterize` bindings of the code making it, from
Python as from Koskari. A `with parameterize(...)` block around one
`next` is seen by that step alone. The step of an async generator that
Python awaits takes its bindings when the await starts, and keeps them
until the step ends, however often it suspends.

```python
def step_twice(gen):
    with parameterize(width=1):
        first = next(gen)
    with parameterize(width=2):
        second = next(gen)
    return [first, second]
```

```koskari
(define-parameter width 0)

@demand
def widths []:
    while True:
        (yield width)

(helpers.step_twice (widths))
;; => #[1 2]
```

### Closing, throwing and dropping

A generator closed at a `yield` inside a dynamic extent is entered, has
`GeneratorExit` raised at the `yield`, and is left, so each action runs
once more:

```koskari
def closed []:
    var log #[]
    var g (counted log)
    (log.append (next g))
    (g.aclose)
    log

(closed)
;; => #["in" "out" 1 "in" "out"]
```

A throw enters the extents and then raises at the `yield`. A generator
dropped at such a `yield` is closed the same way, when Python finalizes
it: at once where no event loop is running, and by the loop's
asynchronous-generator hook where one is. An exception from an action
run during finalization has nowhere to go and is reported as Python
reports any exception in a finalizer.

### Actions that raise

An action that raises at a `yield` or at a step is raised at the
`yield`, as a throw is. A `try` in the body around that `yield` can
catch it, a `finally` or a `with` there runs, and a generator
delegating with `yield-from` at that point hands it to its delegate.
This differs from a transfer, where nothing inside the form sees an
entering action's exception.

A leaving action that raises at a `yield` does not hand the value to the
consumer, and does not run a second time for that exit. An entering
action that raises at a step leaves its form not entered: the forms
inside it are not entered either, and its own leaving action does not
run. Uncaught, the exception leaves the forms the step had already
entered and is raised by the step. Caught in the body, the body goes on
with the failing form not entered until a later step enters it.

When the step is a throw or a close, the action's exception replaces the
one the step carried and is raised from it, which is its `__cause__`. A
body that catches it during a close and yields again has ignored the
close.

### Continuations and generators

A `call/cc`, `let/cc` or `capture/cc` continuation captured inside a
generator holds the generator's body from the capture point, together
with the code that was stepping it. Calling it puts both back: the body
runs again from the capture point, and the code that made the step
takes what the body yields next at the step it was making then.

```koskari
def pair [box]:
    var n (call/cc (lambda [k] (begin (box.append k) 0)))
    (yield #["first" n])
    (yield #["second" n])

def twice []:
    var box #[]
    var out #[]
    for-each [x (pair box)]:
        (out.append x)
    when (< (len out) 4):
        ((box.pop) 1)
    out

(twice)
;; => #[#["first" 0] #["second" 0] #["first" 1] #["second" 1]]
```

The continuation is called after the generator has finished. The
`for-each` is back at its first step, and the generator yields both of
its values again with `n` as `1`.

A dynamic extent the body is inside is entered again at each step. A
continuation called in a later step than the one that captured it,
from inside the generator or outside it, leaves the extents of that
step and enters the body's own at the capture point: an `after` thunk
and a `before` thunk run for the call. Called in the step that captured
it, it leaves and enters only the extents between the call and the
capture point.

The same holds for a generator that delegates with `yield-from`, for a
capture inside the delegate, and for a capture inside the function of a
`map`, `filter` or another lazy iterator, or inside a generator that
feeds one.

A continuation resumes the flow of control, not the state of the
iterators it crosses:

- A generator has one body. Calling a continuation captured in it
  replaces the point the body was resting at, and a generator that had
  finished runs again from the capture point.
- A lazy iterator's sources stay where they are. A `zip` that held the
  first element of a row when the continuation was captured holds that
  element again, and takes the rest of the row from where its sources
  are now. An iterator that has since ended stays ended once the step
  the continuation resumed is complete.
- A continuation captured inside the `__iter__` of a lazy iterator's
  source makes `__iter__` return again. The lazy iterator takes the
  iterator it hands out in place of the one it had.
- Variables and the objects they name keep their present values, as
  with any continuation.

Three cases are refused:

- The generator or lazy iterator is in the middle of another step when
  the continuation is called. The error is the one a second `next` on
  it would raise.
- A lazy iterator no longer holds the sources it held at the capture: a
  `chain` that has gone on to its next iterable, or an iterator that
  was closed. The error is `ValueError`.
- The step in which the continuation was captured was made by Python,
  and has returned. The continuation is dead, as one whose evaluation
  has returned always is, and the call raises
  `KoskariContinuationDead`.

The first two are found while the continuation is being entered, as an
error from a `before` thunk run for the call is. The extent of the
call has been left by then, so its `after` thunks have run. The error
is raised inside the continuation, at the generator or lazy iterator
that refused: a `dyn-wind` the continuation entered outside that point
is left again, and one inside it is never entered.

A `shift` in a generator whose `reset` is outside it captures across the
generator when Koskari code is stepping it: a `for-each`, `next`, a
send, a throw, or a `yield-from` in another generator. The continuation
holds the generator's body from the `shift` and the code that was
stepping it, and the generator is finished until the continuation is
called. Each call enters a copy of the body, and the step that was
being made takes what the copy yields next:

```koskari
def numbered []:
    var n (shift k k)
    (yield #["first" n])
    (yield #["second" n])

def resumed []:
    var out #[]
    var k (reset (begin (for-each [x (numbered)] (out.append x)) "end"))
    (k 1)
    out

(resumed)
;; => #[#["first" 1] #["second" 1]]
```

An `abort` across a generator stepped that way leaves the generator's
dynamic extents, so a `dyn-wind` there runs its `after` thunk, and
finishes the generator.

When Python is stepping the generator, the `reset` is beyond that step,
and a `shift` or an `abort` raises `KoskariPromptUnreachable`. A `reset`
and its `shift` between two yields of one generator are unaffected.

## The demand extent

A [demand](demand-async-and-defer.md#demand-evaluation) call owns an
extent: the time during which the function it calls is running. Code
inside it, at any depth, may not suspend, apart from what an event loop
started inside it runs. Entering and leaving it run nothing.

A continuation transfer enters and leaves it as it does any dynamic
extent. A delimited continuation holds the extents opened inside its
`reset`. A demand call inside the `reset` is one of them, and goes with
every copy of the region. A demand call around the `reset` is not, so a
copy is in demand when the code that calls the continuation is:

```koskari
def ask []:
    (shift k k)
    (on-demand?)

def call-inside []:             ; the demand call is inside the reset
    (reset (demand-call ask))

def reset-inside []:            ; no demand call inside the reset
    (reset (ask))

var owned (call-inside)
var plain (demand-call reset-inside)

(owned None)                    ; True
(plain None)                    ; False
(demand-call plain None)        ; True
```

A `call/cc` continuation goes back to the place it was captured. A
transfer from inside a demand call to a place outside it leaves the
extent, and one back to a place inside enters it again.

## See also

- [`dyn-wind`](../reference/specials/compile-dyn-wind.md),
  [`dyn-with`](../reference/specials/dyn-with.md) and
  [`parameterize`](../reference/specials/compile-parameterize.md): the
  forms
- [`call/cc`](../reference/specials/compile-call-cc.md),
  [`reset`](../reference/specials/compile-reset.md) and
  [`shift`](../reference/specials/compile-shift.md): the transfers
- [I/O and effects](io-and-effects.md): `with` and `try`
- [Demand, async, and defer](demand-async-and-defer.md): calls between
  Python and Koskari
