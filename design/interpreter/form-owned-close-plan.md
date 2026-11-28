# Form-owned close: implementation plan

The work order for
[form-owned-close.md](../archive/form-owned-close.md). That
note holds the rule, the rulings and the test lists; this one holds
what each piece changes in the code, and where the code differs from
what that note assumed.

Line numbers are as of commit `e43dc7f6`.

## Status

All four pieces implemented on 2026-11-28, uncommitted. The user
documentation pages are updated. Not done: corpus records, the
`design/TODO.md` stub, `make test-pyversions`.

Three existing tests are red and await a ruling, since none is in the
design's "Existing tests" table:

- `tests/lib/test_kosmap.py::TestKosMapSourceCleanup::test_suspending_cleanup_releases_yield_once`:
  the sync view's `close()` throws `GeneratorExit` under demand
  (`pyiter_close`, `iterate.c:1543-1590`), so the flattened close of a
  source whose cleanup awaits raises `KoskariSyncViolation` where it
  returned quietly.
- `tests/reproducers/test_yield_from_delegate_close_error.py`, both
  tests: a delegate's close error is raised from the delegating
  generator's `aclose` where the tests expect one unraisable report.

Where the implementation differs from the steps below:

- yield-from has one closing resume function under three kinds (one
  per delegate clear), not a separate emit and await function.
- `KosChain` keeps `kos_transform_throw`: its source and series are a
  two-slot view (`srcs[2]`), which the base's close walks.
- A transform releases the source whose end ended it
  (`kos_transform_spent`), so its own end does not close that source
  again.
- A for-each closing a provider under an exception in flight throws a
  `GeneratorExit` whose `__context__` is that exception. A cleanup
  error then chains as error, `GeneratorExit`, body exception;
  `kos_exc_supersede_chain` keeps an existing `__context__`, so the
  body exception would otherwise be lost.
