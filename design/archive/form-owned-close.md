# Form-owned close of iterators

A form that controls an iteration closes its iterator when it leaves
that iteration early. `for-each`, `yield-from` and the transforms
(`map`, `filter`, `zip`, `koskari.itertools`) are the forms. The close
runs in the running evaluator, flattened, as part of the form's own
exit: an `await` in the iterator's cleanup is an ordinary await, and an
error from the cleanup raises to the code around the form.

Status: archived (2026-11-28), withdrawn except for `yield-from`. All
four pieces were built in commit `dbc1c3c7`, and three were then taken
out, because CPython does none of them: its `for` and `async for`
never close their iterator, and its `map`, `zip`, `islice` and
`takewhile` never close a source. The rulings below for `for-each`,
the transforms and the comprehensions are reversed.

What stands:

- `yield-from` closes its delegate as part of the delegating
  generator's close, awaiting the close where the delegate has one
  that awaits. A sync delegate was already closed at once; the async
  delegate now is too.
- A `for-each` and a comprehension leave a dropped iterator to
  garbage collection, as before this note.
- A closed transform closes no source. It lets go of its sources, and
  one nothing else holds is collected by the ordinary route, which
  under a running loop is the scheduled `aclose`.

The text was not revised: where it and the code differ, the code
governs.
[form-owned-close-plan.md](../interpreter/form-owned-close-plan.md)
records what was built and what remains.

Line numbers are as of commit `e43dc7f6`.

**See also:** [yield-from-close.md](yield-from-close.md) (the earlier
note on the `yield-from` half, archived with this one; this note
supersedes its "What the rule should be" and answers its open
questions),
[extent-wind-unwind.md](../interpreter/extent-wind-unwind.md),
[generator-method-flattening.md](../interpreter/generator-method-flattening.md).

## The problem

A generator left suspended by a form is closed today only when Python
finalizes it. The finalizer (`asyncgen_finalize`, `iter.c:333-363`)
hands a generator that took the thread's async generator finalizer
hook to that hook, and closes it synchronously otherwise. Under a
running asyncio loop the hook schedules `aclose` as a task, which runs
only when the loop next gets control.

```koskari
(def gen [log]
  (try
    (begin (yield 1) (yield 2))
    (finally: (log.append "finally"))))

(def owner [log]
  (for-each [x (gen log)] (break))
  (log.append "after loop")
  (list log))

(owner #[])
```

Run by the `koskari` command, `owner` returns `["after loop"]`: the
`finally` has not run when the function returns, and runs at the end
of the script. Called from Python with no loop running it returns
`["finally", "after loop"]`. The same program gives two results.

The finalizer route is the correct rule for garbage and stays as it
is. It closes these generators by accident: the form knew at the
`break` that the iteration was over and did nothing.

## The rule

1. **A form that controls an iteration and holds its iterator alone
   closes it on an early exit.** The close is part of the exit.
2. **A form that does not hold the iterator alone does nothing.**
   Someone else can still step it; when the last reference goes, the
   garbage rule applies.
3. **Hand-written iteration is not a form.** A generator stepped with
   `next`, `send` or the protocol methods and then dropped follows the
   garbage rule, unchanged. Only the programmer knows when such an
   iteration is over, so closing is the programmer's to do.
4. **The garbage rule is unchanged.** `asyncgen_finalize`,
   `asyncgen_init_hooks`, `asyncgen_call_finalizer`,
   `KosPyAsyncGen_Teardown` and `kos_close_drive` keep their behaviour.
   An iterator a form already closed has `closed` set and its finalizer
   returns at once (`iter.c:338-339`).
5. **Prefer the awaiting close.** Where an iterator can be closed by
   an operation that can await (`aclose`, or for a provider the
   flattened `GeneratorExit` throw that `aclose` itself performs), the
   form uses it. The synchronous `close` is used only for an object
   that has nothing else.
