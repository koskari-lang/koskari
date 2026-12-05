# Flattening iterator methods and collection

`(next it)` steps a Koskari generator on the caller's own evaluator.
`(it.send v)`, `(it.throw e)`, `(it.close)` and `(it.__next__)` on the
iterator `iter()` returns over the same generator, and `send`, `throw`,
`close` and `__next__` on a step awaitable, reach a C method written for
a Python caller. That method takes a context of its own and runs
`koskari_eval` on it, under the Koskari caller's C frame. The flattening
invariant (`koskari/lib/CLAUDE.md`, [../FLATTENING.md](../FLATTENING.md))
names that a bug. This document records how each path steps a generator
today, what a program sees go wrong on the paths that do not flatten,
and a design in which a native method is a chain of resumes: a Koskari
call of one makes the request `(next it)` makes, a heap class's Koskari
`__next__` is called on the caller's chain, and the instructions that
collect an iterable take their elements the same way. Section 4 is the
implementation plan.

The synchronous run behind those methods is intended. Koskari iterables
present immediate demand iteration through the standard iterator
methods so plain CPython code can use them; CPython code may use async
iteration instead. Both are boundary calls and both honour the demand
and async rules. The demand run is a convenience for a Python caller
and stays as it is. A Koskari caller always flattens, and no demand is
injected for it: the generator runs under the caller's own demand
state. The defect is a Koskari caller reaching the Python entry.

Nothing here is implemented. Every statement about behaviour comes from
reading the code; nothing was run. The statements that rest on reading
alone are listed under "Not run".

**See also:** [../FLATTENING.md](../FLATTENING.md) (the rollup this
changes), [dynchain-unification.md](../archive/dynchain-unification.md) (sections
2, 4.4 and 4.9, and rule D16), [yield-from-close.md](../archive/yield-from-close.md)
(the close of a delegate, which needs the same close request),
[generator-return-value.md](generator-return-value.md),
[resumable-reads.md](resumable-reads.md) (section 7, the UNPACK and
star-call rows over the same iterator),
[../EVALUATOR.md](../EVALUATOR.md) (sections 7.2 and 8.2).

## 1. Current implementation

### 1.1 The objects

| Object | Type, file | Python surface | Evaluator surface |
| --- | --- | --- | --- |
| A generator | `koskari.lib.AsyncGenerator`, `KosPyAsyncGen`, `iter.c` | `__anext__`, `asend`, `athrow`, `aclose`, each returning a step awaitable; `__iter__` returning the Python iterator | iter suite: `agen_iter_step`, `agen_iter_throw`, `agen_iter_close`, `agen_iter_finish`, `agen_iter_pyctx`, `agen_iter_busy` |
| A step awaitable | `koskari.lib.async_generator_asend`, `KosIterStepper`, `iterate.c` | `send`, `throw`, `close`, `__next__` (`tp_iternext`), the send slot | await suite: `stepper_await_kind` |
| The Python iterator | `koskari.lib.Iterator`, `KosPyIter`, `iterate.c` | `send`, `throw`, `close`, `__next__` (`tp_iternext`) | iter suite forwarding to its provider: `pyiter_ki_step`, `pyiter_ki_throw`, `pyiter_ki_close`, `pyiter_ki_finish`, `pyiter_ki_busy` |

A generator has no `send`, `throw`, `close` or `__next__` of its own.
The TODO entry's "generator's stepper" is the step awaitable.

Every transform (`map`, `filter`, `zip`, the `koskari.itertools` set)
uses the same two adapters: its `tp_iter` is `KosIterAdapt_PyIter` and
its `__anext__` is `KosIterAdapt_Anext`. What follows for a generator
holds for a transform, with the transform's callback in place of the
generator's body.

### 1.2 Paths that step on the caller's evaluator

- **`(next it)`, `(next it default)`.** `OBJECT_NEXT`, `VAR_NEXT` and
  `FAST_NEXT` (`opcode/OBJECT_NEXT.c`) pop the iterator and call
  `KosContext_NextResume` (`eval.c`) with `kos_next_resume_kind` or
  `kos_next_default_resume_kind` (`eval/eval_iter.c`) and the iterator
  as the resume's owned state. `kos_iter_request_set_next`
  (`evaluated.h`) classifies the iterator; one with an iter suite is a
  provider. `kos_iter_fetch` (`eval/eval_iter.c`) steps it through
  `kos_iter_step_provider` (`eval.c`), which calls `ki_step` with the
  running context. For a `KosPyIter` that is `pyiter_ki_step`, which
  forwards to the generator's `agen_iter_step`. `agen_iter_drive`
  (`iter.c`) marks the generator busy and attaches its span to the
  running chain (`kos_dyn_gen_install`, or
  `kos_dyn_gen_install_bootstrap` for the first step,
  `dynchain/dyn_gen.c`). The install takes `KOS_FRAME_DEMAND` from the
  frame below the attach point (`kos_dyn_gen_inherit_demand`), so the
  generator runs under the consumer's demand state.
  `kos_iter_route_status` (`eval.c`) sets the resume on the calling
  frame. The generator's yield freezes the span and
  `iter_deliver_to_resume` hands the element to that resume, which
  pushes it and threads on. The end reaches the resume as NULL with
  StopIteration pending, carrying the generator's return value.
- **`for-each`, `yield-from`.** The `ITER_NEXT` family
  (`KOS_ITER_STEP`) and `opcode/YIELD_FROM.c` step a provider the same
  way, with their own resumes.
