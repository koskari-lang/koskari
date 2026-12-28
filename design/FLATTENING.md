# Flattening

A call into Koskari made from Koskari flattens: it installs into the
running evaluator and delivers its result through a resume, with no new
context, no nested `koskari_eval`, and no C stack per level. A path that
fails to flatten is a bug. The invariant is recorded in
`koskari/lib/CLAUDE.md` (Core invariant: flattening).

This rollup classifies Koskari-to-Koskari call, drive and await paths.
Current corrective work:
[archive/demand-flattening.md](archive/demand-flattening.md).

## Flattens

- **Function and expression calls.** `KosFunction` / `KosExpression`
  installs from the `CALL_*` family through `kos_call_invoke_impl`
  (`eval/eval_call.c`), including tail calls (frame reuse in
  `KosContext_InstallCallFrame`).
- **Bound methods.** `kos_vinstall_boundmethod` (`func.c`) calls the
  function through `KosContext_CallMethod` with self as the receiver.
- **Instance calls.** `kos_instance_call_target` (`object.c`) reports
  the KosCallable `__call__` found on the type, and
  `bind_special_method` (`eval/eval_cache.c`) binds it to the instance
  as Python binds a special method. A method descriptor (a function,
  the Demand family) takes the instance as its receiver, and no bound
  method is built. Any other descriptor has its `__get__` called,
  through its slot, and what that returns is called with the arguments
  alone. An attribute with no `__get__` is called as it is. The class
  dispatch (`kos_call_invoke_instance`) re-enters the call core on the
  result; `KosContext_CallInstance` does the same for the call
  dispatch and for the install of a `partial` subclass that overrides
  `__call__`. Both refuse, with `RecursionError`, a `__call__` that
  binds to the instance itself. The iteration sites bind `__iter__`,
  `__next__`, `__aiter__` and `__anext__` through the same function,
  and `with` its enter and exit methods.
- **`partial` and `values`.** Each install merges its bound tuple and
  dict with the call vector into one borrowed vector
  (`KosArgSpread_InitMerged`) and calls the inner through
  `KosContext_Call`. A KosCallable inner installs or runs in this
  evaluator; a Python inner is called and an awaitable result awaited.
- **`Demand`.** `demand_kos_vinstall` calls the inner through
  `KosContext_Call`, marks an installed callee `KOS_FRAME_DEMAND`, and
  settles an awaitable in hand under a demand-marked native frame
  (`KosContext_SettleInto`).
- **`Procedure` (class `__init__`) called from Koskari.**
  `KosContext_CallInto` with a resume that completes with None. A
  tail call reuses the live frame.
- **An await of a Koskari awaitable.** The settle (`kos_settle_value`)
  and the `AWAIT` opcode take an awaitable whose type carries the await
  suite (`kos_await` on `KosEvaluatedTypeObject`, `evaluated.h`) on an
  await frame: a native frame pushed above the awaiter, uncounted
  against the frame limit, whose resume is the suite's kind, entered
  with the owned awaitable. A fresh coroutine's prepared frame swaps
  into the await frame as a tail call's does, whether it came from a
  Python wrapper such as `functools.partial` or from a `defer`
  (`coro.c`), and the object is finished at the take: the program is
  the awaiter's from there, and the object refuses `send`, `throw` and
  a second await as a spent coroutine does. A Defer delegating to an
  awaitable with a suite hands it on and is spent (`defer.c`). An
  awaited `__anext__`, `asend`, `athrow` or `aclose` stepper over a
  Koskari async generator, not yet started, is a next or throw request
  on the await frame with the step kind as its resume (`iterate.c`,
  `eval/eval_iter.c`). A Python awaitable goes to the Python-protocol
  drive on the same frame (`kos_await_python`, `eval/eval_await.c`). A
  fresh coroutine refused for frame room is finished, as CPython's is
  when its first step cannot enter. A Koskari coroutine or stepper
  that something else has already started -- a Task, a Python
  coroutine awaiting it, a hand `send` -- is refused with
  RuntimeError, as CPython refuses a second awaiter, and stays on its
  own context with whoever started it; a chain never moves between
  contexts.
- **Generator construction.** A generator function call binds arguments
  and returns the generator; nothing is evaluated.
- **Iteration and delegation over KosIter providers.** `for-each`,
  `ITER_NEXT`, the iteration verbs and `yield-from` over an
  `AsyncGenerator` or a transform splice the provider's work into the
  running chain (`KosContext_IterResume`, `kos_iter_fetch`,
  `dynchain/dyn_gen.c`). The splice sets `KOS_FRAME_DEMAND_INHERITED`
  when the invoking frame has either demand mark, and clears it when it
  has neither. Every step, throw and close `yield-from` makes of
  its delegate is a request on the delegating frame
  (`opcode/YIELD_FROM.c`), a close included, so a delegate's cleanup
  that awaits completes within the close.
- **Iteration through a `KosPyIter`.** The CPython
  iterator a provider's `tp_iter` returns (formerly `DemandGenerator`)
  is a KosIter provider whose suite forwards to its provider, so
  `for-each` / `yield-from` over `(iter (gen))` splice as the bare
  provider does, carrying only the consumer's demand state.