6. **Local exits close; transfers do not.** A `break`, a `return`, and
   a raise passing through are local exits. A continuation transfer
   out of the form (`shift` abort, `call/cc` escape, a `dyn-wind`
   transfer) does not close, as it does not run a `with` exit or a
   `finally` (`docs/guide/dynamic-extents.md:23-28`, `133-168`).
7. **A chain freed without an unwind closes nothing.** A context
   dealloc, `KosContext_ReleaseChain`, a generator's resting span
   freed raw: these release references only, as today.

### Responsibility, per form

| Form | Has the responsibility when |
| --- | --- |
| `for-each` | the loop holds the only reference to the iterator when the loop starts |
| `yield-from` | always, as today and as Python's `yield from` |
| a transform, for each source | the transform holds the only reference to that source at the moment it closes |

The two tests differ in when the count is read, for a reason. A loop
reads it once as it starts, because `PUSH_FOREACH` is where the
iterator arrives and the node can keep the answer. A transform cannot
read it when it is built: the argument tuple holds every iterable for
the whole of `tp_new`, so the count there is never one. It reads the
count when it closes, which needs no record and adds nothing to a
step.

A source a transform does not hold alone is never closed by the
transform, on any path. This matches CPython, whose `map` and `zip`
never close their sources.

`for-each` examples under this rule:

| Program | At the `break` |
| --- | --- |
| `(for-each [x (make-gen)] (break))` | closed |
| `(var g (make-gen))`, `(for-each [x g] (break))`, `(next g)` | not closed; `g` continues |
| `(for-each [x a-list] (break))` | the fresh `list_iterator` has no close; nothing to do |
| an object whose `__iter__` returns a new generator | closed |
| an object whose `__iter__` returns a generator it keeps | not closed |
| `(def f [it] (for-each [x it] (break)))`, `(f (make-gen))` | not closed: the parameter `it` holds a second reference |

`tests/compile/specials/test_asyncgen_steps.py:56-63` (`via_foreach`)
breaks out of a loop over `g` and loops over `g` again, expecting both
values. It stays green under this rule and is why "always" was
rejected for `for-each`.

### What the close does, per iterator

| Iterator | Close |
| --- | --- |
| a KosIter provider (Koskari generator, transform, `KosPyIter` view) | `GeneratorExit` thrown through the suite's `ki_throw` onto the running chain, the outcome delivered through a resume. This is the operation `aclose` performs (`stepper_await_resume`, `iterate.c:1047-1110`; `KosContext_ThrowResumeBound`, `eval.c:2290-2335`). A `KosPyIter` forwards `ki_throw` to its provider. |
| a Python object with `aclose` | `aclose()` is called and its result settled, which awaits it (`KosContext_Call` then `KosContext_Settle`, as `kos_dyn_with_call_leave` does for `__exit__`, `dyn_with.c:425-439`) |
| a Python object with `close` and no `aclose` | `close()` is called |
| anything else | nothing |

The method lookup for a Python object happens at close time, on the
type. Nothing is added to a step.

### Outcome of a close

| The cleanup | Result |
| --- | --- |
| finishes, or lets `GeneratorExit` / `StopIteration` / `StopAsyncIteration` out | the close is done; the exit continues |
| awaits | the form's frame is suspended on it like any await; under demand the ordinary refusal applies (`eval_event_await`, `eval.c:2744-2768`), the rest of the cleanup still runs, and `KoskariSyncViolation` is the cleanup's error |
| yields a value | `RuntimeError("async generator ignored GeneratorExit")` for a provider (the text `aclose_resume` uses, `eval_iter.c:890-895`); a Python `close()` raises its own; treated as a cleanup error |
| raises | a cleanup error |

A cleanup error follows the `with` exit rules:

- With nothing in flight (`break`, `return`), it raises from the exit
  point. The break value or return value is dropped.
- With an exception in flight, it supersedes that exception, which
  becomes its `__context__` (`kos_dyn_ob_resume_exception`,
  `dynchain.c:1375-1391`).