- **`(g.__anext__)`, `(g.asend v)`, `(g.athrow e)`, `(g.aclose)`.** The
  call returns a step awaitable, and a call result is awaited where it
  arrives. The awaitable's type carries the await suite, so the await
  is a code-less frame whose resume is `stepper_await_resume`
  (`iterate.c`). For an awaitable not yet started it moves the provider
  out of the awaitable, binds a request to it, and calls
  `KosContext_NextResumeRequest` or `KosContext_ThrowResumeRequest` with
  `kos_astep_resume_kind` or `kos_aclose_resume_kind`
  (`eval/eval_iter.c`). The generator's span attaches above that
  code-less frame, and the kind returns the element from it
  (`RESULT_FRAME_RETURN`), raises StopAsyncIteration at the end, or
  returns None for a close.

### 1.3 Paths that run a second evaluator

**The Python iterator's methods.** `pyiter_iternext`, `pyiter_send`,
`pyiter_throw` and `pyiter_close` (`iterate.c`) go through
`pyiter_step`, which refuses a re-entrant step (`running`, ValueError
"generator already executing"), to `pyiter_step_run`:

1. The context is the provider's own when its suite has `ki_pyctx`. For
   a generator that is `agen_iter_pyctx`: a context created on the
   first step from Python and kept for the generator's life. Otherwise
   the adapter creates one (`iterate_acquire_context`).
2. `iterate_suite_step` asks `ki_busy`, then calls `ki_step` against
   that context between `KosContext_EvalEnter` and `KosContext_EvalExit`.
   The generator's span is now on that context.
3. `KOS_FRAME_DEMAND` is forced onto the installed frame.
4. `koskari_eval(gen->ctx, ...)` runs it. A send or throw into a
   generator goes in through the eval's send and throw arguments.
5. A yield is the method's return value. A return raises StopIteration
   with the return value and releases the adapter
   (`pyiter_finish_exhausted`). An await under the demand bit is turned
   into `KoskariSyncViolation` inside the eval (`eval_event_await`,
   `eval.c`).

`pyiter_close` throws GeneratorExit through the same step. A yield in
answer releases the adapter and raises RuntimeError "generator ignored
GeneratorExit". The release (`pyiter_release_state`) calls the
provider's `ki_close`, which for a generator is `KosPyAsyncGen_Teardown`
(`iter.c`): a further GeneratorExit close through `kos_close_drive`
(`eval/eval_iter.c`), which is one more `koskari_eval`.

**The step awaitable's methods.** `stepper_send`, `stepper_throw`,
`stepper_iternext` and the send slot (`iterate.c`) go through
`stepper_iternext` to `stepper_drive`, which takes a context by the same
rule and calls `koskari_eval(st->ctx, ...)`. No demand bit is forced.
An await inside the step leaves the eval as `KOS_RES_AWAIT`; the method
returns what the awaitable yielded and marks itself `awaiting`, and the
next send resumes that awaitable (`stepper_resume_await`) before it
re-enters the eval. A yield of the generator completes the step by
raising StopIteration carrying the element (`stepper_finish_yield`).
`stepper_close` closes a step left mid-await through its context
(`stepper_abandon_drive`, `kos_close_drive`), and otherwise calls the
provider's `ki_close`, the teardown above.

### 1.4 How a Koskari call reaches those methods

`(it.send v)` is a `CALL_ATTR`. `resolve_named_attr_slow`
(`eval/eval_cache.c`) finds `send` on the type and returns it unbound,
with the receiver as the first argument, because the descriptor's type
has `Py_TPFLAGS_METHOD_DESCRIPTOR` (`is_plain_instance_method`).
CPython's method descriptor and slot wrapper types both have it.
`kos_call_dispatch` (`eval/eval_call.c`) runs `kc_vinstall` for a
callee whose type has a call suite (`KosCallable_CheckSlots`,
`callable.h`) and calls anything else with `PyObject_Vectorcall`. A
CPython method descriptor has no call suite, so the C method runs as it
does for a Python caller. `(var f it.send)` binds a CPython builtin
method, and `(f v)` reaches the same C function.

A step awaitable reaches Koskari code un-awaited only as a value that is
not a call result: an argument passed from Python, an item of a
container, an attribute. `tests/reproducers/scripts/generator_self_close.ki`
does this with `box[0]`.

The behaviour is the same on master.

## 2. The problem

### 2.1 The Python iterator's `send`, `throw`, `close`, `__next__`

The defect class is one program giving two results depending on how it
names the same step: `(next it)` and `(it.__next__)` are the same
request on the same object.

1. **An await in the generator raises `KoskariSyncViolation` under an
   async caller.** `pyiter_step_run` forces `KOS_FRAME_DEMAND`, which
   is the intended run for a Python caller, and a Koskari caller
   reaches the same function. A body that awaits, a `dyn-wind` before or after segment
   that awaits, a `dyn-with` whose enter or exit hands back an
   awaitable, and a transform callback that awaits, all raise
   "async suspension is not allowed in demand_sync" at the await.
   Through `(next it)` the same generator suspends the caller and
   resumes (`tests/reproducers/test_pyiter_flatten.py`,
   `test_pyiter_suspends_off_demand_path`;
   `tests/reproducers/test_wind_across_yield.py`,
   `test_re_entry_under_an_async_consumer_suspends`). The Python-called
   half is tested (`test_pyiter_from_python_unchanged`,
   `test_re_entry_under_a_python_step`,
   `test_wind_out_under_a_python_step`); the Koskari-called half follows
   from the code and has no test.