- **Iterator methods called by name.** `send`, `throw`, `close` and
  `__next__` on a `KosPyIter`, and the verbs `iter-next`, `iter-send`,
  `iter-throw` and `iter-close` called as values, are native callables
  (`callable.h`): the install puts a native frame on the calling chain
  with an entry kind as its resume, and the entry makes the request
  the instruction of the same verb makes (`iterate.c`,
  `eval/eval_iter.c`). `send`, `throw` and `close` on an unstarted
  `__anext__`, `asend`, `athrow` or `aclose` stepper take the whole
  step on the caller's frame and answer in the coroutine protocol; a
  stepper something else started is refused with the reuse error. A
  stepper has no iter or next slot and no `__next__`: its `__await__`
  returns the shared await iterator, as a coroutine's does.
- **Iterators written as classes.** A class whose `__iter__`,
  `__aiter__`, `__next__` or `__anext__` is a Koskari callable has the
  method called in the running evaluator by every iteration site: the
  acquire (`KosContext_IterResume`) and the fetch's instance kinds
  (`kos_iter_request_set_next`, `kos_iter_fetch`), and `send`,
  `throw`, `close` and their async twins found by name by the verbs,
  either spelling on either kind of class.
  The method is looked up on the receiver's type where it is used
  (`kos_instance_iter_target`, `object.c`), so one set on the class
  later, or held by a class declared in Python, is found the same
  way; a static type answers on its flags with no lookup. A next,
  send or for-each step instruction remembers the answer for the
  receiver's type in its cache slots, except a method bound through
  its own `__get__` or of a type that can change, which is bound
  again at every step. A for-each's request and a
  yield-from's in-hand drive hold the answer for the loop, and take
  it again when the iterator's type has changed: the request keeps
  the type's version and each step compares it. Nothing is
  written onto the class.
  The class builder wraps `__iter__`, `__next__` and a plain-bodied
  `__aiter__` in Demand, as it wraps every dunder Python calls
  itself, so a
  Demand-wrapped one refuses a suspension for a Koskari caller as for
  a Python one.
  `send`, `throw` and `close` are left as the author wrote them.
  A demand call of a generator function -- through a Demand, a
  generator-function `__iter__` among them, or through `demand-call`
  or `demand-apply` -- makes the sync generator (`KosPyGenType`) for a
  Python caller and a Koskari one alike: the entrance readies the
  function's frame and that frame becomes the generator
  (`KosGen_NewFromFrame`), one object and no adapter over it. It has
  the `AsyncGenerator`'s layout and KosIter suite, so a Koskari
  consumer splices its frames as it does any generator's, and
  `KosGenState.demand` is set so its frame takes
  `KOS_FRAME_DEMAND_INHERITED` at every install, whoever the consumer
  is: an await in the body is refused for Koskari as for Python. To
  Python it is a generator of the sync protocol, its own iterator. A generator-function
  `__aiter__` is left unwrapped by the builder; its own call returns
  the `AsyncGenerator`, whose body may await.
  Only a generator function gets the sync generator. `demand-iter`
  serves every other iterator: the demand iterator
  (`KosDemandIteratorType`, `transform/demand_iter.c`) is a one-source
  provider whose step, send, throw and close are each an ordinary
  request on the source made from the step's own frame, which carries
  `KOS_FRAME_DEMAND`; frames above it inherit the mark, so the source
  flattens as under any provider and a wait in it meets the demand
  guard whoever the consumer is. A consumer already on the demand
  path, with nothing to send, takes the fetch every provider makes
  with no frame of the demand iterator's. To Python it is its own
  sync iterator (`KosIterAdapt_Next`, the own-iterator methods). The
  decorated form is a Demand subtype (`KosDemandIterCallableType`,
  `demand.c`) that calls its inner through `KosContext_CallInto`
  under a demand-marked native frame whose resume converts the return
  (`KosDemand_ConvertIterator`); for a generator function it is the
  plain Demand.
- **Collection.** The UNPACK family, the star calls, `PAIR_SPLICE`,
  `BRACKET_SPLICE`, `COMBINE_ARGS`, `BUILD_LIST_EXTEND` and `apply`
  hand an operand whose steps may be Koskari code (a provider, an
  async iterator, a class with a Koskari `__next__`, or a class with
  an `__iter__` of its own, whose iterator is not known until asked
  for: `kos_collect_wanted`) to the collector, which takes one element per
  request on the frame that wants the sequence (`eval/eval_iter.c`).
  Any other iterable is materialised in C as before.
- **`demand-call` and `demand-apply`.** Native functions whose install
  makes the call on the calling evaluator under the demand mark, as a
  `Demand` wrapper's install does (`demand.c`).
- **Transform callbacks.** `map`, `filter`, `starmap`, `accumulate`,
  `takewhile`, `dropwhile` call their function through
  `KosContext_Call` from a code-less resume frame.
