# Dynnode reunification

The dynamic chain is a singly linked list of typed nodes. Every
transformation of it is written with one set of node verbs, generic
code is ignorant of a node's kind, and a continuation's capture never
refuses. This note states that model: the caps and verbs of each node
kind and of the frame resumes, as `koskari/lib` implements them.

**See also:** [capture-across-steps.md](capture-across-steps.md) (the
capture and apply contract this note extends);
[extent-wind-unwind.md](extent-wind-unwind.md);
[with-dyn-with.md](with-dyn-with.md);
[transfer-on-the-chain.md](transfer-on-the-chain.md) (a draft that
builds on this model);
[EVALUATOR.md](../EVALUATOR.md) §5 (control transit), §6 (transfer
goals), §8.2 (resumes); [JARGON.md](../JARGON.md).

## The model

- The chain is a list of nodes linked child to parent. A node has a
  kind, caps, and storage.
- A node embodies dynamic extent behaviour, local extent behaviour, or
  both. What it does is reached through a verb. What generic code may
  ask of it without a verb is a cap.
- Part or all of a chain can be copied as a template. A template can be
  applied. An application is a non-local transfer, and a transfer can
  fail.
- A continuation and a generator transfer control. Neither rewinds a
  side effect: variables, mutable values and how far an iterator has
  run stay as they are.
- Generic code names a kind in two places only: the switch that
  dispatches a verb to the static in that kind's file, and a search for
  a node of one variety, made by cap.

## Verbs

| Verb | What it is |
| --- | --- |
| **capture** | makes the template's copy of a live node |
| **apply** | makes a live copy of a template's node |
| **enter** | control is entering the node's extent: its effect goes in, its thunk runs |
| **leave** | control is going away from the node's extent: its effect comes out, its thunk runs |
| **handle** | a local signal (raise, return, break, continue) is offered to the node |

Each verb is one switch on the node kind in `dynchain.c`, calling a
static in the kind's file under `dynchain/`. A kind with no case does
nothing for that verb. Capture and apply both copy and neither calls
the other.

| Verb | Generic function | Kinds with a static |
| --- | --- | --- |
| capture | `kos_dyn_capture(node, handled)` | all thirteen, `kos_dyn<kind>_capture` |
| apply | `kos_dyn_apply(node)` | all thirteen, `kos_dyn<kind>_apply` |
| capture in place | `kos_dyn_keep_node(node)` | FRAME, NS, COLLECT, WIND, WITH, GEN |
| enter | `kos_dyn_enter(ctx, node)` | FRAME, TRY, FINALLY, PARAM, WIND, WITH, GEN |
| has enter | `kos_dyn_node_has_enter(node)`; answers whether the enter has something to do | FRAME, TRY, FINALLY, PARAM, WIND, WITH, GEN |
| leave | `kos_dyn_leave(ctx, node, ev)` | TRY, FINALLY, PARAM, FOREACH, WIND, WITH, GEN |
| unlink | `kos_dyn_unlink_top(ctx, ev)`: leave, off the chain, freed, then what the kind has left to do | WIND, WITH, GEN; any other kind leaves and is freed |
| return into | `kos_dyn_return_into(ctx, node, ev)`; answers 1 when a leave finished | WIND, WITH |
| wound out | `kos_dyn_wound_out(node)` | WIND, WITH |
| handle | `kos_dyn_handle(ctx, node, event, val, path, out)` | TRY, FINALLY, GEN, LOOP, FOREACH; WIND and WITH for a raise |
| same phase | `kos_dyn_node_same_phase(live, tmpl)`; answers a `KosSamePhase` | TRY, FINALLY, WIND, WITH |
| piece linked | `kos_dyn_piece_linked(ctx, node, bottom)` | GEN |
| restore | `kos_dyn_restore(ctx, live, copy)`, then the operand segment for every kind | FRAME, FOREACH |
| free, traverse | `kos_dynnode_free(node)`, `kos_dynnode_traverse(node, visit, arg)` | every kind |

- `kos_dyn_enter` answers a `KosOpResult`: NORMAL, the node is entered;
  REPROLOGUE or AWAIT, its thunk runs and the goal waits on the node;
  RAISE, the node did not go on.