2. **`close` cuts a cleanup that awaits.** `(it.close)` throws
   GeneratorExit under the forced demand bit, so a `finally` that awaits
   raises `KoskariSyncViolation` out of `close`, and the rest of that
   cleanup does not run. `(g.aclose)` on the same generator completes
   it.
3. **The generator reads parameters from its own context.** The
   context `agen_iter_pyctx` creates starts from the parameterize cells
   in force at the first step from a Python method
   (`KosContext_Snapshot`, `eval/eval_context.c`) and is kept. A later
   `(it.send v)` under a different `parameterize` runs the body against
   the first step's cells. `(next it)` runs it on the caller's chain,
   under the caller's cells (`test_pyiter_sees_parameterize`).
4. **Each call is one more evaluator on the C stack.** `koskari_eval`
   counts it against the eval nesting limit (`kos_eval_check_nesting`,
   `eval.h`; 200 under Emscripten) and against CPython's C recursion
   count (`kos_recursion_enter`). Generators that step each other
   through these methods raise RecursionError at a depth where the same
   chain through `(next it)` is bounded by the frame depth limit alone.
5. **The re-entry error depends on the outer step.** A body that calls
   `(it.send v)` on its own iterator gets ValueError "generator already
   executing" when the outer step is a Python method (`running` is set
   on the adapter), and RuntimeError "async generator already being
   iterated" when the outer step is a flattened `(next it)` (the
   adapter's flag is clear, and `iterate_suite_step` meets the
   provider's `ki_busy`).

### 2.2 The step awaitable's `send`, `throw`, `close`, `__next__`

No wrong result is known against the Python coroutine protocol for
`send`, `throw` and `__next__`: the method returns what an inner
awaitable yields and raises StopIteration with the element when the
step completes, which is what a Python caller stepping the awaitable
sees. Items 3 and 4 above apply unchanged, since the step runs on the
generator's own context under a nested `koskari_eval`.

One wrong result follows from the code for `close`: on an awaitable not
yet started, `stepper_close` calls `ki_close`, the synchronous
teardown. `kos_close_drive` cannot honour an await in the cleanup; it
frees the chain and reports RuntimeError "async generator ignored
GeneratorExit" as unraisable. `(st.close)` returns None with the
cleanup cut short, where `(g.aclose)` completes it.

The path contradicts the model in
[dynchain-unification.md](../archive/dynchain-unification.md) section 2, whatever
its results. A step awaitable handled by Koskari is a call, and an await
inside it is a release of the calling thread. Stepped by hand under a
second evaluator, the generator's await comes back to the Koskari
caller as the return value of `send`: a transfer at an await.

### 2.3 Other entries that run a second evaluator under a Koskari caller

These are the same defect class, and the rule that a Koskari caller
always flattens covers them. Sections 3.9 and 3.12 say what each
takes.

| Entry | Reached from Koskari by | Wrong result |
| --- | --- | --- |
| `coroutine_send`, `coroutine_throw`, `coroutine_iternext`, the send slot, `coroutine_demand` (`coro.c`, through `coroutine_step`) | a method call on a `Coroutine` held as a value. A Koskari call of a Koskari function makes no `Coroutine`; one exists when Python made the call | none known against the coroutine protocol; item 4 applies |
| `demand_call`, `demand_apply` (`demand.c`, through `demand_run_koskari`), bound as `demand-call` and `demand-apply` in `koskari/bootstrap/__init__.py` | an ordinary call | none known for the value: demand refuses suspension on either route. Item 4 applies. A `shift` in the callee to a `reset` in the caller crosses a context boundary here and does not through `(demand f)`; not traced |
| `kos_close_drive` from `ki_close` (`KosPyAsyncGen_Teardown`) | the `yield-from` failure path closing a Koskari delegate (`opcode/YIELD_FROM.c`); a transform's close of its sources | a delegate's cleanup that awaits is cut and reported as unraisable; recorded in [yield-from-close.md](../archive/yield-from-close.md) |
| the same teardown from a finalizer or a dealloc | no Koskari frame is calling | none: no caller exists to flatten onto |
| UNPACK and star-call over a generator | `PySequence_Fast` / `PySequence_Tuple` through `tp_iter` and `tp_iternext` | item 1; recorded in [../FLATTENING.md](../FLATTENING.md) and [resumable-reads.md](resumable-reads.md) section 7 |

## 3. Design

### 3.1 Receivers and sites

An iterator is used at two kinds of site. A request asks for an
element: `next`, `for-each`, `yield-from`, and the instructions that
collect (section 3.9). A call by name invokes `send`, `throw`, `close`
or `__next__` as an attribute of the receiver.

| Receiver | Request | Call by name |
| --- | --- | --- |
| Koskari generator | provider; flattens today | has none of the four; `asend`, `athrow`, `aclose` return a step awaitable, awaited on the chain today |
| The Python iterator over a provider (`iter(g)`, `iter(transform)`) | provider, forwarding; flattens today | second evaluator today; sections 3.5 and 3.6 |
| Transform | provider; flattens today | its `iter()` is the Python iterator above |
| Step awaitable | not an iterator to a request; awaited on the chain today | second evaluator today; section 3.8 |
| Heap class whose `__next__` or `__anext__` is a Koskari function | CPython's slot wrapper calls the method through Python; section 3.7 | an ordinary Koskari method call |
| CPython sync iterator | `tp_iternext`, in hand | a plain Python call |
| CPython async iterator | `__anext__` stepped once, eagerly, then a suspension | a plain Python call |
| Heap class with Python methods | as the CPython iterators | a plain Python call |