## for-each

### Record

The record is the `KOS_DYN_CAP_LEAVES` capability on the FOREACH
node, set by `PUSH_FOREACH` when the loop holds the only reference,
and a `KosExtent` in the node's payload. `LEAVES` is the existing
capability for "this node has a leave to run when it is unlinked, and
carries an obligation slot" (`dynchain.h:128-136`). No new capability
and no new field on `KosIterRequest`.

- `u.foreach` gains a `KosExtent` (`dynchain.h:764-767`). The WITH
  payload is larger, so no node grows.
- `kos_dynforeach_new` initialises the extent idle with no obligation
  (`dyn_foreach.c:31-51`).
- `PUSH_FOREACH` (`PUSH_FOREACH.c:44-58`), after
  `Py_DECREF(iterable)` and the bind: when the iterator's reference
  count is exactly one, set `LEAVES` on the node and mark the extent
  entered. At that point a generator or transform call result reads
  1, and a variable, argument or attribute reads 2 or more.
- The count is read through one new helper in `compat.h`. On default
  builds it is `Py_REFCNT(o) == 1`, the form already used at
  `operator.h:525`, `transform/zip.c:314`, `eval_call.c:561`. On a
  free-threaded build it is the interpreter's unique-reference test.
- `CLEAR_FOREACH` (`CLEAR_FOREACH.c:20-36`) marks the extent left:
  the iterator is exhausted and the else clause has nothing to close.
- `kos_dynforeach_clone` copies the capability with the node, as caps
  are copied on every clone. Each copy that exits locally closes;
  a second close of a closed iterator is a no-op. A node whose close
  is in flight is not capturable, as a WITH whose `__exit__` is in
  flight is not (`kos_dyn_with_capturable`, `dyn_with.c:75-86`).

### Exit paths

| Path | Today | With the record set |
| --- | --- | --- |
| exhaustion, then `POP_FOREACH` | node freed (`kos_dyn_pop_foreach`) | unchanged: nothing to close |
| `continue` | region stays | unchanged |
| `break` | `kos_dyn_unwind_to_loop` pops the region and pushes the value (`dyn_walk.c:507-528`) | the break value is stored on the node as its VALUE obligation, the pc is set to `break_pc`, and the node is unlinked under `KOS_XFER_EVENT_NONE`; the unlink runs the leave and then pushes the value. This is `POP_WITH`'s shape (`POP_WITH.c:22-80`). |
| `return` | released by `kos_dyn_release_top` | unlinked by the walk under RETURN, which runs the leave; a leave that suspends has the return stored on the node (`kos_dyn_unwind_return`, `dyn_walk.c:374-381`) and resumed by `KosEval_ResumeReturn` |
| a raise passing through | released | unlinked under RAISE: the leave stores the exception in flight as the obligation, closes, and the unlink re-raises or chains it |
| a transfer | released or kept | not run: `kos_dyn_unlink_top_take` aborts a `LEAVES` node without `WINDS` under TRANSFER (`dynchain.c:2587-2591`) |
| chain freed raw | `kos_dynforeach_free` releases | unchanged |

`break` and `continue` crossing an enclosing `with` or `finally`
inside the loop body keep today's order: those leave first, then the
loop.

### The leave

`kos_dyn_node_extent`, `kos_dyn_extent_leave`, `kos_dyn_extent_settle`
and `kos_dyn_extent_aborted` (`dynchain.c:1234-1243`, `1443-1488`,
`1597-1626`, `1402-1407`) each gain the FOREACH kind beside WIND and
WITH. The FOREACH leave, in order:

1. Finishes a step still in flight and clears the loop frame's resume,
   which is what `kos_dyn_foreach_unwind` does today
   (`dyn_foreach.c:153-160`). `kos_dyn_release_top` and
   `kos_dyn_keep_top` call that only for a node without a skip bit, so
   an owning node must have it done by the leave, and by the abort on
   a transfer.