- `kos_dyn_leave` takes the event the unlink is told. A kind with work
  that follows its free does it in its own unlink: a WIND or a WITH has
  what it stored go on, a GEN finishes its generator.
- `kos_dyn_handle` takes the value and path a return, break or continue
  carries. On CONSUMED the static has done the whole take-over and
  `*out` is the walk's answer.
- A `PUSH_*`, `POP_*` or `CLEAR_*` instruction belongs to one kind and
  calls that kind's function directly.

What follows a `leave` belongs to the transformation that made it:

| After `leave` | The node |
| --- | --- |
| free | is discarded: a pop, a raise, a transfer's LEAVING |
| capture in place | is kept by a shift and becomes a node of the continuation's template |
| nothing | rests with its generator's span, to be entered again |

## Transformations

| Transformation | Off the chain | Onto the chain |
| --- | --- | --- |
| Local push and pop: calls, the `PUSH_*` and `POP_*` instructions | `handle` or the node's completion, `leave`, free | `enter` |
| Generator `yield` and step | `leave` of the span's nodes that carry `EFFECT` or `WINDS`; the span is stashed whole | `enter` of the same nodes |
| Delimited: `shift`, then apply | `leave`, then capture in place, down to the prompt | `apply`, then `enter`, at the apply site |
| Undelimited: `call/cc`, then apply | `capture` of every node to the root, nothing leaves; at apply, `leave` and free down to the seam | `apply`, then `enter`, up to the capture |

A generator's yield is a single-use delimited continuation, which is
why it stashes its nodes and makes no template. It keeps its own code
for the splice. What it shares with the other three is the node verbs.

## Capture never refuses

A capture fails only when memory runs out. A continuation is refused
where it cannot be applied, and that is found in the transfer.

- **A dud.** A node or a resume that cannot go back onto a chain is
  copied all the same. Its copy is a dud: the verb that would set it up
  raises, naming what it is.
  - A node dud carries `KOS_DYNF_DUD`, on the template's node and on
    its applied copy. The kind's `enter` raises
    `KoskariPromptUnreachable` for it, with boundary `before`, `after`,
    `enter` or `exit` and operation `apply`. The transfer fails at that
    node, with the nodes above the seam already left, and the raise
    goes on from beneath the node as it does for any enter that fails.
  - A resume dud fails where its kind's `apply` runs, the frame's
    `enter` or the restore of the seam's frame, with `RuntimeError`
    "cannot apply a continuation across native frame '<kind>'".
- **A use that never reaches the dud succeeds.** A continuation applied
  from inside the extent it was captured in has its seam above the dud,
  and the dud is never set up.
- **A thunk in flight.** A WIND or a WITH captured while its before,
  after, `__enter__` or `__exit__` runs is copied with its phase,
  whether it is entered, and the obligation it holds.
  - Entered by its own instruction, the thunk's return goes into the node
    itself (`kos_dyn_return_into_top`), so the copy is whole. Its
    `enter` puts the copy's handled exception back on the thread
    (`kos_exc_slot_in`) and answers NORMAL, and the copied thunk frame
    above it returns into it.
  - Entered or left by a transfer or a generator's winding, the thunk's
    return belongs to a goal, which no template holds
    (`KOS_DYNF_GOAL_WAIT` on the live node). The WIND's and the WITH's
    capture and keep make the copy a dud.
- **A resume kind that no continuation can hold** has a dud capture
  (`kos_resume_dud_capture`). Those are the four await kinds.
- **A shift's seek asks nothing of the nodes it crosses.** It follows
  the skip links to its prompt, as an abort's does.
- **A GEN is crossed by an abort and by a shift.** Leaving it is the
  GEN's own `leave`. The root GEN of a generator's own context is the
  chain's root: a seek that reaches it raises
  `KoskariPromptUnreachable` with boundary `generator`, and no transfer
  starts.

## Caps