The last three rows need no work: nothing in them calls from Koskari
into Koskari.

### 3.2 The resume chain

Every piece below is built from the resume a frame carries
(`KosResumeKind`, `dynchain.h`; the contract is in `eval.h`).

- A frame, bytecode or code-less, has one resume: a kind, static and
  shared, and a `void *` state.
- A resume takes one delivery: an owned value, NULL with an exception
  pending, or NULL with nothing pending for a cold start. The frame's
  resume is cleared before the kind's `fn` is entered
  (`kos_eval_resume_live`, `eval_step_resume_take`, the frame-parent
  arm of `kos_return_deliver`), so `fn` owns the state and releases it
  or hands it to the next resume.
- A delivery arrives in hand (an entry answers RETURN with no resume
  set, and `RESULT_ENTRY` hops into `fn`), from a callee frame's
  return, from a flattened producer's yield or end as a RESUME answer,
  staged in the pending slot for the prologue, or as a failure the
  raise walk offers to the live frame's resume.
- `fn` threads on, makes another request and ends in `RESULT_ENTRY`
  with any kind, its own included, completes a code-less frame with
  `RESULT_FRAME_RETURN`, or declines with `EVAL_RAISE`. A request that
  fails before it defers raises with no resume set, and the caller
  still owns the state.
- `settle` is 1 for a kind that takes a call's result, which the
  evaluator awaits before `fn` sees it, and 0 for a kind whose delivery
  is data. Every iteration kind is 0.
- `clear` runs when a resume is dropped with no delivery: a frame
  teardown, a transfer arriving at the frame. `clone` runs at a
  continuation capture (`kos_dynframe_clone`) and again at each
  application (`xfer_goal.c`), since the template keeps its own state;
  a NULL clone refuses the capture. `traverse` shows an owned object to
  the cyclic collector. `throw_kind` is used by
  `KosContext_ThrowAtYield` alone.

A native operation is a chain of such steps. Each step delivers,
raises, or sets the next resume and makes a request. The steps share
the threading signature of an instruction handler, so the chain is
reached and left by tail call. Suspension, await, unwinding and
continuation capture are the evaluator's, stated once; no step has a
suspend path of its own.

### 3.3 Two mechanisms

- **Requests** go through `kos_iter_fetch`, keyed by the kind bound
  into the request (`kos_iter_request_set_next`). A receiver joins by
  being classified into a kind.
- **Calls by name** go through the call core. `kos_resolve_named_attr`
  hands a method descriptor to the core unbound with the receiver
  first, and `kos_call_dispatch` runs `kc_vinstall` for a callee whose
  type has a call suite. A method flattens by being such a callee.

No opcode, no compiler change, no branch in `kos_call_dispatch`, no
field on `KosContext`, `KosDynFrame` or `KosIterSlots`.

### 3.4 The native method type

One static evaluated type, working name `KosNativeMethod`. An instance
is a method written as a chain.

- Instance: `name` (an interned str), a doc string, `entry` (a
  `const KosResumeKind *`, the first step of the chain), and the C
  function a Python caller reaches, which is today's method body.
- `tp_flags` include `Py_TPFLAGS_METHOD_DESCRIPTOR`, which is what
  makes `CALL_ATTR` hand the instance to the dispatch with the
  receiver first and no bound object allocated.
- `kos_call.kc_vinstall`, one function for every instance:
  1. check the receiver's type and the argument count;
  2. `KosContext_InstallNativeFrame` with `entry` and the receiver as
     owned state; a tail call reuses the caller's frame there;
  3. stage the argument as the delivery (`KosContext_StageDelivery`)
     and answer `EVAL_REPROLOGUE`, the `KosContext_CallInto` outcome
     the install contract lists.
- The call carries the receiver and one value. `send` stages its
  argument, `__next__` and `close` stage None, and `throw` normalizes
  its arguments to an exception instance (`KosExc_NormalizeThrowArgs`)
  and stages that.
- `tp_call` and the Python vectorcall reach the C function.
  `tp_descr_get` returns the instance for a class read and a bound
  method otherwise (section 3.11).

A code-less frame carries the call because the result belongs to the
call site: an operand push, a tail position, a native caller's resume.
The frame returns its value through `kos_return_deliver` to whichever
made the call. It carries the caller's demand bit, and a generator
installed above it takes the bit from it, so an await in the generator
suspends an async caller and raises `KoskariSyncViolation` under a
demand caller, as `(next it)` behaves.

### 3.5 Provider verbs

Written once, over any provider, in `eval/eval_iter.c`.

Three entry kinds. The state is the receiver, the delivery is the
staged value. Each binds a request on the receiver and follows
`stepper_await_resume`:

- **step** (`send`, `__next__`): `req.send` is the value;
  `KosContext_NextResumeRequest` with the sync step kind.
- **throw**: `KosContext_ThrowResumeRequest` with the sync step kind.
  When the answer is `KOS_RES_RESUME` with StopIteration pending, the
  provider was already finished and took nothing; the pending end is
  replaced by the exception thrown.