2. Stores an exception in flight as the node's obligation, as
   `kos_dyn_with_call_leave` does (`dyn_with.c:388-393`).
3. Closes the iterator by its kind (the table above), with the extent
   in phase LEAVING while a callee frame or an await is in flight.
4. Completes at once when the close finished in hand, else answers
   REPROLOGUE or AWAIT and leaves the node on the chain.

A close that did not finish in hand completes through the existing
settle: the callee's return into the node reaches `kos_dyn_settle_top`
(`dynchain.c:1648-1673`), which settles the extent and unlinks the
node under `KOS_XFER_EVENT_NONE`; a stored return, break or exception
then resumes as it does for a WITH.

### Tail calls

A tail call may not be promoted inside a `for-each`. Today FOREACH is
discardable, so `(for-each [x it] (return (f x)))` frees the node and
reuses the frame with no unwind (`kos_dyn_teardown_extents_to_frame`,
`dyn_frame.c:553-584`); a close could not run there. FOREACH becomes
non-discardable, as WITH is. The call is made normally and the loop is
left by the return.

- `extent_pairs` FOREACH row: discardable 0 (`bytecode.c:2349`). The
  compiler's `EXTENT_DISCARDABLE` and `promote_tail_calls` derive from
  it (`processor.py:400-407`, `1836-1898`), and so does the validator
  `validate_tail_call_extents` (`bytecode.c:2441-2462`).
- The runtime teardown's kind list drops `KOS_DYN_FOREACH`
  (`dyn_frame.c:558-560`).
- `BYTECODE_ABI_MINOR` 29 to 30 (`koskari/serialize/constants.py:29`).
  The branch has no bump over master yet; this is its one.
- LOOP (`while`) stays discardable.

### Cost

| Path | Change |
| --- | --- |
| `ITER_NEXT`, `ITER_NEXT_STORE_FAST`, `ITER_NEXT_STORE_VAR` | none |
| `CONTINUE` fast path, `POP_FOREACH` | none |
| `PUSH_FOREACH` | one reference-count compare, one store when it holds |
| `BREAK` | one capability test on the region |
| a callee return into an owning loop's node | `kos_dyn_settle_top` passes the capability test and reads the extent's phase (`dynchain.c:1652-1655`); a non-owning loop still stops at the capability test |
| a walk crossing an owning loop | the node takes the skip-bit path instead of the no-skip release |

Counters are compared before and after with
`tox -qe perf -- -- --log <scratchpad>/perf.tsv`. `design/perf/perf.tsv`
is not touched.

## yield-from

### Record

None is needed. A delegation always has the responsibility, and the
resume kind on the delegating frame already says which delegate kind
is in flight (`YIELD_FROM.c:39-45`, `301-342`).

### Today

`KosContext_ThrowAtYield` routes every thrown exception to the frame's
throw kind except `GeneratorExit` (`eval_chain.c:45-56`). A
`GeneratorExit` is raised at the delegating frame, the raise walk
offers it to the frame's resume, and `yf_take_failure` closes the
delegate without awaiting (`YIELD_FROM.c:435-450`,
`yield_from_close_delegate`, `:186-201`): a provider through
`ki_close`, which is a nested evaluator run that stops at an await; a
sync delegate through `close()`; a Python async delegate is only
released.

### Change

`GeneratorExit` is routed to the throw kind like any other throw. Each
throw kind, given a `GeneratorExit`, closes the delegate instead of
throwing into it, then raises `GeneratorExit` at the delegating frame
(`KosContext_RaiseThrownAtYield`). The delegate is closed before the
delegating generator's own `finally` runs, as today.