| Cap | What it says | Carried by |
| --- | --- | --- |
| `FRAME` | an activation record | FRAME |
| `OWNS_NS` | the node introduces a scope | FRAME with code, NS, COLLECT |
| `MAJOR` | the node owns an operand segment, which its constructor attaches | every kind but PROMPT, CC, GEN |
| `INTERCEPT` | the node is offered a return, a break or a continue | FINALLY |
| `LEAVES` | the node owes a completion when the frame above returns into it | WIND, WITH |
| `CATCH` | the node is offered a raise, and may take it over | TRY, FINALLY, GEN, WIND, WITH |
| `EFFECT` | the node holds state outside itself; its `enter` and `leave` act at once | PARAM and GEN for life; a TRY, FINALLY, WIND or WITH while its `KosExcSlot` holds a handled exception |
| `WINDS` | its `enter` and `leave` run a thunk, and the transformation goes on when the thunk returns | WIND, a WITH pushed by `dyn-with` |
| `DISCARDABLE` | a tail call may drop the node as it hands the frame on | NS, LOOP, FOREACH |
| `BARRIER`, `GEN`, `CC`, `LOOP_REGION` | what a search looks for | PROMPT, GEN, CC, LOOP and FOREACH while the body runs |

`EFFECT` and `WINDS` are the caps that give a node work when a span
rests and when a copy is entered. A node of a copy is a split point when
it says its enter has something to do (`kos_dyn_node_has_enter`): each
kind answers from its own state, those caps among it.

The exception slot writes its owner's `EFFECT`: `kos_exc_slot_displace`
sets it where a handled exception goes into the slot, and
`kos_exc_slot_leave` clears it where the slot gives the exception back.

## Nodes

Each kind is its caps, what it holds, and its verbs. A verb not listed
does nothing for that kind.

- **FRAME** -- `FRAME`, `MAJOR`, `OWNS_NS` with code. Registers,
  operands, a namespace.
  - capture: copies the operands and pcs and shares the namespace.
  - With a resume set, the frame's verbs go to the resume.
  - restore: the frame of the seam's run takes back the pcs and the
    resume its copy holds. Its operands come back with its segment, as
    every node's of the run do.
- **NS** -- `OWNS_NS`, `MAJOR`, `DISCARDABLE`. **COLLECT** --
  `OWNS_NS`, `MAJOR`. A scope.
  - capture: shares the scope, revealed.
- **LOOP** -- `MAJOR`, `DISCARDABLE`, `LOOP_REGION` while its body
  runs. Break and continue pcs, a result.
  - handle: a break ends the region; a continue keeps the result and
    sends the frame to the continue pc (`kos_dyn_region_continue`).
- **FOREACH** -- as LOOP, with the iteration request and its iterator.
  - capture: shares the iterator.
  - leave: ends a step in flight. It asks the live frame to end the
    step (`kos_dynframe_end_region_step`) and finishes its request. The
    step's resume is the frame's: a transformation that frees a FOREACH
    above a frame that stays clears that frame's resume itself.
  - restore: a FOREACH of the seam's run ends its step the same way,
    before the run's frame gives its resume up.
- **TRY** -- `CATCH`, `MAJOR`; `EFFECT` from where it takes a raise.
  Its handled exception.
  - handle: catches a raise.
  - leave: takes its handled exception off the thread
    (`kos_exc_slot_out`). enter: puts it back.
  - capture: holds the handled exception in the copy.
- **FINALLY** -- as TRY, with `INTERCEPT`.
  - handle: takes a raise, return, break or continue to run its body.
    No transfer runs the body.
- **PARAM** -- `EFFECT`, `MAJOR`. Its cells, and the cells it displaced.
  - enter: swaps its cells into the context's table. leave: swaps the
    displaced ones back.
  - capture: shares the cells.
- **WIND** -- `LEAVES`, `WINDS`, `CATCH`, `MAJOR`; `EFFECT` while its
  after thunk handles an exception. Its code, its phase, an obligation.
  - enter: runs before. leave: runs after.
  - leave with a thunk in flight, under any event: runs nothing. What
    the thunk handles comes off the thread to rest in the node, which
    keeps its phase and its obligation.
  - handle: a WIND whose body was running takes a raise. The exception
    goes onto the node and the after thunk runs as its handler.
  - capture: an idle one is copied idle and not entered. One in flight
    is copied as under "Capture never refuses".
