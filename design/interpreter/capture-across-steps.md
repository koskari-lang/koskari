# Continuation capture across a step in flight

A `call/cc` capture crosses a generator, a `yield-from`, a transform's
step frame and a request waiting on its source's iterator. Each is a
case of the one contract this note gives for a step in flight under
capture and application. For 0.4.0.

**See also:** [EVALUATOR.md](../EVALUATOR.md) §2.4.1 (provider
stepping), §5.7 (generator node), §6.4 (capture and application), §6.6
(winding across a yield), §8.2 (resumes);
[FLATTENING.md](../FLATTENING.md);
[generator-return-value.md](generator-return-value.md).

## A step in flight

A step in flight keeps state in three places:

- the stepping frame's resume: a `KosResumeKind` and its state;
- the nodes the provider put on the chain above that frame: a called
  function's frame, a transform's step frame, a GEN and the
  generator's span;
- the provider object: its busy mark, and whatever its step keeps
  there (`KosTransform.pending`, `KosTransform.idx`, `map`'s row, a
  generator's `KosGenState`).

A capture copies the first two through `kos_dyn_capture` and says
nothing to the provider. What a step keeps on the provider object is
held by the resume kind's `capture`; a generator's state record is not
copied, and takes the root of the copy's span as the piece above the
applied GEN copy is linked.

| In flight | Answer | Where |
| --- | --- | --- |
| for-each step | the FOREACH copy takes a reference to the request's iterator; the three step kinds share their state | `kos_dynforeach_capture` and `kos_dynforeach_apply`, `eval/eval_iter.c:1325` |
| `next`, `send`, `throw`, `close`, as instructions and as called values | the state is the iterator, cloned by a new reference | `kos_resume_clone_object` |
| splat, `apply`, unpack | the record is copied with a slice of its partial list | `collect_state_clone` |
| `demand`, `demand-iter`, a procedure, `apply`'s call | the state is handed on as it is | `kos_resume_clone_shared` |
| a transform's step frame (`filter`, `zip`, the `koskari.itertools` set, `demand-iter-step`, `map` over a source that installs) | the kind's `capture` holds what the step keeps on the transform, and its `apply` opens the step again | `KOS_TRANSFORM_STEP_KIND_OF`, `transform.h` |
| `yield-from`, a delegate's step or its close | a step kind; the state is the delegate, cloned by a new reference | `YF_KIND`, `opcode/YIELD_FROM.c` |
| `yield-from`, its operand's iterator not yet in hand | no step is open; the state is cloned by a new reference | `yf_acquired_kind`, `opcode/YIELD_FROM.c` |
| a request waiting on its source's iterator | `capture` and `apply` through the waiting request's kind | `iter_pending_kind`, `eval.c` |
| GEN | the copy holds the owner and the state record, under the source's id; the span above it is copied node by node, as the rest of the chain is; the copy's enter opens the generator's step | `kos_dyngen_capture`, `kos_dyngen_apply` and `kos_dyngen_enter`, `dynchain/dyn_gen.c` |

A `map` over a sync source installs only the called function's frame
for its step and keeps nothing on the object between the call and its
return. A `filter` over the same source installs its step frame.

No capture meets an await kind. The `ka_install` kinds are entries that
put the awaited frame in the await frame's place (`coro.c:1028`), and
`kos_await_revive_resume_kind` is set as the evaluation leaves
(`eval/eval_await.c:178`). A capture inside a coroutine or a `defer`
awaited from Koskari succeeds.

`KOS_FRAME_STEP_COPIED` says a frame's resume holds no open step of
its iterator. Only a frame whose resume is of a step kind carries it.
It is set by `kos_dynframe_capture` and `kos_dynframe_apply` on a copy
whose resume went through the kind's `clone`, by `kos_dynframe_keep`
for a frame kept by a shift, by `goal_apply_restore` on a live frame
whose resume a transfer put back, by `kos_dyngen_enter` on the frames
of a resting span it frees, and by `kos_dyn_foreach_end_step`.
`kos_dynframe_take_step` reads and clears it, on the delivery path
(`kos_frame_step_over`) and on the paths that give a step up. A frame
that carries it is delivered its value and tells the provider nothing.
A frame that does not gives its step up through the kind's `abandon`,
which finishes the provider as not exhausted
(`kos_next_state_abandon`).

An application restores the seam's run: the seam down to and including
its frame gets back the operands, pc and resume it had at the capture
(`kos_xfer_goal_capture_restore`). No frame beneath the seam's frame
can have run since the capture, because each is halted in a call to a
frame that is still on the chain. A frame matches its template copy by
node id and caps (`kos_dyn_node_same_phase`). A called function's frame
and a transform's step frame are new instances at each step
(`kos_dyn_push_ready_frame` resets the id), so a continuation captured
in a `map`'s function and applied inside a later step finds its seam at
the consumer frame and puts that frame back at the capture point.

The prompt seek of a `shift` or an `abort` denies at a GEN by a test of
its own (`kos_prompt_seek`, `dynchain.c`).

A `call/cc` continuation is dead when its context's token has no
evaluation on the C stack (`cont.c:195`). A token is cleared by
`KosContext_Recycle`, by the context's teardown, and as a step Python
made of a generator goes back to Python with no recycle (Contexts). A
context recycled after each step, as a transform's is under a Python
caller, makes a new token at each.

## Rules

1. **What a step needs to go on is held with the chain.** A capture
   copies the stepping frame and the nodes above it. Whatever a step in
   flight reads after its next delivery is in one of those, is copied
   by the resume kind's `clone`, or is held by the kind's `capture`.
2. **A provider has at most one open step, held by one frame on one
   live chain.** A frame in a template holds none. Attaching a copy of
   a node the provider put on the chain for its step, a GEN or a
   transform's step frame, opens a step through the provider, and a
   provider with a step in flight elsewhere refuses, as it refuses a
   second `next`. For a generator this is its invariant: one span,
   resting in the state record or installed under one GEN.
3. **An application puts every frame that has run since the capture
   back at the capture point.** Beneath the seam those are the seam's
   frame and the frame beneath each GEN.
4. **A refusal names what refused.** A kind whose state no
   continuation can hold is captured as a dud, whose apply refuses by
   the kind's name. A provider refuses with its own error.
5. **A continuation resumes flow, not an iterator's state.** What a
   step holds between its resumes comes back; how far a generator or a
   source has run does not.

## The contract

Two verbs act on a node of a continuation, and both copy:

- **capture** creates a copy from a live node for use in a template;
- **apply** creates a copy from a template node and sets it up as a
  live node.

Neither calls the other. Each is a switch on the node kind to a static
in that kind's own file under `dynchain/`, and each calls the kind's
clone where a plain copy is what it needs.

| Function | From | To | When |
| --- | --- | --- | --- |
| `kos_dyn_capture` | a live node | a template node | a `call/cc` capture; a shift's copy of its prompt |
| `kos_dyn_apply` | a template node | a copy for an attach | `kos_invoke_prepare`, before anything leaves |
| `kos_dyn_enter` | that copy at `dyn_top`, nothing above it linked | the same node, live | ENTERING, the node a split point of the copy |

Apply is two calls because a transfer makes its whole copy before it
leaves and sets each node up as it enters.

A capture takes a frame's resume through the kind: a `capture` when
the kind has one, else its `clone`. It copies a TRY or FINALLY that is
handling an exception with the exception held frozen. For the other
kinds it is the kind's clone. Apply's copy is the kind's clone for
every kind: a template frame whose kind has a `capture` holds a
capture object, which the copy shares.

A frame has three functions for this in `dyn_frame.c`:

| Function | Makes | Decides |
| --- | --- | --- |
| `kos_dynframe_copy` | the frame without its resume | nothing |
| `kos_dynframe_apply` | the copy of a template's frame for an attach, with the resume as it stands: a held capture shared, any other state through the kind's `clone` | nothing; a template's resume of a kind with neither is a `SystemError` |
| `kos_dynframe_capture` | the copy of a live frame for a template: for a kind with a `capture` the copy holding what `capture` answers, else the state through the kind's `clone` | nothing; a kind with neither a `capture` nor a `clone` is a `SystemError` |

A shift keeps live nodes into its template without copying them
(`kos_dyn_keep_node`), and does for a kept frame what `kos_dyn_capture`
does for a copied one.

### The resume kind

- **clone.** A copy of the state that can stand in its place: the
  state handed on, a new reference to one object, a copy of a record.
- **capture and apply.** Two optional fields, for a kind whose state a
  copy cannot stand for. `capture(kind, state)` returns an object the
  template holds in the state's place; `apply(ctx, capture, live)`
  returns the live state for a frame on `ctx`'s chain. With both NULL
  the clone copies the state as it is.
- **The capture kind.** A frame or a restore record that holds a
  capture holds it under one resume kind, `kos_capture_resume_kind`:
  its `clone` is a new reference, its `clear` a release, its
  `traverse` a visit, and it steps nothing. Every capture object
  begins with a `KosResumeCapture`, which names the kind that made
  it. That kind is handed the capture only by its `apply`, found
  through the header; its `fn`, `clear`, `clone`, `traverse` and
  `abandon` are never handed one. A frame holding a capture is
  applied or taken off the chain before anything is delivered to it.
- **A step kind.** A kind whose frame takes a provider's step outcome
  through the suite is a step kind (`steps`): `clear` drops references
  and nothing else, and what the provider is told when the step is
  given up is in `abandon`. Its frame carries `KOS_FRAME_STEP_COPIED`
  when it holds no open step, which `kos_dynframe_take_step` and
  `kos_frame_step_over` read. The `yield-from` kinds that hold a
  delegate are step kinds; the one that holds the frame until the
  operand's iterator is in hand (`yf_acquired_kind`) is not.
- A kind whose state no continuation can hold, an await's, takes
  `kos_resume_dud_capture` as its `capture`: the dud's apply
  (`kos_dud_resume_kind`) refuses by the kind's name. Every kind has a
  `capture` or a `clone`.
- **A request waiting on its source's iterator.** `iter_pending_kind`
  holds a request while a Koskari `__iter__` runs for it, in a record
  that wraps the waiting request's kind and state. Its `capture` holds
  the record's request and async kind with the capture the waiting
  kind makes of its state, which names that kind; its `apply` applies
  that capture through the waiting kind, which opens the step, and
  makes the record again. A record the frame holds hands the waiting
  kind the state it holds.

`apply` is called in three places. `kos_dynframe_enter` calls it with
`live` NULL for a copy of the frame just linked: the step is opened,
and a provider with a step open elsewhere refuses with its own error.
`goal_apply_restore` calls it for a restore record that holds a
capture, with the state the live frame holds when that frame kept its
step open under a kind with the same `apply`: an `apply` that answers
with that state has put the capture on it, and the frame's resume is
not cleared. `iter_pending_apply` calls the waiting kind's `apply` for
the capture its own capture holds, with the state a held record
carries when that record's kind has the same `apply`.

### The node kind

No node kind refuses a capture. A `dyn-wind` or a `with` with a segment
in flight is copied whole, by its own capture for a `call/cc` and by
the keep for a shift (`kos_dyn_unlink_top_keep`): its phase, what it
stored for after its leave, and the exception an after segment or an
`__exit__` handles. Its copy's enter runs nothing, and the return of
the segment's copy settles it. A segment a transfer or a generator's
winding runs returns to that goal, so its node is copied as a dud
(`KOS_DYNF_DUD`), whose enter raises `KoskariPromptUnreachable`. The
seam search matches a node copied in flight against the live node in
that phase only beneath the pair of frames the segment runs in, so a
continuation applied inside the call it was captured in neither leaves
nor enters the node, and one applied inside a later call of the same
segment has that call left and its own put in its place. Three kinds
have an apply:

- a TRY or FINALLY captured while handling an exception:
  `kos_exc_slot_in`. The capture copies its slot frozen, holding the
  region's own exception (`kos_exc_slot_capture`, from
  `kos_dyntry_capture` and `kos_dynfinally_capture`): the capture
  walk carries the handler-visible state down the chain, from what the
  thread shows; each handling region's copy takes it and gives the
  walk what the region displaced. The live slot is not touched;