| Delegate kind | Close | Needs |
| --- | --- | --- |
| `KOS_YF_KOS_ITER` | `ki_throw(GeneratorExit)`, as `yf_throw_kos_iter` already calls it (`YIELD_FROM.c:928-948`) | a closing emit kind: an element is the "ignored GeneratorExit" error instead of being re-yielded; the end or `GeneratorExit` back finishes the delegate as exhausted |
| `KOS_YF_PY_ASYNC_GEN` | `aclose()` awaited, not `athrow(GeneratorExit)`, which would let the delegate yield past it | a closing await kind. `yf_py_async_await` cannot be used as it is: it yields a completed step's result as an element (`YIELD_FROM.c:643-646`), and `aclose` completes with `None`. |
| `KOS_YF_PY_ASYNC_ITER` | `aclose()` awaited when the type has it, else nothing | the same closing await kind |
| `KOS_YF_SYNC_ITER` | `aclose()` awaited when the type has it, else `close()` when it has that, else nothing | the same closing await kind for the first case |
| `KOS_YF_SYNC_GEN` | `close()` | nothing new |

- A cleanup error from the delegate is raised at the delegating
  generator's `yield-from` point in place of the `GeneratorExit`
  (`yf_thrown_back`), which is CPython's rule.
- The resume state stays one pointer, the delegate. The
  `GeneratorExit` raised after the close is a new instance; nothing
  downstream compares identity.
- The kinds' clears (`YIELD_FROM.c:205-239`) keep the synchronous
  close. They run on a teardown with no delivery coming (the frame
  freed, cached or reused with the delegation in flight), which is a
  garbage path.
- A delegation whose current resume kind names no throw kind (a
  delegate mid-step: the emit and await kinds) keeps today's path.
- The delegating generator's own garbage close (`kos_close_drive`)
  reaches the same throw kinds inside its nested run. A delegate
  cleanup that awaits there ends that run with "ignored
  GeneratorExit", which is the garbage rule's existing answer for any
  cleanup that awaits.

## Transforms

### Today

- `kos_transform_throw` on `GeneratorExit` marks the transform closed,
  runs `close_sources`, and answers `KOS_ITER_ERROR` with the
  `GeneratorExit` set (`transform.c:266-294`).
- `kos_transform_close` (`ki_close`) does the same without the error
  (`transform.c:297-313`).
- `close_sources` closes every source through `kos_iter_close`,
  whether or not anything else holds it, each close synchronous and
  its error reported as unraisable (`transform.c:254-263`,
  `eval_iter.c:86-139`). A Koskari generator source therefore closes
  in a nested run that stops at an await.
- `KosChain`'s `ki_throw` is the base function and does not close its
  series; its `ki_close` does (`chain.c:347-358`, `:403`).
- `(await (t.aclose))` from Koskari raises `GeneratorExit` to the
  awaiter: the throw answers ERROR before any resume is set
  (`eval.c:2265-2271`). Python's `await t.aclose()` returns `None`,
  through `stepper_map_pending_error` (`iterate.c:559-566`).
- A transform's dealloc releases its sources and closes nothing
  (`kos_transform_dealloc`, `transform.c:505-541`).

### Change

- A transform closes only the sources it holds alone, tested with the
  `compat.h` helper at the moment of the close. A source something
  else holds is left as it is and released when the transform is.
- A transform that ends on its own while a source is unfinished
  (`zip` when one source runs out, `islice` at its stop, `takewhile`
  at a rejection, and every other provider site that sets `closed`
  at its own end: `grep -n "closed = 1" koskari/lib/transform/`)
  closes each remaining source it holds alone, flattened, as part of
  that ending step, and then reports the end. A source held elsewhere
  is left open, as `tests/lib/test_kostakewhile.py:199-203` asserts.
  The providers reach this through one helper in the base, not a copy
  per provider.
- `kos_transform_throw` on `GeneratorExit` closes each such source in
  turn, flattened, by the per-iterator table above, one close per
  resume pass on a staged code-less frame (`kos_transform_stage`,
  `transform.c:215-242`), with `idx` as the cursor. An await in a
  source's cleanup suspends that frame.
- `KosChain` closes its current source and then its series on both
  entries.