- **WITH** -- `LEAVES`, `CATCH`, `MAJOR`; `WINDS` when pushed by
  `dyn-with`; `EFFECT` while its `__exit__` handles an exception. Its
  manager, its phase, an obligation.
  - Plain: `leave` runs `__exit__` for a local signal and runs nothing
    under a transfer. `enter` does nothing.
  - From `dyn-with`: `enter` and `leave` call `__enter__` and
    `__exit__`.
  - A thunk in flight, a raise offered, and capture: as a WIND.
- **PROMPT** -- `BARRIER`. A tag.
  - No `handle`: the frame on it ends it by returning
    (`eval_prompt_return`). A raise crosses it.
- **CC** -- `CC`. A resume pc. Found by cap.
- **GEN** -- `CATCH`, `EFFECT`, `GEN`. Its owner, borrowed.
  - enter: claims the generator; fails when the generator is running
    elsewhere.
  - leave: gives the claim up.
  - handle: a raise at a GEN at `dyn_top`. A root GEN converts an
    escaping stop and answers CONSUMED with the boundary raise. A
    flattened GEN converts and passes, and the walk's unlink leaves and
    frees it.
  - unlink: frees the node, then finishes the generator
    (`kos_dyngen_unlink`, `kos_dyngen_finish_owner`). The free touches
    neither the owner nor the state record.
  - capture in place: the kept node takes a reference to its owner
    (`KOS_DYNF_OWNER_HELD`) and the generator is finished until a copy
    of the GEN is entered.
  - capture: holds the owner. apply: the generator takes the copied
    span as its own.
  - piece linked: ENTERING runs a split point before the piece above
    it is linked. This verb writes the two facts that exist only after
    the link: the span's bottom, which the freeze reads from the state
    record, and the demand marks on the piece's frames.

Two tests of a GEN stay outside its verbs:

- **A returning frame.** `kos_return_is_region`,
  `kos_return_is_region_resume` and `eval_event_return_at_frame`
  choose where a returning frame's value is delivered, which is the
  evaluator's work.
- **A raise in the frame standing on a GEN.** `kos_dyngen_frame_raised`
  in `dyn_gen.c`, called by the walk behind a test of
  `KOS_DYN_CAP_GEN`. The conversion precedes the frame's traceback
  entry, and frame and GEN are freed together, so it is not a `handle`
  after a pop.

## Resumes

A resume is a second set of behaviours that overrides its frame's for
as long as it is set. It reveals no extent of its own. The frame's
verbs reach it, and it adds two:

| Verb | `KosResumeKind` |
| --- | --- |
| **deliver** | `fn` |
| **throw** | `throw_kind` |
| **capture** | `capture`, or `clone` |
| **apply** | `apply`, or `clone` |
| **leave** | `abandon`, then `clear` |

Every kind has a capture and an apply. A kind answers a continuation in
one of three ways:

| Answer | Capture and apply | Kinds |
| --- | --- | --- |
| **shared** | the copy uses the same state, and the iterator streams on | a call's result (`demand`, `demand-iter`, a procedure, `apply`'s call); the for-each step; `next`, `send`, `throw`, `close`; `yield-from` |
| **held** | capture copies what the step has accumulated, apply opens a step with it | a transform's step (`map`, `filter`, `zip`, the `koskari.itertools` set); a request waiting on its source's iterator; splat, `apply` and unpack, by a copy of the record and its partial list |
| **dud** | capture copies a marker, apply raises by the kind's name | the four await kinds |

A shared step kind's copy holds no open step (`KOS_FRAME_STEP_COPIED`)
until its frame asks again. A held kind's apply opens one, and a
provider with a step open elsewhere refuses with its own error.

## Signals

- **return.** The nodes above the frame get their completion or
  `leave` and are freed, then the frame. The value goes to the node
  beneath: a frame's stack or resume, a `LEAVES` node's completion, or
  an `INTERCEPT` node's `handle`.