- a FRAME holding a capture: the `apply` of the kind the capture
  names;
- a GEN: below.

A node with an apply is a split point of the copy made for an attach
(`kos_dyn_clone_segment`), as a node that winds is. The apply is that
node's enter.

### The provider suite

`KosIterSlots` has one slot for this: `ki_open`, a step opened for a
copy of the provider's GEN. A GEN's apply asks `ki_busy` first, so a
generator with a step in flight elsewhere refuses as it refuses a
second `next`; `ki_open` then marks the generator as stepping and
clears `closed`. A provider whose own node is a frame, a transform,
opens its step in its resume kind's `apply`. A Python iterator and a
class with a Koskari `__next__` have no suite and are told nothing.

A provider's own node, once applied, clears `KOS_FRAME_STEP_COPIED` on
the frame beneath it (`kos_dynframe_holds_step_beneath`), whose resume
takes the step's outcome and finishes it.

A consumer kind's frame opens nothing at an attach. A copied frame with
no node of its provider above it, as over a `map` with a sync source,
is delivered its value and tells the provider nothing.

### How a copy goes on, and how that fails

A transfer attaches its copy a piece at a time. A piece ends at the
next split point, a node with an enter of its own: one that winds
(`KOS_DYN_CAP_WINDS`), whose enter is its thunk, or one with an apply.
ATTACHING links the piece; ENTERING runs the split point's enter with
only the nodes outside it on the chain; the next piece goes on above
it.