- The return-site in-flight test (finding 2 and 3's remedy) is not
  made. The counters showed no regression on async_generators,
  list_each, yieldfrom, starmap and call_kw; none of those kernels is
  known to run an owning loop, so the paths in findings 2 and 3 are
  unmeasured.
- `tests/lib/test_asyncgen_context.py:155-156` is unchanged: its
  generator is held by a local and a parameter, so the comment is
  still true.

## Where the code differs from the design

### 1. A fresh python iterator also reads a count of one

`PUSH_FOREACH` acquires through `kos_iter_acquire`
(`eval_iter.c:49-61`). For a list, `PyObject_GetIter` returns a new
`list_iterator` whose only reference is the loop's. By the design's
test every loop over a list, a range or a dict would set
`KOS_DYN_CAP_LEAVES`, carry a skip bit, and pay the costs in findings
2 and 3 with nothing to close.

`PUSH_FOREACH` sets the capability only when both hold:

- the iterator's reference count is one, and
- the iterator can be closed: its request kind is
  `KOS_IREQ_KIND_PROVIDER`, or its type has `aclose` or `close`.

The method that the close calls is still looked up at close time. The
lookup at loop start only answers whether one exists. It costs up to
two type-cache probes for a non-provider iterator held alone, which
the design's Cost table does not list for `PUSH_FOREACH`.

### 2. The region-resume fast return refuses a LEAVES parent

`kos_return_is_region_resume` (`eval.c:2989-3025`) returns 0 when the
parent node has `KOS_DYN_CAP_LEAVES` (`:3006`). Its shape is a
provider's code-less step frame returning into a for-each region whose
loop frame has the step resume set. With an owning loop over a
transform, `(for-each [x (map f (make-gen))] ...)`, every element
takes the general return path instead.

`eval_region_return` (`eval.c:2972`) and `eval_prompt_return`
(`eval.c:3110`) test the same capability. The first is the design's
"a callee return into an owning loop's node" row: every call that
returns into the body's node runs
`kos_eval_post_opcode_control_returned_after_hook` and
`kos_dyn_settle_top`.

### 3. A yield inside an owning loop fails the freeze's one-step test

`kos_dyn_gen_freeze_as` (`dyn_walk.c:88`) takes its fast branch when
`kos_dyn_skip_from(ctx_active)` is the GEN. An owning FOREACH between
the yield and the GEN carries a skip bit, so the test fails and the
freeze calls `kos_dyn_effects_collect_winds` (`dynchain.c:1022-1056`),
which walks the skip links and lists nothing for the FOREACH
(`kos_dyn_effect_lists`, `dynchain.c:1535-1555`). `kos_dyn_find_gen`
(`dyn_gen.c:163-174`) visits one more node per yield as well.

After piece 4 every `each` comprehension is this shape: its loop holds
the iterable alone and its body yields.

### Remedy for 2 and 3

The three return sites test "a leave is in flight" in place of the
bare capability. `kos_dyn_settle_top` already returns at once for a
node not in flight (`dynchain.c:1654-1655`), so the result is the
same and a WITH or WIND body gains the same saving. This needs the
phase readable inline at those sites; `kos_dyn_extent_in_flight`
(`dynchain.c:1639-1645`) is out of line and dispatches on kind.

Finding 3 has no remedy planned. Its cost is read from the counters.

Both are hot-path changes: each is kept only on a counter comparison
against the baseline, and withdrawn otherwise.

### 4. A transfer does not reach kos_dyn_foreach_unwind for a LEAVES node

Today a FOREACH leaves through `kos_dyn_release_top` or
`kos_dyn_uninstall_handler`, and both call `kos_dyn_foreach_unwind`
(`dyn_walk.c:191-192`, `dynchain.c:2736-2738`). A node with `LEAVES`
takes the other branch of `kos_dyn_unlink_top_take`
(`dynchain.c:2584-2602`). Under `KOS_XFER_EVENT_TRANSFER` that branch
calls `kos_dyn_extent_abort`, which acts only on a call in flight
(`dynchain.c:1629-1636`), and nothing finishes a step in flight.
`kos_dyn_unlink_top_keep` (`dynchain.c:2820-2833`) has the same gap
for `kos_dyn_foreach_keep`.

Both sites call the FOREACH's step finish directly for an owning
node.

### 5. Five providers end with a source unfinished

Of the `closed = 1` sites under `koskari/lib/transform/`, these leave
a source that has not ended:

| Provider | Step body | Resume |
| --- | --- | --- |
| `zip` | `zip.c:349-351`, `:284-286` (strict tail) | `zip_resume_deliver` declining with a later source's `StopIteration` (`:166-168`); `zip_resume_tail_fetch` (`:212-214`) |
| `map` | `map.c:272-275` | the row fetch resume's decline |
| `compress` | `compress.c:176-178` | the selector and data resumes' declines |
| `islice` | `islice.c:231-235` | `islice_resume_skip` (`:149-152`) |
| `takewhile` | `takewhile.c:190-194` | `takewhile_stop` (`:60-66`) |

The rest (`filter`, `accumulate`, `batched`, `cycle`, `dropwhile`,
`pairwise`, `starmap`, `zip_longest`, `chain`) end because their only
live source ended, and have nothing left to close.

Each of the five ends in two places with different shapes: the step
body returns `KOS_ITER_EXHAUSTED` with no frame installed, and a
resume raises `StopIteration` from the staged frame.

## Shared piece: the close of one iterator

One helper closes one iterator from a native frame, by the design's
per-iterator table. Pieces 1 and 3 both use it.

| Iterator | Call |
| --- | --- |
| provider | `KosContext_ThrowResumeBound` (`eval.c:2290-2335`) with `GeneratorExit` and `kos_aclose_resume_kind` (`eval_iter.c:866-910`), the state an owned reference to the provider |
| python object with `aclose` | `KosContext_Call` then `KosContext_Settle`, as `kos_dyn_with_call_leave` does (`dyn_with.c:425-439`) |
| python object with `close` only | a plain call |
| neither | nothing |

`aclose_resume` already reads the three outcomes the design names: the
end or `GeneratorExit` returns `None` from its frame, an element is
"async generator ignored GeneratorExit", and any other failure
declines.

The helper lives beside `kos_iter_close` in `eval/eval_iter.c` and is
declared in `eval.h`. `kos_iter_close` (`eval_iter.c:86-139`) is not
changed: it stays the synchronous route.

The unique-reference test is one helper in `compat.h`:
`Py_REFCNT(o) == 1` on default builds, the interpreter's
unique-reference test on a free-threaded build.

## Piece 1: transforms

Files: `koskari/lib/compat.h`, `koskari/lib/transform.h`,
`koskari/lib/transform.c`, `koskari/lib/transform/chain.c`,
`zip.c`, `map.c`, `compress.c`, `islice.c`, `takewhile.c`,
`koskari/lib/eval/eval_iter.c`, `koskari/lib/eval.h`.

1. `compat.h`: the unique-reference helper.
2. `transform.c`, `close_sources` (`:254-263`): close a source only
   when the transform holds it alone. This is the set
   `kos_transform_close` closes, synchronously as today.
3. `transform.c`, a close resume kind, built with the step kinds'
   clear and traverse (`KOS_TRANSFORM_STEP_KIND_AS_IS`,
   `transform.h:456-459`). Each pass:
   - takes the previous close's outcome: a cleanup error is kept, and a
     later one raises with it as `__context__`
     (`kos_exc_supersede_chain`);
   - advances `idx` to the next source held alone and closes it with
     the shared helper;
   - with none left, ends by raising: the kept error if any, else
     `GeneratorExit` for an explicit close or `StopIteration` for an
     own end. A frame return would be read as an element
     (`iterate.c:711-716`).
4. `kos_transform_throw` (`:266-294`) on `GeneratorExit`: mark closed;
   with a source to close, stage the close frame
   (`kos_transform_stage`, `:215-242`) and answer
   `KOS_ITER_INSTALLED_VALUE`; with none, answer
   `KOS_ITER_EXHAUSTED`. The busy refusal at `:281-282` stays.
5. Two end helpers for the five providers, each taking the index of
   the source that just ended so it is skipped:
   - from a step body: with a source to close, stage the close frame
     and return `KOS_ITER_INSTALLED_VALUE`; with none, set `closed` and
     return `KOS_ITER_EXHAUSTED` as today;
   - from a resume: with a source to close, `RESUME_HOP` to the close
     kind; with none, raise `StopIteration` as today.
6. The five providers call the helpers at the sites in finding 5.
7. `chain.c`: a `ki_throw` of its own in place of
   `kos_transform_throw` (`:403`), closing the current source and then
   the series, each when held alone. `koschain_close` (`:347-358`)
   applies the same test to the series.
8. `(await (t.aclose))` from Koskari returns `None` once step 4
   answers `EXHAUSTED` or stages: `stepper_await_resume`
   (`iterate.c:1047-1110`) hands either to `aclose_resume`.

Tests, under `tests/lib/`:

- The thirteen close tests each become two (the source held in a local
  stays open and steppable; a source handed over with no other
  reference is closed): `test_koszip.py:306-323`,
  `test_koschain.py:200-210`, `test_kosmap_sources.py:388-395`,
  `test_koszip_longest.py:216-238`, `test_kosaccumulate.py:227-235`,
  `test_kosbatched.py:198-206`, `test_kosdropwhile.py:179-187`,
  `test_koscycle.py:187-195`, `test_kosislice.py:206-214`,
  `test_koscompress.py:188-198`, `test_kospairwise.py:156-164`,
  `test_kostakewhile.py:189-197`, `test_kosstarmap.py:171-179`.
- `test_kostakewhile.py:198-203` holds its source in a local and stays
  as it is.
- The design's "Transforms" list under "Tests to add".

## Piece 2: yield-from

Files: `koskari/lib/eval/eval_chain.c`,
`koskari/lib/opcode/YIELD_FROM.c`.

1. Confirm the yield-from drive kinds are the only kinds with a
   `throw_kind` (`KOS_RESUME_KIND_AS_IS_OWNING_THROWABLE`). Not yet
   checked.
2. `KosContext_ThrowAtYield` (`eval_chain.c:40-57`): drop the
   `GeneratorExit` exclusion at `:49`, so it reaches the throw kind.
3. Each throw kind, given `GeneratorExit`, closes the delegate instead
   of throwing into it, then raises a new `GeneratorExit` at the
   delegating frame through `KosContext_RaiseThrownAtYield`:

   | Kind | Close |
   | --- | --- |
   | `yf_throw_kos_iter` (`:928-948`) | `ki_throw(GeneratorExit)`, with the closing emit kind as the outcome's emit |
   | `yf_throw_py_async_gen` (`:759-783`) | `aclose()` awaited under the closing await kind |
   | `yf_throw_py_async_iter` (`:738-752`) | `aclose()` awaited when the type has it, else nothing |
   | `yf_throw_sync_iter` (`:558-573`) | `aclose()` awaited when the type has it, else `close()`, else nothing |
   | `yf_throw_sync_gen` (`:594-609`) | `close()` |

4. A closing emit kind beside `yf_emit_thrown_kos_iter`
   (`:986-992`): an element finishes the delegate and is the "ignored
   GeneratorExit" error; the end or `GeneratorExit` back finishes the
   delegate as exhausted and raises `GeneratorExit` at the frame.
5. A closing await kind: `yf_py_async_await` (`:622-654`) yields a
   completed step's result as an element (`:643-646`), so the close
   needs its own tail that drops the result and raises
   `GeneratorExit`. One kind per clear, as `YF_KIND` requires
   (`:249-261`): a python async one and a sync one.
6. A cleanup error from any of these goes through `yf_thrown_back`
   (`:463-467`), raised at the delegating generator's yield-from point
   in place of the `GeneratorExit`.
7. Unchanged: the clears (`:205-239`) and the `GeneratorExit` arm of
   `yf_take_failure` (`:442-447`), which serve a teardown and a
   delegate mid-step.
8. Correct the header at `:30-31`: the kinds do not clone
   (`:249-257`).

Tests, under `tests/reproducers/`: the design's "yield-from" list. The
comments at `test_yield_from_delegate_teardown.py:143-147` and
`:200-205` are corrected.

## Piece 3: for-each

Files: `koskari/lib/dynchain.h`, `koskari/lib/dynchain.c`,
`koskari/lib/dynchain/dyn_foreach.c`, `dyn_walk.c`, `dyn_frame.c`,
`koskari/lib/opcode/PUSH_FOREACH.c`, `CLEAR_FOREACH.c`,
`koskari/lib/bytecode.c`, `koskari/lib/eval.c`,
`koskari/serialize/constants.py`.

### The node

1. `dynchain.h`: a `KosExtent` in `u.foreach` (`:763-766`), with
   `KosDynForeach_EXTENT`, `_PHASE`, `_ENTERED` and `_OB` macros beside
   the WITH ones (`:2721-2739`). The comments that name WIND and WITH
   alone are widened: `KOS_DYN_CAP_LEAVES` (`:130-137`), the extent
   (`:508-519`), the obligation (`:461-470`), the contract
   (`:1986-2005`), `kos_dyn_release_top` (`:1860-1870`).
2. `kos_dynforeach_new` (`dyn_foreach.c:31-51`) and
   `kos_dyn_push_foreach` (`:107-121`) take the capability, so the node
   is created with it and the skip links of every node pushed above it
   are right from the first. The extent starts idle, `entered` set when
   owning, no obligation.
3. `kos_dynforeach_clone` (`:57-68`): phase idle, obligation none,
   `entered` copied, as a plain with's clone does
   (`dyn_with.c:110-121`).
4. A capturable test that refuses a close in flight or a stored
   obligation, called from the clone and from
   `kos_dyn_node_capturable` (`dynchain.c:2847-2864`).
5. `kos_dynforeach_free` (`:74-78`) clears the obligation;
   `dynnode_traverse_foreach` (`:184-188`) traverses it;
   `dynnode_to_dict_foreach` (`:81-101`) reports phase and obligation.
6. `kos_dyn_node_same_phase` (`dynchain.c:2878-2920`): a FOREACH case,
   matching while the extent is idle with no obligation.

### The opcodes

7. `PUSH_FOREACH.c`: after `Py_DECREF(iterable)` (`:44`) and before
   the push (`:49`), decide ownership by finding 1 and pass the
   capability to the push.
8. `CLEAR_FOREACH.c` (`:30`): mark the extent left.
9. `POP_FOREACH.c`: unchanged. The node it pops is exhausted.

### The leave

10. `kos_dyn_node_extent` (`dynchain.c:1234-1243`) gains the FOREACH
    kind, returning the extent only for a node with `LEAVES`.
11. `kos_dyn_extent_leave` (`:1443-1488`) dispatches to a new
    `kos_dyn_foreach_call_leave`, which in order:
    - finishes a step in flight and clears the loop frame's resume
      (`kos_dyn_foreach_unwind`, `dyn_foreach.c:153-160`);
    - stores an exception in flight as the obligation, as
      `dyn_with.c:388-393` does;
    - sets phase LEAVING and closes the iterator with the shared
      helper. For a provider the helper's frame sits above the node, so
      `aclose_resume`'s return lands in the node;
    - answers NORMAL with phase LEFT when the close finished in hand,
      RAISE when it raised in hand, else REPROLOGUE or AWAIT with the
      node left on the chain.
12. `kos_dyn_extent_settle` (`:1597-1626`): a
    `kos_dyn_foreach_leave_done` for the LEAVING case, which takes the
    close's result off the block and drops it.
13. `kos_dyn_extent_aborted` (`:1402-1407`): nothing kind-specific for
    FOREACH beyond the phase.
14. Finding 4: `kos_dyn_unlink_top_take` under TRANSFER
    (`:2587-2591`) calls `kos_dyn_foreach_unwind`, and
    `kos_dyn_unlink_top_keep` (`:2820-2827`) calls
    `kos_dyn_foreach_keep`, for a FOREACH.
15. `kos_dyn_settle_top` (`:1648-1673`) needs no FOREACH case: the pc
    is set before the leave starts (step 16), and a stored return,
    break or exception resumes as for a WITH.

### The exits

16. `kos_dyn_unwind_to_loop` (`dyn_walk.c:507-528`), BREAK on a region
    with `LEAVES`: store the break value on the node as a VALUE
    obligation, set the pc to `break_pc`, and return
    `kos_dyn_unlink_top(ctx, KOS_XFER_EVENT_NONE, 0)`. The unlink runs
    the leave and pushes the value on the revealed block. `BREAK.c`
    relays the answer as it stands.
17. RETURN and RAISE need no new code in the walks: a node with a skip
    bit already goes through `kos_dyn_unlink_top`
    (`dyn_walk.c:239-258`, `:770-798`), and a suspending leave has the
    return stored by `kos_dyn_unwind_return` (`:374-381`).
18. `continue` is unchanged: the fast path in `CONTINUE.c:65-70` and
    the walk both leave the region in place.

### Tail calls

19. `bytecode.c:2349`: FOREACH discardable 0. `EXTENT_DISCARDABLE` and
    `promote_tail_calls` (`processor.py:406-407`, `:1836-1898`) and
    `validate_tail_call_extents` (`bytecode.c:2444-2462`) derive from
    it.
20. `dyn_frame.c:558-560`: drop `KOS_DYN_FOREACH`; correct the comment
    at `:539-546` and the one at `dynchain.h:1307`.
21. `koskari/serialize/constants.py:29`: `BYTECODE_ABI_MINOR` 29 to
    30.

### The return sites

22. Findings 2 and 3: the in-flight test at `eval.c:2972`, `:3006`,
    `:3110`, kept only on the counter comparison.

Tests:

- `tests/lib/opcode/test_tail_call_extents.py:41-63`: the stream is
  refused at construction. The module docstring at `:17-18` is
  corrected.
- `tests/lib/test_opcode_enum.py:127-139`: the discardable set drops
  FOREACH.
- `tests/lib/test_code_construction.py:185-190`: docstring.
- `tests/lib/test_asyncgen_context.py:155-156`: comment.
- The design's "for-each" list, under `tests/compile/specials/`.
- One more than the design lists: a loop over a fresh list, a range
  and a dict leaves no `LEAVES` capability on its node, read from the
  chain snapshot.

## Piece 4: comprehensions

File: `koskari/bootstrap/_iter.ki`.

- `each` (`:33-48`): `(for-each [binding (take! source)] ...)` in the
  three expanding cases.
- `list-each` (`:77-101`): `for-each [binding (take! src)]:` in the
  three expanding cases.
- `dict-each` (`:120-170`): the same in the six expanding cases.

`take!` on a plain name is `takeq` (`_variables.ki:132-145`,
`compile/specials/variables.py:229-233`). The design measured the
counts it yields; the plan has not re-measured them.

Tests: the design's "Comprehensions" list, beside the existing `each`,
`list-each` and `dict-each` tests under `tests/compile/`.

## Documentation

After piece 4, from the design's "Documentation" section:
`docs/guide/control-flow.md`,
`docs/reference/specials/compile-for-each.md`,
`docs/guide/dynamic-extents.md`,
`docs/reference/specials/compile-yield-from.md`, the `yield-from`
opcode page, `docs/reference/runtime/map-and-filter.md`, and corpus
records. The `yield-from` stub in `design/TODO.md` is corrected.

## Validation

- A perf baseline before the first edit:
  `tox -qe perf -- -- --log <scratchpad>/perf.tsv`. Compared again
  after piece 3 and after piece 4. `design/perf/perf.tsv` is not
  touched.
- Each piece: `make test`, `make test-native`, `make test-asan`,
  `make test-valgrind`, each with full output to a scratchpad log.
- Piece 1 adds `make test-pyversions`, for the `compat.h` helper.
- `make lint` only if a `koskari/` Python file changes. The only one
  planned is `koskari/serialize/constants.py`, in piece 3.
- An existing expectation that turns red and is not in the design's
  "Existing tests" table is reported, not rewritten.