- **Transform sources.** A transform is built outside any evaluator,
  so a source whose `__iter__` or `__aiter__` is a Koskari callable
  is held unacquired (`kos_iter_request_set_source`,
  `KOS_IREQ_KIND_UNACQUIRED`) and its first request acquires it
  through `KosContext_IterResume` on the frame that steps the
  transform. Any other source is acquired when the transform is
  built, with no Koskari code run.
- **Match predicates and extractors.** A pattern is `MATCH_*`
  instructions in the frame that matches, and a `(? pred)` or
  `(app f ...)` is a `CALL` from that frame
  ([archive/matcher-bytecode.md](archive/matcher-bytecode.md)).
  A matcher entered from Python (`Pattern.match`, a `Syntax`'s
  `first_match`) is one `Function` call through the demand entry, and the
  calls inside it flatten as in any function.
- **Continuations.** `call/cc`, `prompt` / `shift` transfers run on the
  running chain. A continuation invoked from a code-less resume frame
  (a transform callback, a `Demand` over a continuation) returns into
  that frame's resume.

## Should flatten, does not

- **Opcodes that call Koskari callables.** `OBJECT_REPR` with a Koskari
  repr handler or `__kos_repr__` (`KosUtils_Repr` ->
  `Koskari_DemandSync`, `utils.c`). Tracked in Future. The demand path
  is forced today.
- **A `Coroutine`'s methods called from Koskari.** `send`, `throw`
  and `demand` on a `koskari.lib.Coroutine` held as a value
  (`coro.c`, through `coroutine_step`) are the methods a Python caller
  reaches, and step the coroutine on its own context. A Koskari call
  of a Koskari function makes no `Coroutine`; one exists when Python
  made the call.

## Not expected to flatten

The Python boundary. Each entry here runs the boundary's own entry (a
fresh context and `koskari_eval`), resets the per-context frame depth,
and is counted by `Py_EnterRecursiveCall` at `koskari_eval` entry.

- **Type instantiation.** `(C args)` calls the type: `type_call` ->
  `tp_new` -> `slot_tp_init` -> the Procedure's vectorcall -> the demand
  core.
- **Dunders reached through CPython slots.** `tp_repr`, `tp_str`,
  `tp_richcompare`, `tp_hash`, `tp_as_number`, `tp_as_sequence`,
  `tp_as_mapping`, `tp_iter`, `tp_iternext`, `tp_getattro`, `tp_descr_*`,
  and the rest of `demand_dunders` (`object.c:~90-130`), including when a
  Koskari operator (`==`, `str`, `len`, ...) reaches them. The
  iteration sites are the exception: they call a Koskari `__iter__`,
  `__aiter__`, `__next__` or `__anext__` in the running evaluator and
  never through the slot (Flattens, above).
- **Python callables invoking Koskari callables.** `sorted(key=...)`,
  `functools`, `operator`, any Python library given a Koskari callable
  (`demand_vectorcall` -> `Koskari_DemandSyncVector`, `demand.c`;
  `Koskari_AsyncCall`).
- **Undelimited continuations on a foreign context.** Applied
  abortively in the capturing context through `KoskariContinuationApply`.
  A delimited continuation is not in this list: from outside its
  delimiter it grafts onto the call site on any context.
- **Python drives of Koskari generators.** `next` / `send` / `throw` /
  `close` / `list` / `for` from Python through the sync adapter;
  `__anext__` / `asend` / `athrow` / `aclose` through the async steppers
  (`iterate.c`); coroutine `send` / `throw` / `close` (`coro.c`), and
  the iterator a coroutine's or a defer's `__await__` returns
  (`KosAwaitIter`, `coro.c`), which forwards to them. Neither
  awaitable is an iterator: it has no iter or next slot. A
  Python `await` of a Koskari coroutine suspended at an inner await is
  refused at `__await__`, as CPython refuses its own, and so is a
  Koskari await of it (Flattens, above).
- **A Koskari await of a started or finished Koskari awaitable.** It is
  refused, not run: a coroutine through its Python protocol, whose
  `__await__` or `send` refuses it as awaited already, in progress or
  reused; a stepper at the await kind, with the reuse error of its
  method.
- **The demand API from Python.** `demand_call`, `demand_apply`,
  `demand(...)(...)` (`demand.c`).

## Future

### Opcodes that dispatch to Koskari callables

Opcodes whose work may run a Koskari callable need to behave like a
`CALL` op in that case: install the callable through `CallInto` with a
resume that finishes the opcode's work on the delivered value. One
design for the group.

- **`OBJECT_REPR`.** A Koskari repr handler or `__kos_repr__`, with a
  resume that validates the str result. `KosUtils_Repr` keeps the demand
  core for its `tp_repr` (boundary) callers (`pair.c:582/605`,
  `values.c:717/737`, `partial.c:479-508`).
- **Koskari operators on Koskari dunders** (candidate). `==`, `str`,
  `len`, and the rest reach Koskari dunders through CPython slots and
  nest per call. Dispatching a Koskari dunder directly from the
  evaluator, as `kos_instance_call` does for `__call__`, would flatten
  them.