1. **The seam's run is put back,** before the first piece goes on.
   The steps its frames hold are given up (`goal_restore_end_steps`):
   giving a step up finishes the provider as not exhausted, which
   takes off the mark an apply is about to set. The restore then puts
   back operands, pcs and resumes (`goal_apply_restore`), and applies
   a resume held as a capture. The seam's frame is the live one, so
   its pcs go into the live registers, and the first piece's register
   load flushes them back into it.
2. **A piece is linked and its registers loaded.** The node it went
   onto, the seam or the split point entered before it, is told what
   rests on it: a GEN takes the piece's bottom as the root of its
   generator's span, and marks the piece's frames as running in demand
   when the generator does.
3. **The split point is entered.** A wind runs its `before` thunk. A
   GEN opens a step of its generator; a frame takes its live resume
   from the kind's `apply`; a TRY or FINALLY puts its exception back.

An enter that fails is one event whichever kind the node is: a thunk
that raises, a provider that refuses. Nothing above the node was
linked, the rest of the target is freed with the goal, and the raise
goes on from beneath the node. A wind whose thunk raised is left
without its `after`; a node whose apply refused comes off the chain as
a copy that never went on (`goal_drop_refused`). A capture the restore
puts back in step 1 can refuse too: no piece is linked yet, and the
raise goes on from the seam's run as far as the restore left it.