- Several sources: every one is closed. A cleanup error does not stop
  the remaining closes; the last error raises with each earlier one
  as its `__context__`, the `with` rule applied in sequence.
- With nothing left to close the throw answers
  `KOS_ITER_EXHAUSTED`, which every caller reads as a finished close:
  the stepper (`iterate.c:646-653`), the awaited close
  (`aclose_resume`, `eval_iter.c:881-900`), and the two forms above.
  A staged close ends by raising `GeneratorExit` from its frame, the
  shape `aclose_resume` and `stepper_map_pending_error` read as
  success; a frame return would be read as an element
  (`iterate.c:711-716`). `(await (t.aclose))` from Koskari then
  returns `None`.
- `kos_transform_close`, the synchronous entry, stays for callers with
  no Koskari frame (`pyiter_release_state`, `stepper_close`, a nested
  `kos_iter_close` from a teardown). It closes the same set of
  sources, synchronously as today.

## Comprehensions

`each`, `list-each` and `dict-each` (`koskari/bootstrap/_iter.ki`)
bind their iterable to a name before looping, so the loop sees a
second reference and never has the responsibility:

- `each` expands to
  `((lambda each [source] (for-each [binding source] ...)) seq)`
  (`_iter.ki:33-48`): the generator's parameter holds the iterable.
- `list-each` and `dict-each` expand to
  `let [[src seq] [col ...]]` around `for-each [binding src]`
  (`_iter.ki:77-101`, `120-170`).

Today `(for-each [x (each [y (make-gen)] y)] (break))` would close the
`each` generator at the `break` and leave `make-gen`'s generator to
the garbage rule. The expansions are reworked so that the loop
receives the only reference:

Each expansion keeps its binding and hands the loop the value with
`take!` (`koskari/bootstrap/_variables.ki:132-145`), which takes a
value from a binding and clears it:

- `each`: `(for-each [binding (take! source)] ...)`.
- `list-each` and `dict-each`: `for-each [binding (take! src)]`.

Where and when `seq` is evaluated does not change, so the docstrings'
promise that a class-body name is in reach holds. The reference count
the callee sees, measured with `sys.getrefcount` out of tail position:

| Expression | Count |
| --- | --- |
| a fresh generator call result | 1 |
| a parameter holding it | 2 |
| `(take! source)` of that parameter | 1 |
| a `let` binding holding it | 2 |
| `(take! src)` of that binding | 1 |

This is an expansion change in `_iter.ki` only.

## What stays out

- Hand-written iteration, and everything on the garbage route.
- `tests/reproducers/test_wind_across_yield.py:979` and the corpus
  records `special-dyn-wind-yield-*` step by hand and are unaffected.
- `KosPyIter.close()` and the Python-boundary steppers: they remain
  the Python caller's synchronous view, under demand.
- `while` loops: they hold no iterator.
- Destructuring: it takes an iterator through the Python protocol and
  not through FOREACH (`eval_drive.c:97-179`).
- A function that receives an iterator as an argument and loops over
  it does not own it; the argument is a second reference.
- `chain` over its arguments: the series iterates the argument tuple,
  which holds every iterable for as long as the series lives, so no
  source of `(chain a b)` is ever held alone.

## Order of work

Four pieces, each a commit, all four before the branch is merged:

1. **Transforms**: sources closed by responsibility; the flattened
   close on `GeneratorExit` and at a transform's own end; `KosChain`'s
   series; `(await (t.aclose))` returning `None`.
2. **yield-from**: `GeneratorExit` through the throw kinds; the
   closing emit and closing await kinds.
3. **for-each**: the node's extent and capability; the leave; `BREAK`
   on an owning region; FOREACH non-discardable and the ABI bump.
4. **Comprehensions**: the `_iter.ki` expansions.

Transforms go first so that a loop closing a transform it owns never
reaches the old close-everything, stop-at-an-await behaviour.