- **close**: a new GeneratorExit instance, `KosContext_ThrowResumeRequest`
  with the sync close kind. A request that raises GeneratorExit before
  it defers returns None from the frame.

Each ends as `stepper_await_resume` ends: release the receiver when the
request raised before it deferred, `RESULT_REPROLOGUE` for a REPROLOGUE
answer, `RESULT_ENTRY` otherwise. An entry kind's clear and traverse
are a `Py_DECREF` and a `Py_VISIT` of the receiver, since no step is in
flight until the request is made.

Two finishing kinds beside `kos_astep_resume_kind` and
`kos_aclose_resume_kind`, sharing their bodies and
`kos_next_state_clear`, `kos_resume_clone_object` and
`kos_next_state_traverse`:

- **sync step kind.** Finish the provider, release the state, return
  an element from the frame. At the end raise the pending StopIteration
  as it stands; a pending StopAsyncIteration becomes StopIteration; any
  other failure propagates.
- **sync close kind.** The end or a GeneratorExit returns None; an
  element raises RuntimeError "generator ignored GeneratorExit", with
  the provider finished as exhausted.

Semantics this fixes:

- A verb on a provider with a step in flight raises the provider's own
  refusal, RuntimeError "async generator already being iterated", as
  `(next it)` does. The entries carry no busy test. A Python method's
  step of the Python iterator on the C stack is the one exception: the
  adapter's own `ki_step` and `ki_throw` refuse with ValueError
  "generator already executing" while `running` is set, as its Python
  methods do (`test_body_closing_its_own_iterator`).
- `(return v)` reaches the caller of `send` as `StopIteration(v)` when
  the end arrives through the chain.
- A throw into a finished iterator raises what was thrown.

### 3.6 Installing on the Python iterator

Four instances on `KosPyIterType`: `send`, `throw`, `close`,
`__next__`, with the Python side `pyiter_send`, `pyiter_throw`,
`pyiter_close` and `pyiter_iternext`. `tp_iternext` stays
`pyiter_iternext`.

`KosPyIter` is a provider whose suite forwards to what it wraps, so
the request is made on the adapter and `pyiter_ki_finish` applies the
wrapped provider's own recycle rule. The entries need no code specific
to the adapter, and the one install covers the iterator over a
generator and over every transform.

`pyiter_step_run` and its forced `KOS_FRAME_DEMAND` stay as the Python
side.

The type lists the four in its methods table, `__next__` with
`METH_COEXIST`, so `PyType_Ready` makes a method descriptor for each.
`KosNativeMethod_Install` then stores a native method over each
descriptor and keeps the descriptor as its Python side, followed by
`PyType_Modified`. A store over a key the dict already holds leaves the
dict's storage as it was. `KosNativeMethod_Uninstall`, called from the
unit's clear, puts the descriptor back, so a static type whose dict
outlives the module is left as `PyType_Ready` made it. Question 4 is
answered by this: after, over the type's own entries.

The `iter` special (`OBJECT_ITER`) hands a provider back as it is, so
`(iter g)` in Koskari is the generator, which has none of the four
methods. A Python iterator reaches Koskari code when Python made it or
when the code calls the builtin `iter` as a value.

### 3.7 Heap classes with Koskari methods

A fourth request kind beside provider, Python sync and Python async:
the element comes from calling the type's `__next__` or `__anext__`
through `KosContext_CallMethod` with the step's resume. The method's
frame is installed on the caller's chain, its return is the element,
and StopIteration or StopAsyncIteration raised from it is the end.

Classification is where the metatype guides:

- **A heap subclass of an adopter** is laid out as a
  `KosEvaluatedHeapTypeObject`. An iteration kind is recorded beside
  `kos_call_kind`: INHERIT, KOS for a Koskari `__next__` or
  `__anext__`, PY for any other override. `evaluated_meta_classify`
  sets it in `tp_new` and `evaluated_meta_setattro` sets it again when
  one of the names is set or deleted, as for `__call__`.
- **A plain Python class** has no metatype. The call core resolves the
  same case for `__call__` with `KosInstanceCall_Check` and
  `kos_instance_call_target`; the request's classification makes the same
  lookup for `__next__`. Question 5.

A `for-each` region sets its request once, so it classifies once. A
`next` request classifies per call.

### 3.8 The step awaitable

Four instances on `KosIterStepperType`: `send`, `throw`, `close`,
`__next__`, with the Python side `stepper_send`, `stepper_throw`,
`stepper_close` and `stepper_iternext`. `tp_iternext` and the send slot
stay for Python and for asyncio.

The entries read the awaitable's state as `stepper_await_resume` reads
it:

| State | Entry |
| --- | --- |
| `running` | ValueError "generator already executing" |
| spent (no provider) | the reuse error (`stepper_set_reuse_error`); `close` returns None |
| not started | the priming rules of `stepper_send` and `stepper_throw` are applied to the fields, the provider moves to the next resume's state, the awaitable is spent, and the request is made as in section 3.5 |
| started by another owner (`started` or `awaiting`) | question 2 |

Two finishing kinds render the completed step in the coroutine
protocol, as `stepper_finish_yield` and `stepper_finish_exhausted`
render it:

- **protocol step kind**: an element raises StopIteration carrying it;
  the end raises StopAsyncIteration with the payload rule of
  `astep_resume`; an `athrow` that found the provider finished raises
  StopIteration.