A GEN has its span's root only once the piece above it is linked, so
a refusal never leaves a generator naming nodes that did not go on.

### The restore beneath a GEN

A generator's span stays on the chain from one step to the next, and
the frame beneath its GEN runs in between. With the seam inside a span
that frame has run since the capture and is not in the seam's run.

`kos_xfer_goal_capture_restore` goes on past the seam's frame: for
each GEN beneath the seam, down to the root, it records the run from
the GEN's parent down to and including its frame. A frame beneath a GEN
both chains hold has its step open at the GEN above it, so for those
runs the restore gives no step up, drops the live resume's references,
puts the template's clone in its place, and leaves
`KOS_FRAME_STEP_COPIED` clear. A record whose template frame holds a
capture takes a reference to the capture, and hands the live state to
the kind's `apply` as above. The regions of such a run are the live
ones, in the phase the template has them in, or the seam would be
beneath them.

`KosLiveRegs` holds no pc and a node's segment slot keeps its address
through a restore, so the registers a generator's state record holds
for the frame beneath it (`host`) stay good.

## Generators

**The GEN clone.** The clone copies the owner and the state pointer.
While a generator is installed and no winding is in progress, its state
record holds only `host`, `bottom`, `base_depth` and the busy mark, all
of which the attach records again, so the template needs nothing from
the record. The clone keeps its source's node id. A GEN rests in the
state record between installs and is reused (`kos_dyngen_new`), so a
generator has one GEN id for as long as it has a span, and
`kos_chain_common_ancestor` takes a live GEN and its copy as the same
extent.

**Winding.** While a step enters the winders a yield left, or a yield
leaves them, the record also holds the winding lists and the goal. No
capture is made then: it would be inside a `dyn-wind` or `dyn-with`
with a segment in flight, which refuses. An application from inside
such a segment leaves the winder, which never matches its template
copy, and that voids the winding goal; giving the goal up empties the
lists (`goal_winding_died`, through `kos_dyn_gen_wind_reset`).