Every piece touches C: `make test`, `make test-native`,
`make test-asan`, `make test-valgrind`. Piece 3 changes
`koskari/compile/processor.py` only through the derived table; run
`make lint` if any `koskari/` Python file is edited.

## Existing tests

Expectations that change. The user ruled each of these on 2026-11-28
as a consequence of the rules above. Any other existing expectation
that turns red is reported to the user and not rewritten.

| Test | Today | After |
| --- | --- | --- |
| `tests/lib/opcode/test_tail_call_extents.py:41-63` | a tail call under an open FOREACH drops the node and completes | the stream is refused at construction: FOREACH is non-discardable |
| `tests/lib/test_opcode_enum.py:127-139` | the discardable set includes FOREACH | it does not |
| the thirteen transform close tests below | a source held in a local is closed by the transform's close | it is not: the test holds a second reference |

The thirteen, each of which builds its sources into locals, closes
the transform and asserts the sources closed:
`test_koszip.py:306-323`, `test_koschain.py:200-210`,
`test_kosmap_sources.py:388-395`, `test_koszip_longest.py:216-238`,
`test_kosaccumulate.py:227-235`, `test_kosbatched.py:198-206`,
`test_kosdropwhile.py:179-187`, `test_koscycle.py:187-195`,
`test_kosislice.py:206-214`, `test_koscompress.py:188-198`,
`test_kospairwise.py:156-164`, `test_kostakewhile.py:189-197`,
`test_kosstarmap.py:171-179`, all under `tests/lib/`. Each becomes
two tests: the source held in a local stays open and steppable, and a
source handed over with no other reference is closed.
`test_kosmap.py:184-207` and `test_kosfilter.py:208-237` already pass
a fresh source and hold.

Docstrings that become false: `tests/lib/test_code_construction.py:185-190`,
`tests/lib/opcode/test_tail_call_extents.py:17-18`, and the "closes in
the aclose the loop schedules" comments at
`tests/lib/test_asyncgen_context.py:155-156` and
`tests/reproducers/test_yield_from_delegate_teardown.py:143-147`,
`200-205`.

Expectations that hold, by a different route:

- `tests/lib/test_asyncgen_finalize.py:338-351` (`break_waits`): the
  `finally` that awaits now completes at the `break`, before the test
  lets the loop run.
- `tests/reproducers/test_yield_from_delegate_teardown.py:200-204`.
- `tests/lib/test_asyncgen_hooks.py` and the rest of
  `test_asyncgen_finalize.py`: they step through the protocol methods
  or a sync view and are on the garbage route.
- `tests/compile/specials/test_asyncgen_steps.py:56-63`, `:425`: the
  reused `g` is not owned.

## Tests to add

for-each (`tests/compile/specials/`, with a running loop and without):

- `break`, `return`, and a raise out of a loop over a fresh generator:
  the generator's `finally` has run before the next statement after
  the loop, in both environments.
- The same where the `finally` awaits: it completes, in order, with no
  unraisable report.
- A fresh generator whose body sits in nested `dyn-wind`s, left by
  `break`: before and after segments run at the `break`.
- A cleanup that raises: on `break` and `return` it raises from the
  exit; during a raise it supersedes with the first as `__context__`.
- A cleanup that yields: `RuntimeError`, "ignored GeneratorExit".
- Under `demand_call`, a cleanup that awaits: `KoskariSyncViolation`,
  and the rest of the cleanup has run.
- A reused iterator (`(var g ...)`, break, step again) stays usable.
- A parameter-bound iterator is not closed at the `break`.
- Exhaustion and the else clause: nothing is closed twice, nothing
  reported.
- `break` across an inner `with` and an inner `finally`: order is
  inner exit, then the loop's close.
- A `shift` abort and a `call/cc` escape out of an owning loop: the
  generator is not closed by the transfer.
- A continuation captured inside an owning loop and resumed twice:
  each copy's local exit closes; the second close is a no-op.
- A loop inside a generator, suspended at a `yield` in the body, then
  `aclose` of the outer generator: the inner iterator is closed.