- **raise.** From the top down, a node with `CATCH` is offered
  `handle`; one that passes, and any other, is freed, running no code
  as it goes. A frame's resume takes the failure before the frame is
  freed.
- **break, continue.** The nearest `LOOP_REGION` is found; the nodes
  above it leave as for a return.
- **yield.** The GEN is found. The span's nodes that carry `EFFECT` or
  `WINDS` leave, top down. The span is stashed whole and the GEN
  leaves. The consumer takes the value.
- **step** (`next`, `send`, `throw`, `close`). The GEN enters, the span
  is spliced above it, the same nodes enter, bottom up, and the value
  or the exception is delivered at the yield.
- **capture.**
  - `call/cc`: `capture` of every node from the CC's parent to the
    root.
  - `shift`: the prompt is found; each node above it leaves and is
    captured in place.
- **apply.**
  - Undelimited: the seam is the lowest common ancestor of the live
    chain and the template. Live nodes above it leave and are freed.
    The template's nodes for the seam's run are copied by `apply`
    (`kos_xfer_goal_apply_run`), and each live node of the run takes
    back what its copy holds (`kos_dyn_restore`), top first. The
    template's nodes above the seam are applied and entered, bottom up.
  - Delimited: the template's nodes are applied and entered onto the
    apply site, and the segment's return comes back there.

## The seam search

The search matches a live node with a template's node by id and by
phase. `kos_dyn_node_same_phase` answers a `KosSamePhase`: no, yes, or
yes where the pair above the two matches
(`KOS_SAME_PHASE_IF_ABOVE_MATCHES`).

A WIND or WITH whose template was made with a thunk in flight gives
the third answer for a live node in that phase. The node records the
phase and not which run of the thunk it is, whose frames stand above
it. The search takes the answer as a match beneath a matched pair and
as a mismatch at the top of a run. A continuation applied inside the
thunk it was captured in then has its seam above the node, and one
applied inside a later run of that thunk has it below. The search
reads no phase itself.

## A GEN's identity

A GEN's node id names one install, as a called function's frame and a
transform's step frame are new instances at each step. The id is set
to 0 when the GEN rests (`kos_dyngen_rest`) and minted on first read,
so a generator no continuation captures never mints one. A template's
GEN then matches a live GEN only within the step it was captured in,
and the parents of a matched pair are one node.

- A continuation applied within that step has its seam above the GEN.
- One applied after the generator was stepped again has its seam at the
  consumer's frame. The live span is left, and the template's span is
  applied in its place. The span's `dyn-wind` and `dyn-with` run their
  leave and their enter.
- The seam search compares GENs as it compares any node, and an
  application restores the seam's run alone.

## Not taken

### A run of nodes with no skip bit moves as one unit

An experiment, a possible optimization kept only on a counter
comparison.

- **Changes.** `goal_leave`: from `dyn_top` down to the next skip-bit
  node or the seam, the run's nodes get their `leave` and their free or
  keep, and `dyn_top` is committed once for the run. For a keep the run
  goes under the template with one relink.
- **What it saves.** FRAME, LOOP, FOREACH, NS, COLLECT and CC carry no
  skip bit. For each node of a run beyond the first: one register
  retarget (`kos_dyn_commit_dyn_top`) and, for a keep, the relink of
  `goal_keep_node`. The `leave`, the kind's keep, the frame count and
  the skip link of a node that named the seam stay per node.
- **What it needs.** `kos_dyn_commit_dyn_top` retargets from the
  node's own caches only for a pop to the parent; any other new top
  takes `kos_dyn_resync_chain` and the restamp. A run needs a retarget
  of its own to come out ahead.
- **Behaviour.** The frees of a run come after every `leave` of the
  run, where today each node is freed, which can run Python, before the
  node beneath it is left. FOREACH's is the one `leave` in a run that
  acts.
- **Proof.** The existing suites, and the length of the runs in the
  shift kernels, not yet measured. Kept only when the shift kernels
  fall and none rises.

### Left out

- The return path's tests of the node beneath a frame.
- The generator's freeze, splice and install, and the provider's claim
  at a step. A GEN's `enter` is the application's; an install does not
  call it.
- An exception class of its own for a failed application.