**Owners.** An installed GEN borrows its owner and holds no reference.
A template can outlive every record that steps the generator, so a GEN
in a template, and a copy of one until it is applied, holds a
reference to its generator (`KOS_DYNF_OWNER_HELD`), which the node's
traverse visits and its free releases. An application's seam search
(`kos_chain_common_ancestor`) counts the GENs both chains hold below
the seam, which is what makes it record the runs beneath each GEN.

**Applying a GEN copy** (`kos_dyngen_enter`). It is the splice of
`kos_dyn_gen_splice`, with the span above the GEN coming from the
template. The copy is a split point, applied at `dyn_top` with its
span not yet linked. It asks `ki_busy`, which refuses a generator with
a step in flight elsewhere, and calls `ki_open`, which marks the
generator as stepping and clears `closed`. Then it:

- frees the span resting in the state record, and the GEN resting
  there, if there are any (`kos_gen_state_clear`). Each frame of that
  span with a step kind's resume is first given
  `KOS_FRAME_STEP_COPIED`, so no `abandon` runs and a `yield-from`
  delegate is not closed. Nothing of the span is run: a `try`,
  `finally` or plain `with` is local to its body and a transfer never
  runs it, and the span's `dyn-wind`, `dyn-with` and `parameterize`
  nodes were left at the yield that rested it. An iterator the span
  held the last reference to is collected as any dropped iterator is;
- empties the state record's effect and winding lists in the same
  call, which named nodes of the freed span;
- records `base_depth` as the splice does;
- clears `host.top` and `frozen.top`: the yield's freeze rebuilds the
  consumer's registers from the chain, and the install after it loads
  what that freeze records;
- sets `started`;
- gives up the copy's reference to the generator
  (`KOS_DYNF_OWNER_HELD`), which a linked GEN borrows;
- clears `KOS_FRAME_STEP_COPIED` on the frame beneath.

A node a piece is linked onto is told so (`kos_dyn_piece_linked`, a
switch on the node kind as the verbs are), and only a GEN has anything
to do (`kos_dyngen_piece_linked`): the record takes that piece's
bottom as `bottom`, and the piece's frames are marked as running in
demand when the generator does. A seam that is a GEN takes the first
piece the same way.

Nothing of the copy's own effects comes from the state record. A TRY
handling an exception is installed as a frozen region and a
`parameterize` is entered by ENTERING, as for any copy.

**Delivery.** The continuation's value goes to the copy's top frame, at
the capture point, as for any continuation. No placeholder is pushed:
the capture point is not a yield.

**`closed` is cleared because one transfer can do both.** With the seam
below the GEN, LEAVING unlinks the live GEN, and `kos_dyngen_finish_owner`
marks the generator closed. ATTACHING then links a copy of the same
generator. A generator that has a span installed is not closed.

**Where the continuation is applied.**

| Applied | Seam | What happens |
| --- | --- | --- |
| in the step that captured it | inside the span | the frames above the seam are left and their copies attached; the GEN is shared |
| in a later step, the GEN linked onto the node it was on at the capture, the regions beneath it in the phase they were captured in | inside the span | the same, and the frame beneath the GEN goes back to the capture point with its step open |
| in a later step, the GEN linked onto another node (another frame, or a block the same frame entered for that step), or a region beneath it in another phase | below the GEN | the live GEN is left and the generator finished; the copy is attached and the generator has a span again |
| from the consumer, the generator resting | below the GEN | the copy is attached and the resting span freed |
| from the consumer, the generator finished or closed | below the GEN | the copy is attached and `closed` cleared |
| from another context | -- | `KoskariContinuationApply` reaches the capturing context, each context it crosses is left to its root, and the capturing context applies it as above |
| the generator busy on another chain | -- | refused as the GEN copy is applied |

**Leaving and yielding.** A transfer that unlinks a GEN
finishes its owner (`kos_dyngen_leave`). A copy's yield finds
its GEN by the skip links and freezes into the state record. A raise or
a return that reaches a GEN copy reads the owner and the state record,
as for any GEN.

**`shift` and `abort` are denied at a GEN.** A shift keeps the nodes
it unlinks into the template, which would leave a generator marked
busy with its span in a continuation. The seek tests for a GEN
itself, so a keep never meets one.

## `yield-from`

The delegating frame is a generator's, so a capture inside a delegate
reaches it once the GEN is copied. The kinds that hold a delegate are
step kinds:

- the four drive kinds are declared with
  `KOS_RESUME_KIND_STEP_THROWABLE`, a step-kind declaration that
  carries a throw kind, which `KOS_RESUME_KIND_STEP` does not;
- the clone is `kos_resume_clone_object`; the closing kinds' state is
  a pair, one object as well;
- an element's delivery ends the delegate's step through
  `kos_frame_step_over`, so a copied frame over a delegate with no
  node on the chain tells the delegate nothing, as a copied `next`
  does;
- the delegate's close is the kinds' `abandon`, and
  `yield_from_state_clear` drops references only. A copied frame does
  not run the close, and neither does a frame of a span freed by an
  attach.

The kind that holds the frame until the operand's iterator is in hand
(`yf_acquired_kind`) has no delegate and no step open, and is no step
kind.

The drive kinds hold the delegate between the delegating generator's
steps, with no step in flight at it. Their `abandon` is the close of a
delegation given up, and a copy is not the delegation's owner until a
delivery or an attach clears its flag.

## Transforms

A step frame's state is the transform, and what the step holds between
its resumes is on the transform too. A clone of the state would carry
none of it, so the step kinds have no `clone` and declare `capture` and
`apply` (`KOS_TRANSFORM_STEP_KIND_OF`, `transform.h`).

**The capture** is a `KosTransformCapture`, an object: the transform,
its source iterators by identity, `pending` and `idx`. Four shapes
cover the providers:

| Step holds | Providers | Capture | Apply |
| --- | --- | --- | --- |
| `pending` as one value, `idx` | `filter`, `compress`, `accumulate`, `takewhile`, `dropwhile`, `chain`, `cycle`, `islice`, `pairwise`, `starmap`, `demand-iter` | `pending` by reference | `pending` by reference (`kos_transform_step_capture`, `_apply`) |
| a row in `pending`, filled to `idx` | `zip`, `zip-longest` | the elements filed so far | a row of the transform's own holding them (`kos_transform_row_capture`, `_apply`) |
| a batch in `pending`, filled to `filled` | `batched` | the elements filed so far | a batch of its own holding them, `filled` their number (`batched_step_capture`, `_apply`) |
| the argument vector `row`, filled to `idx` | `map` | the elements filed so far | the vector refilled, the rest emptied (`map_step_capture`, `_apply`) |

**The apply** opens the transform's step for the frame, as
`kos_transform_step` and `kos_transform_stage` open one
(`kos_transform_capture_open`): a transform with a step open elsewhere
refuses with `ValueError`, "... is already being iterated". Handed the
live state of a frame that holds the same transform with its step open
still, it opens nothing and puts the capture on it.

**The sources.** A step's resumes finish a source through the
transform's own request for it (`kos_transform_fetched`), so a capture
is applied only to a transform that holds the sources it held. One
that has moved on (`chain`), retired a source (`zip-longest`, `cycle`)
or let go of them (a close) refuses with `ValueError`, "cannot resume
a ... step: its sources have changed".

A source whose iterable had not been asked for its iterator at the
capture is recorded as not acquired. No fetch was made of it, so the
step can finish nothing of it, and it matches whichever source the
transform holds in that position; a position that has been released
refuses. A capture inside the `__iter__` of a source is the case:
applied, `__iter__` returns again, and the iterator it hands out takes
the place of the one the request held.

**What is not restored.** How far each source has run, `closed`, and a
provider's running fields: `accumulate`'s total, `pairwise`'s held
element, `cycle`'s buffer, `islice`'s counters, `dropwhile`'s passed
mark, `zip-longest`'s live count. A step resumed from a capture goes on
from where the sources are, and a transform that had ended stays ended
once that step is complete.

**The source's node.** A step frame that waits on a source's element
has the source's own node above it in the template, a GEN or another
transform's step frame. That node's apply opens the source's step, and
the step frame finishes the source at its delivery through the
transform's own request (`kos_transform_fetched`). The transform's
step kinds are not step kinds in the sense of `steps`: the frame never
carries `KOS_FRAME_STEP_COPIED` and never gives a source's step up on
its own.

A step frame is a new instance at each step, so an application in a
later step finds its seam at the consumer frame, unless the frame is
beneath a GEN both chains hold.

A shift across a step frame keeps the frame and captures its resume in
place (`kos_dynframe_keep`); the kind's `clear` then ends the step the
frame held, and each call of the continuation opens one.

## Contexts