- **protocol close-step kind**: the end or the GeneratorExit coming
  back raises StopIteration; an element raises RuntimeError "async
  generator ignored GeneratorExit".

`close` on an awaitable not started makes the sync close request of
section 3.5 against the provider and returns None.

A Koskari `send` on a step awaitable then never returns an inner
awaitable's yield. The await releases the calling thread and `send`
completes when the step does. Question 1.

### 3.9 The collector

The instructions that materialise an iterable are listed in
[resumable-reads.md](resumable-reads.md) section 7: the UNPACK family,
the star-call family, `PAIR_SPLICE`, `COMBINE_ARGS` and the two
`BUILD_LIST_EXTEND` instructions. They become a chain on the
instruction's own frame:

1. the handler makes the first request with the collector kind;
2. the kind's `fn` takes an element, finishes the provider's step as
   `next_step_deliver` does, appends, and makes the next request with
   its own kind through `RESULT_ENTRY`;
3. at the end it reads the instruction's arguments, performs the
   instruction's action on what was collected, and threads on.

The instruction does not run a second time.

The kind takes its delivery as it is and owns its state. The state is
the list being filled.

**Contract under a multi-shot continuation.** A continuation captured
during the collection and applied more than once gives each
application the elements collected before the capture. A collection in
progress is an intermediate value of one instruction, as the arguments
already evaluated in `(f a b (shift k ...))` are. The kind's clone
copies the list. It runs at the capture and at each application, so
the first application costs two copies; a collection no continuation
crosses costs none. The contract covers the list alone: a generator
outside the captured extent is shared, and a second application reads
on from where the first left it.

The collector needs the list, the iterator and the instruction, and a
resume's state is one pointer. The `next` kinds leave an operand on
the stack under the halt, and the `for-each` kinds carry the
instruction as their state. Question 6.

### 3.10 The boundary entry

One function that runs a chain entry to completion on a context of its
own: acquire the context, install the native frame with the entry and
its state, stage the delivery, run `koskari_eval`, and render the
outcome for the Python caller. With it a native method is its entry
alone, and the C bodies kept as the Python side in sections 3.6 and
3.8 are removed. Forcing `KOS_FRAME_DEMAND` for a sync method is that
function's job, in the one place.

It comes last, after the chains exist to be run.

### 3.11 Bound methods (`func.c`)

`KosBoundMethod_New` accepts the method type as a third test after
`KosFunction_CheckExact` and `KosDemand_Check`. `(var f it.send)` then
binds a `KosBoundMethod`, whose install (`kos_vinstall_boundmethod`)
injects the receiver through `KosContext_CallMethod` and reaches the
same install, and whose Python vectorcall reaches the C function.

### 3.12 Other entries

The same method type serves each. They follow the work above, each as
its own change.

- **`Coroutine.send`, `throw`, `__next__`, `demand`** (`coro.c`). A
  fresh coroutine is taken with `KosCoroutine_TakeFresh`. `send`,
  `throw` and `__next__` install a code-less frame whose resume raises
  StopIteration carrying the frame's return value. `demand` installs
  one marked `KOS_FRAME_DEMAND` whose resume returns the value. A
  started coroutine is the case of question 2.
- **`demand-call`, `demand-apply`** (`demand.c`). Each becomes an
  instance, as `apply` is a native callable (`kos_vinstall_apply`,
  `utils.c`). The flattened call still runs under demand: the caller
  asked for it.
- **A delegate's close from `yield-from`.** The close request of
  section 3.5 is the piece [yield-from-close.md](../archive/yield-from-close.md)
  asks for in its KosIter kind.
- **A finalizer's or a dealloc's teardown.** Stays. No Koskari frame
  is calling.
- **`KosMemoizedRef`'s getter.** Called on the demand path today
  (`ref_demand_wrap`). A read that flattens and may suspend is the
  subject of [resumable-reads.md](resumable-reads.md).

### 3.13 What stays untouched

- `kos_call_dispatch`, every CALL handler, the method cache.
- `OBJECT_NEXT` and its twins, `ITER_NEXT`, `YIELD_FROM`,
  `KosContext_NextResumeRequest`, `KosContext_ThrowResumeRequest`,
  `kos_iter_route_status`.
- `iter.c`: the generator's suite, its busy mark, its teardown.
- `dynchain/`: the generator install, freeze and winding.
- `stepper_await_resume` and the two awaited-step kinds.
- Every Python-called method body, until section 3.10.
- The bytecode and the `.kio` ABI, until the collector, which changes
  handlers and no instruction.

### 3.14 Hot-path cost

By code reading:

- A call whose callee is a `KosFunction`, a Demand, a continuation or a
  plain Python callable executes the instructions it executes today.
  The method type is one more callee behind `KosCallable_CheckSlots`.
- Sections 3.4 to 3.6 and 3.8 edit no instruction handler.
- Section 3.7 adds an arm to `kos_iter_fetch` and a test to
  `kos_iter_request_set_next`.
- Section 3.9 rewrites the collecting handlers.
- `KosBoundMethod_New` gains one compare after its two existing tests.

By measurement, with the baseline taken before the edit:
`tox -qe perf -- -- --log <file>` over the churn kernels, comparing
instruction counts per kernel. Sections 3.7 and 3.9 are the ones a
kernel can move.

A Koskari `(it.send v)` costs one code-less frame and one pass of the
prologue for the staged delivery, where it cost a context acquire and
a `koskari_eval` entry and exit.