- A Python sync generator, a Python async generator, an object with
  only `close`, an object with both `close` and `aclose` (the
  `aclose` is used), a plain iterator with neither.
- `(for-each [x (map f (make-gen))] (break))`: the generator's
  `finally` has run after the loop; with an awaiting `finally` too.
- A tail call written inside a loop body returns the callee's value
  and the iterator is closed.

yield-from (`tests/reproducers/`):

- `aclose` of a generator delegating to a Koskari generator whose
  `finally` awaits: it completes; delegate first, then the outer
  `finally`.
- The same with a Python async generator delegate: its `aclose` is
  awaited.
- A delegate cleanup that raises: the error is raised from the outer
  `aclose`, not reported as unraisable.
- A delegate that yields under the close: `RuntimeError`.
- A delegating generator dropped with no loop: delegate closed
  synchronously, as today.

Transforms (`tests/lib/`):

- `(await (t.aclose))` from Koskari returns `None`.
- A fresh source is closed by the transform's close; a source held
  elsewhere is not, and is still steppable.
- A source whose cleanup awaits completes under `aclose`.
- Two fresh sources where the first cleanup raises: both closed; the
  error raised carries the other as context.
- `KosChain`: `aclose` closes the series on both entries.
- A `zip` over two fresh generators where the first runs out: the
  second generator's `finally` has run when the `zip` reports its
  end; with an awaiting `finally` too. The same for `islice` at its
  stop and `takewhile` at a rejection.
- The same three with the unfinished source also held in a local: it
  stays open.

Comprehensions (`tests/compile/` beside the existing `each`,
`list-each` and `dict-each` tests):

- `(for-each [x (each [y (make-gen)] y)] (break))`: `make-gen`'s
  `finally` has run after the loop, with and without a running loop.
- A `list-each` and a `dict-each` over a fresh generator whose body
  raises part-way: the generator's `finally` has run when the
  exception reaches the caller.
- A comprehension over an iterator held in a variable leaves it open.
- The sequence expression still sees a class-body name.

## Documentation

- `docs/guide/control-flow.md:92-126` and
  `docs/reference/specials/compile-for-each.md`: an early exit closes
  an iterator the loop alone holds; the examples from the table above.
- `docs/guide/dynamic-extents.md:10-28`: `for-each` joins the forms
  table as a local-only exit; `:456-461` stays true for a dropped
  generator and gains one sentence that a loop's own iterator is
  closed at the loop's exit.
- `docs/reference/specials/compile-yield-from.md:17` and the
  `yield-from` opcode page: the close awaits and its errors raise.
- `docs/reference/runtime/map-and-filter.md:91-92`: "closes its
  source" becomes the responsibility rule.
- Corpus records for the for-each table rows and the `yield-from`
  close, citing `docs/` paths only.
- No page under `docs/` may point at `design/`.

Stale text to correct in passing: the header of `opcode/YIELD_FROM.c`
(`:30-31`) says a kind's clone shares the delegate, and the kinds do
not clone (`:249-257`); the `yield-from` stub in `design/TODO.md` says
a KosIter delegate is "only marked finished", and it is closed.

## Rulings

Settled by the user on 2026-11-28. They are not open questions.

1. The garbage rule is correct for garbage and is not changed.
   Hand-written iteration follows it.
2. `for-each` has the responsibility when it holds the only reference
   to its iterator as the loop starts.
3. Tail-call promotion is not permitted inside a `for-each`.
4. `yield-from` always has the responsibility.
5. A transform has the responsibility for a source it holds alone,
   tested when it closes, on an explicit close and at its own end
   alike. A source held elsewhere is garbage's.
6. An awaiting close is preferred over a synchronous one wherever the
   iterator has it.
7. The transform close tests that hold their source in a local change
   expectation.
8. The comprehension expansions are reworked so their loop holds the
   iterable alone.

## Status

Withdrawn except for `yield-from`; see the status line at the top.