**A Python-stepped generator's step is one evaluation.** Its own
context drops the token as a step goes back to Python (`iterate.c`):

- at a yield, in the `KOS_RES_YIELD` case of `pyiter_step_run` and of
  `stepper_drive`. The latter clears before it tests for a close, so
  a yield under `GeneratorExit`, which Python sees as `RuntimeError`,
  drops the token as a yield of a value does;
- in `stepper_spend`, which ends a step closed while it awaits. A
  cleanup that yields there leaves the context as a yield does.

A step that ends with its chain still on the context clears the token
through `agen_iter_finish` and `KosContext_Recycle`. A yield freezes the
span off the context, so that recycle does not run, and a token left
there would count the next step's evaluation as its own: a generator
closed at such a yield is opened again by a GEN copy (`ki_open`), and
its next step from Python enters the same context.

A continuation captured in a step is dead once the step has returned,
as one captured in a step Python made of a transform is. An await
inside an async generator's step leaves the C stack and comes back in
the same step:
`stepper_drive` returns at `KOS_RES_AWAIT` without finishing the step,
and the token is kept across it. A step on a Koskari consumer's chain
returns to no C caller, so its continuations live as long as the
consumer's evaluation.

**The signal path.** A continuation applied from a context
above a Python boundary travels as `KoskariContinuationApply`. A
generator's own context is left down to its root GEN, which a transfer
never unlinks (`kos_dyngen_leave` raises `SystemError` for a
GEN with no parent), the step ends there, and the continuations
captured in that context are dead.

## What a user sees

- A `call/cc`, `let/cc` or `capture/cc` capture across a generator
  succeeds. A `shift` or an `abort` across one a Koskari frame is
  stepping succeeds too: the shift keeps the GEN with the span and the
  frames stepping it, and either finishes the generator. Across one
  Python is stepping it raises `KoskariPromptUnreachable` with boundary
  `generator`.
- A capture across a transform's step frame or a `yield-from`
  succeeds, and so does one inside the `__iter__` a transform's first
  request of a source runs.
- A continuation captured in a step that Python made of a generator is
  dead once that step has returned.
- Applying a continuation that would attach a generator's span or a
  transform's step frame while that provider has a step in flight
  elsewhere is refused at the application, with the provider's own
  busy error.
- Applying a continuation that would attach a transform's step frame
  after the transform's sources have changed is refused with
  `ValueError`.
- A `shift` across a transform's step frame succeeds.

## Implementation

### Parts

- **The step kinds.** `steps`, `abandon`, `kos_frame_step_over`,
  `kos_dynframe_take_step` and `KOS_FRAME_STEP_COPIED` serve for-each,
  `next` and its kin, the collector, and the `yield-from` kinds that
  hold a delegate. `KOS_RESUME_KIND_STEP_THROWABLE` is a step-kind
  declaration that carries a throw kind.
- **The provider suite.** `ki_busy` refuses a second step, `ki_finish`
  ends one, and `ki_open` opens one for a GEN copy.
- **The resume kind.** `capture` and `apply` on `KosResumeKind`, the
  capture kind (`kos_capture_resume_kind`) and the header every
  capture object begins with (`KosResumeCapture`).
- **The node verbs.** `kos_dyn_capture`, and apply as
  `kos_dyn_apply` and `kos_dyn_enter`; a split point for each
  node with an apply (`kos_dyn_clone_segment`); `kos_dyn_piece_linked`
  for the node a piece is linked onto.
- **The generator's state record.** `kos_gen_state_clear` frees a
  resting span and its GEN and empties the effect and winding lists.
  A freeze whose `host.top` does not match rebuilds the consumer's
  registers from the chain. `goal_winding_died` empties the lists of
  a winding goal an application voided. A GEN off the chain holds its
  owner (`KOS_DYNF_OWNER_HELD`).
- **The restore.** The seam's run, the runs beneath each GEN, and a
  restore record that holds a capture.
- **Transforms.** `KosTransformCapture` and the transforms' capture
  and apply. A step's resumes finish a source through
  `kos_transform_fetched`.
- **A request waiting on its source's iterator.** The capture and
  apply of `iter_pending_kind`, and its capture object.

### Tests

`tests/reproducers/test_capture_across_steps.py` over
`tests/reproducers/scripts/capture_across_steps.ki`: what is in flight
against where the continuation is applied.

# The end.