### 3.15 Tests

In `tests/reproducers/`, beside `test_pyiter_flatten.py` and
`scripts/pyiter_flatten.ki`, in-process, the Koskari caller in the
script and the assertions in Python.

The Python iterator, Koskari caller:

1. `send` delivers the value as the yield's value; the send that ends
   the generator raises StopIteration.
2. `send` at a yield inside a `dyn-wind` runs the before segment, then
   delivers.
3. A before segment that awaits at the re-entry a `send` makes suspends
   an async caller and the value is delivered afterwards. This fails
   today with `KoskariSyncViolation`.
4. The same under `demand_call` raises `KoskariSyncViolation`.
5. `throw` is raised at the yield, after the before segment; a throw
   into a finished generator raises the exception thrown.
6. `close` runs a `finally`, returns None, and returns None again on a
   closed iterator; a `finally` that awaits completes under an async
   caller; a body that yields under GeneratorExit raises RuntimeError.
7. `(var f it.send)` then `(f v)` gives the result of test 3.
8. `(it.__next__)` under `parameterize` reads the caller's value on
   every step, the first included.
9. A body that sends to its own iterator raises the provider's
   RuntimeError, under a Koskari outer step and under a Python one.
10. `(it.__next__)` over `(iter (map f xs))` with an `f` that awaits
    suspends an async caller.
11. A generator ending with `(return v)` raises `StopIteration(v)` from
    `send`.
12. A continuation captured in the body across a `send` and applied
    twice.

A heap class with Koskari methods:

13. `(next obj)` and a `for-each` over an instance whose `__next__`
    awaits suspend an async caller.
14. Setting `__next__` on the class after creation changes the route.

The step awaitable, Koskari caller, the awaitable passed in from Python:

15. `send` on an `__anext__` awaitable not started raises StopIteration
    carrying the element; at the end, StopAsyncIteration.
16. The same over a body that awaits suspends an async caller.
17. `close` on one over a generator whose `finally` awaits completes
    the cleanup and returns None.
18. A spent awaitable raises the reuse error; a running one, ValueError.

The collector:

19. Unpack, a star call and a splice over a generator whose body
    awaits suspend an async caller.
20. A continuation captured in the generator during a collection and
    applied twice gives each application the same leading elements.

From Python, unchanged, already held by
`tests/reproducers/test_asyncgen_protocol.py` (`TestDemandGenParity`),
`test_pyiter_from_python_unchanged`, `test_generator_self_close.py` and
`TestWindAcrossYieldSyncSteps` / `TestWindAcrossYieldDemand` in
`test_wind_across_yield.py`. One added test that `type(it).send`,
`it.send.__self__`, `it.send.__name__` and `repr(it.send)` answer.

Gates: `make test`; `make test-native`, `make test-asan`,
`make test-valgrind`; `make test-pyversions` for the type dict
contents across 3.9 to 3.14.

### 3.16 Alternatives

- **One send.** `next` is a send of None, `throw` is a send of NULL
  with the exception pending, `close` is a throw of GeneratorExit. That
  is the resume contract applied to a provider, and it would merge the
  three entry kinds, `ki_step` with `ki_throw`, and the two request
  entries; a throw by name would install the frame, set the exception
  and answer RAISE. The finishing kinds stay two, since `close` differs
  in how the answer is read. One cost: a failure that reaches the frame
  before the request is made, a signal taken by a poll for one, is
  indistinguishable from a throw and would be thrown into the
  generator; a throw-flavoured kind over the same body keeps them
  apart. Set aside, to be judged against the finished code of sections
  3.4 to 3.8.
- **An install and a Python worker per instance.** The earlier draft.
  Each of fourteen instances carries its own install. Replaced by the
  entry kind and the one shared install.
- **A test for these C functions in `kos_call_dispatch`.** One compare
  on every plain Python call. Rejected: hot path.
- **A compile-time rewrite of `(X.send v)` to an instruction.** The
  receiver's type is not known at compile time and a bound `f` escapes
  it. Rejected.
- **A resume on the calling frame, as `OBJECT_NEXT` sets.** Serves only
  a call whose result is pushed on that frame. Rejected.
- **Collected elements held on the operand stack.** A frame clone
  copies them, so the contract of section 3.9 holds with no clone
  function, and the count is bounded by the frame's stack. Rejected
  for the bound.
- **A collection that accumulates across applications.** One list
  shared by every application of a continuation. Rejected: it makes
  `(f (unpack g))` differ from the same arguments written out.
- **Run the collecting instruction again once the elements are
  buffered.** Rejected: the collector's last step performs the action
  and threads on.

### 3.17 Relation to the earlier drafts

The first draft covered the Python iterator alone. The second gave the
method type an install and a Python worker per instance and added the
step awaitable. Kept from both: the method-descriptor callable, the
code-less frame with a staged delivery modelled on
`stepper_await_resume`, the sync kinds beside the awaited-step kinds,
the `KosBoundMethod_New` acceptance. Changed here: an instance carries
a chain entry in place of an install; the provider verbs are written
once over any provider; heap classes with Koskari methods join through
a request kind the metatype records; the collector and the boundary
entry are part of the design; the questions on the re-entry error, the
close that meets a yield, and the return value are settled in
section 3.5.

## 4. Implementation plan

Each phase is its own change, with its tests written first and failing
for the reason section 2 gives.

1. **The native method type** (section 3.4, 3.11). The type, its
   shared install, its descriptor read, and the `KosBoundMethod_New`
   acceptance. No instance is bound yet.
2. **Provider verbs on the Python iterator** (sections 3.5, 3.6). The
   three entry kinds, the two sync finishing kinds with the shared
   bodies factored out of `astep_resume` and `aclose_resume`, and the
   four instances on `KosPyIterType`. Tests 1 to 12. Phases 1 and 2
   are the smallest piece that changes behaviour.
3. **Heap classes with Koskari methods** (section 3.7). The request
   kind, the fetch arm, the iteration kind on the heap type record and
   its classification, the lookup for a plain class. Tests 13 and 14.
   Instruction-count baseline before the edit.
4. **The step awaitable** (section 3.8). The entries, the two protocol
   finishing kinds, the four instances on `KosIterStepperType`. Tests
   15 to 18.
5. **The collector** (section 3.9). The kind with its copying clone,
   then the handlers, one family at a time: UNPACK, star-call,
   `PAIR_SPLICE` and `COMBINE_ARGS`, `BUILD_LIST_EXTEND`. Tests 19 and
   20. Instruction-count baseline before the edit.
6. **The boundary entry** (section 3.10). The shared function, then
   the removal of the C bodies kept in phases 2 and 4.

After phase 4, judge "one send" (section 3.16) against the code.

The entries of section 3.12 follow as separate changes.

Each phase: `make test`, then `make test-native`, `make test-asan` and
`make test-valgrind`. Phases 1 and 2 add `make test-pyversions`.

## Open questions

1. **Is a Koskari `send` on a step awaitable meant to complete the
   step, never returning an inner awaitable's yield?** That follows
   from taking the step as a call with an await as a thread release
   (section 3.8). Recommendation: yes. A Koskari program that steps
   awaitables by hand to schedule them itself stops working.
2. **What does a Koskari `send`, `throw` or `close` do to a step
   awaitable, or a coroutine, that a Python caller started and left
   suspended on its own context?** Rule D16 in
   [dynchain-unification.md](../archive/dynchain-unification.md) keeps
   that chain with its owner and refuses a Koskari `await` of it with
   the reuse error. Recommendation: the same refusal.
3. **Does an end in hand carry a return value?** `kos_iter_fetch` drops
   the payload of `KOS_ITER_EXHAUSTED`, where `pyiter_finish_exhausted`
   raises it. A generator has no payload in hand; a transform whose
   callback raised `StopIteration(v)` differs. Recommendation: raise
   what arrives, and leave the in-hand payload to
   [generator-return-value.md](generator-return-value.md).
4. **Are the instances placed before `PyType_Ready` or after?**
   CPython documents `tp_dict` as accepting initial attributes before
   the type is readied, and excludes slot names from additions after.
   `__next__` names a slot. Recommendation: before.
   `make test-pyversions` shows it either way.
5. **How is a plain class with a Koskari `__next__` classified?**
   Section 3.7 proposes the lookup `KosInstanceCall_Check` makes for
   `__call__`. That function was not read.
6. **Where does the collector keep its iterator, and how does it reach
   its instruction?** The list is the state. The iterator can stay on
   the operand stack under the halt. The instruction is not reachable
   from a one-pointer state that is already the list.
7. **May the install make its request without the staged pass through
   the prologue?** It would save one pass per call. It needs the
   install contract to admit a RESUME answer. Recommendation: no, until
   a kernel shows the pass matters.
8. **The name of the method type.** `KosNativeMethod` is a working
   name.

## Not run

Nothing was run. These statements rest on reading alone:

- Section 2.1 item 1, Koskari-called half: an await reached through
  `(it.send v)`, `(it.throw e)`, `(it.close)` or `(it.__next__)` raises
  `KoskariSyncViolation` under an async Koskari caller.
- Section 2.1 item 2: `(it.close)` over a cleanup that awaits.
- Section 2.1 item 3: the stale parameter cells. Read from
  `agen_iter_pyctx` and `KosContext_Snapshot`; the PARAM extent's own
  behaviour on that context was not traced.
- Section 2.1 item 4: RecursionError at depth through these methods.
- Section 2.1 item 5: the two re-entry errors.
- Section 2.2: `(st.close)` on an awaitable not started cutting a
  cleanup that awaits.
- Section 2.3: every "none known" entry is the absence of a finding,
  not a test. The `shift` across `demand-call` was not traced.
- Section 1.4: that a bound `(var f it.send)` reaches the C function
  through CPython's builtin method.
- Section 3.1: that a heap class's Koskari `__next__` runs under a
  second evaluator when CPython's slot wrapper calls it, and that a
  call of it by name flattens today.
- Section 3.4: that the code-less frame push used by
  `KosContext_InstallNativeFrame` copies the demand bit, and that a
  tail call's reset keeps it.
- Section 3.5: that a close request on a `KosPyIter` with no provider
  raises GeneratorExit before it defers; that every provider's
  `ki_step` and `ki_throw` refuse a step in flight themselves.
- Section 3.8: that every state of `KosIterStepper` reachable from
  Koskari is one of the four rows.
- Section 3.11: `KosBoundMethod_New` and `kos_vinstall_boundmethod`
  were not read for this revision.
- Section 3.12: `coro.c` and `demand.c` were not read for this
  revision.

## Status

Investigate. `design/TODO.md` carries the stub.

# The end.
