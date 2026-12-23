# Dynnode reunification

The dynamic chain is a singly linked list of typed nodes. Every
transformation of it is written with one set of node verbs, generic
code is ignorant of a node's kind, and a continuation's capture never
refuses. This note states that model, the caps and verbs of each node
kind and of the frame resumes, and what in `koskari/lib` it replaces.

**See also:** [capture-across-steps.md](capture-across-steps.md) (the
capture and apply contract this note extends);
[extent-wind-unwind.md](extent-wind-unwind.md);
[with-dyn-with.md](with-dyn-with.md);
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

`free` and `traverse` complete the set. Each verb is one switch on the
node kind in `dynchain.c`, calling a static in the kind's file under
`dynchain/`. Capture and apply both copy and neither calls the other.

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
| Generator `yield` and step | `leave` of the span's nodes that carry a skip bit; the span is stashed whole | `enter` of the same nodes |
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
  raises, naming what it is. The transfer fails at that node, with the
  nodes above the seam already left, and the raise goes on from beneath
  the node as it does for any enter that fails.
- **A use that never reaches the dud succeeds.** A continuation applied
  from inside the extent it was captured in has its seam above the dud,
  and the dud is never set up.
- **A thunk in flight.** A WIND or a WITH captured while its before,
  after, `__enter__` or `__exit__` runs is copied with its phase and
  the obligation it holds.
  - Entered by its own instruction, the thunk's return goes into the node
    itself (`kos_dyn_return_into_top`), so the copy is whole: its `enter`
    runs nothing, and the copied thunk frame above it returns into it.
  - Entered or left by a transfer or a generator's winding, the thunk's
    return belongs to a goal, which no template holds
    (`KOS_DYNF_GOAL_WAIT` on the live node). The copy is a dud.
- **A resume kind with neither a `capture` nor a `clone`** has a dud
  pair in their place. Those are the four await kinds, none of which a
  capture meets today.
- **A shift's seek asks nothing of the nodes it crosses.** It follows
  the skip links to its prompt, as an abort's does.
- **A GEN is crossed by an abort and by a shift.** Leaving it is the
  GEN's own `leave`. The root GEN of a generator's own context is the
  one that cannot be left, and that fails in the transfer.

## Caps

| Cap | What it says | Carried by |
| --- | --- | --- |
| `FRAME` | an activation record | FRAME |
| `OWNS_NS` | the node introduces a scope | FRAME with code, NS, COLLECT |
| `MAJOR` | the node owns an operand segment | every kind but PROMPT, CC, GEN |
| `INTERCEPT` | the node is offered a return, a break or a continue | FINALLY |
| `LEAVES` | the node owes a completion when the frame above returns into it | WIND, WITH |
| `CATCH` | the node is offered a raise, and may take it over | TRY, FINALLY, GEN, WIND, WITH |
| `EFFECT` | the node holds state outside itself; its `enter` and `leave` act at once | PARAM, TRY, FINALLY, GEN |
| `WINDS` | its `enter` and `leave` run a thunk, and the transformation goes on when the thunk returns | WIND, a WITH pushed by `dyn-with` |
| `BARRIER`, `GEN`, `CC`, `LOOP_REGION` | what a search looks for | PROMPT, GEN, CC, LOOP and FOREACH |

`EFFECT` and `WINDS` are the caps that give a node work when a span
rests and when a copy is entered. A node of a copy is a split point when
it says its enter has something to do (`kos_dyn_node_has_enter`): each
kind answers from its own state, those caps among it.

Against the present table: PARAM gives up `WINDS`, and GEN takes
`EFFECT`.

## Nodes

Each kind is its caps, what it holds, and its verbs. A verb not listed
does nothing for that kind.

- **FRAME** -- `FRAME`, `MAJOR`, `OWNS_NS` with code. Registers,
  operands, a namespace.
  - capture: copies the operands and pcs and shares the namespace.
  - With a resume set, the frame's verbs go to the resume.
- **NS**, **COLLECT** -- `OWNS_NS`, `MAJOR`. A scope.
  - capture: shares the scope, revealed.
- **LOOP** -- `MAJOR`, `LOOP_REGION` while its body runs. Break and
  continue pcs, a result.
- **FOREACH** -- as LOOP, with the iteration request and its iterator.
  - capture: shares the iterator.
  - leave: ends a step in flight and takes that step's resume off the
    frame beneath.
- **TRY** -- `CATCH`, `EFFECT`, `MAJOR`. Its handled exception.
  - handle: catches a raise.
  - leave: takes its handled exception off the thread. enter: puts it
    back.
  - capture: holds the handled exception in the copy.
- **FINALLY** -- as TRY.
  - handle: takes a raise, return, break or continue to run its body.
    No transfer runs the body.
- **PARAM** -- `EFFECT`, `MAJOR`. Its cells, and the cells it displaced.
  - enter: swaps its cells into the context's table. leave: swaps the
    displaced ones back.
  - capture: shares the cells.
- **WIND** -- `LEAVES`, `WINDS`, `CATCH`, `MAJOR`. Its code, its phase, an
  obligation.
  - enter: runs before. leave: runs after.
  - capture: an idle one is copied idle and not entered. One in flight
    is copied as under "Capture never refuses".
- **WITH** -- `LEAVES`, `CATCH`, `MAJOR`; `WINDS` when pushed by
  `dyn-with`. Its manager, its phase, an obligation.
  - Plain: `__exit__` is its local completion; `enter` and `leave` do
    nothing.
  - From `dyn-with`: `enter` and `leave` call `__enter__` and
    `__exit__`.
- **PROMPT** -- `INTERCEPT`, `BARRIER`. A tag.
  - handle: ends the prompt when its body returns. A raise crosses it.
- **CC** -- `CC`. A resume pc. Found by cap.
- **GEN** -- `CATCH`, `EFFECT`, `GEN`. Its owner.
  - enter: claims the generator; fails when the generator is running
    elsewhere.
  - leave: gives the claim up.
  - handle: the root frame's return or raise is the generator's end.
  - capture: holds the owner. apply: the generator takes the copied
    span as its own.
  - free with its span: the generator is finished.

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
    The seam's frame gets back its operands, pc and resume. The
    template's nodes above the seam are applied and entered, bottom up.
  - Delimited: the template's nodes are applied and entered onto the
    apply site, and the segment's return comes back there.

## A GEN's identity

A GEN's node id names one install, as a called function's frame and a
transform's step frame are new instances at each step. A template's GEN
then matches a live GEN only within the step it was captured in, and
the parents of a matched pair are one node.

- A continuation applied within that step has its seam above the GEN.
- One applied after the generator was stepped again has its seam at the
  consumer's frame. The live span is left, and the template's span is
  applied in its place.
- The seam search compares GENs as it compares any node, and an
  application restores the seam's frame alone.

## What this replaces

| Present code | Becomes |
| --- | --- |
| `kos_dynframe_capturable`, `kos_dynwind_capturable`, `kos_dyn_with_capturable`, `kos_dyn_node_capturable` | gone; a dud |
| the `capturing` walk and the GEN denial in `kos_prompt_seek`; the three `kos_capture_note` calls | gone |
| the uncloneable arm of the seam's run copy (`kos_xfer_goal_apply_run`); the refusal in `iter_pending_capture` | gone; a dud pair on the kind |
| `kos_dyn_apply`, `kos_dyn_extent_enter` with its PARAM test, `kos_dyn_effect_in`, `kos_dyn_piece_linked` | one `enter` |
| `kos_dyn_uninstall_handler`, `kos_dyn_extent_leave`, `kos_dyn_effect_out`, `kos_dyn_keep_leave` | one `leave` |
| `kos_dyn_keep_node` | capture in place |
| `kos_dyn_copy_splits`, `kos_dyn_effect_lists` | a test of `EFFECT` and `WINDS` |
| the FOREACH test in `kos_dyn_release_top`, and `kos_dyn_keep_top` | FOREACH's `leave`, asked under the walk's event; a kept node of any kind goes through `kos_dyn_unlink_top_keep` |
| the GEN arms of `seam_mirrors_below`, `kos_chain_common_ancestor` and `kos_chain_seam_debug_check`; the per-GEN runs and `keep_step` of the restore | gone with a GEN id per install |

## Order of work

1. The contract: this note's tables, checked kind by kind against the
   code.
2. Capture never refuses: the duds, and the seek.
3. One `enter` and one `leave` per kind. No behaviour changes.
4. The cap changes: PARAM, GEN, and the split point and effect list
   tests.
5. A GEN id per install.
6. An abort and a shift across a GEN.
7. A run of nodes with no skip bit moves as one unit in a shift's keep
   and in LEAVING, as a generator's span does. Kept only on a counter
   comparison.

## Open points

- **The span's bottom.** `kos_dyn_piece_linked` exists so a generator's
  record learns the root of its span after an attach. With `enter` the
  one call an attach makes on a GEN, where the freeze reads the span's
  bottom from is undecided.
- **The for-each step.** Its resume keeps its state in the FOREACH node
  above the frame, the one resume whose state another node owns.
  FOREACH's `leave` reaching down to the frame is what that costs.
- **The GEN tests on the return and raise paths** (`eval.c`
  `kos_return_is_region`, `kos_return_is_region_resume`,
  `eval_event_return_at_frame`; `kos_dyn_unwind_raise`) are read as
  fast paths of `handle` and not yet checked against it.
- **What a copied thunk in flight records.** The live node's
  `KOS_DYNF_GOAL_WAIT` is never copied; the copy needs its own record
  that a goal owned the thunk's return.

## Implementation plan

Ten stages. Stages 1 to 4 move code and change no behaviour. Stages 5
to 9 each change one behaviour. Stage 10 is an experiment for after the
work is accepted, a possible optimization kept only on a counter
comparison. The tree is green and committable after each. The stages
replace "Order of work", and "Positions" closes the four open points.

### Where the plan departs from the model above

| Above | The plan |
| --- | --- |
| a split point and an effect list entry are a test of `EFFECT` and `WINDS`, with `EFFECT` on every TRY and FINALLY | the effect list's test stands, a split point is the node's own answer (`kos_dyn_node_has_enter`), and `EFFECT` is carried by state: PARAM and GEN for life; a TRY, FINALLY, WIND or WITH while its `KosExcSlot` holds a handled exception (HANDLING or FROZEN). Today a TRY is listed only while handling and splits only when frozen (`kos_dyn_effect_lists`, `kos_dyn_copy_splits`); `EFFECT` for life would list every TRY of a span at every yield |
| a plain WITH's `leave` does nothing | `leave` takes the `KosXferEvent`. A plain WITH runs `__exit__` for a local signal and runs nothing under a transfer. A WIND or WITH whose thunk is in flight runs nothing under any event: its `leave` takes what the thunk handles to rest in the node (`kos_exc_slot_out`), which keeps its phase and its obligation |
| a GEN freed with its span finishes the generator | the GEN's own unlink frees the node and then finishes the generator (`kos_dyngen_unlink`, `kos_dyngen_finish_owner`). The free touches neither the owner, which is borrowed, nor the state record |
| `kos_dyn_piece_linked` becomes part of `enter` | it stays, a switch with the GEN's one case. ENTERING runs a split point before the piece above it is linked, and the call writes two facts that exist only after the link: the span's bottom, and the demand marks on the piece's frames |
| PROMPT's `handle` ends the prompt | PROMPT has no `handle`. Its end is `eval_prompt_return`, on the return path |
| a yield leaves the span's nodes that carry a skip bit | it leaves the ones that carry `EFFECT` or `WINDS` |
| FOREACH's `leave` takes the step's resume off the frame beneath | it ends the step and leaves the resume, which is the frame's. Every transformation that frees a FOREACH above a frame that stays clears that frame's resume itself |
| the `enter` of a copy in flight runs nothing | it puts the copy's handled exception back on the thread (`kos_exc_slot_in`) and answers NORMAL, with no wait. An after thunk and an `__exit__` run as handlers of the stored exception (`kos_dyn_ob_handle`), so the copy holds the slot as a TRY's copy does |
| the seam search matches a WIND or WITH by phase | `kos_dyn_node_same_phase` answers a `KosSamePhase`: no, yes, or yes where the pair above the two matches (`KOS_SAME_PHASE_IF_ABOVE_MATCHES`). A WIND or WITH whose template was made with a thunk in flight gives the third for a live node in that phase: the node records the phase and not the call, whose frames stand above it. The search takes it as a match beneath a matched pair and as a mismatch at the top of a run, so a continuation applied inside the thunk it was captured in has its seam above the node, and one applied inside a later call of that thunk has it below. The search reads no phase |

### The verbs as built

Each is one switch on the kind in `dynchain.c`, calling a static in the
kind's file. A kind with no case does nothing for that verb.

| Verb | Generic function | Kinds with a static |
| --- | --- | --- |
| capture | `kos_dyn_capture(node, handled)` | all thirteen, `kos_dyn<kind>_capture` |
| apply | `kos_dyn_apply(node)`, today's `kos_dyn_apply_copy` | all thirteen, `kos_dyn<kind>_apply` |
| capture in place | `kos_dyn_keep_node(node)` | FRAME, NS, COLLECT, WIND, WITH, GEN |
| enter | `kos_dyn_enter(ctx, node)` | FRAME, TRY, FINALLY, PARAM, WIND, WITH, GEN |
| has enter | `kos_dyn_node_has_enter(node)`; answers whether the enter has something to do | FRAME, TRY, FINALLY, PARAM, WIND, WITH, GEN |
| leave | `kos_dyn_leave(ctx, node, ev)` | TRY, FINALLY, PARAM, FOREACH, WIND, WITH, GEN |
| unlink | `kos_dyn_unlink_top(ctx, ev)`: leave, off the chain, freed, then what the kind has left to do | WIND, WITH, GEN; any other kind leaves and is freed |
| return into | `kos_dyn_return_into(ctx, node, ev)`, today's `kos_dyn_extent_settle`; answers 1 when a leave finished | WIND, WITH |
| wound out | `kos_dyn_wound_out(node)` | WIND, WITH |
| handle | `kos_dyn_handle(ctx, node, event, val, path, out)` | TRY, FINALLY, GEN, LOOP, FOREACH; WIND and WITH for a raise |
| same phase | `kos_dyn_node_same_phase(live, tmpl)`; answers a `KosSamePhase` | TRY, FINALLY, WIND, WITH |
| piece linked | `kos_dyn_piece_linked(ctx, node, bottom)` | GEN |
| restore | `kos_dyn_restore(ctx, live, copy)`, then the operand segment for every kind | FRAME, FOREACH |
| free, traverse | as today | as today |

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
  calls that kind's function directly, as today.

One flag value is added to `KosDynFlags`: `KOS_DYNF_DUD`, on a
template's node that cannot go back onto a chain, and on its applied
copy. The kind's `enter` raises for it.

### Positions

- **The span's bottom.** The freeze reads it from the state record, and
  the record learns it at the attach through `kos_dyn_piece_linked`.
- **The for-each step.** Its state stays in the FOREACH node.
  `kos_dynforeach_leave` asks the live frame to end the step
  (`kos_dynframe_end_region_step`) and finishes its request, and so
  does `kos_dynforeach_restore`: a FOREACH of the seam's
  run ends its step through `restore`, before the run's frame gives
  its resume up.
- **The restore.** The template's nodes for the seam's run are copied
  by `apply` at the call (`kos_xfer_goal_apply_run`), and at the first
  ATTACHING each live node of the run takes back what its copy holds
  (`kos_dyn_restore`), top first. The goal holds the copies and tests
  no kind but to find the run's frame.
- **The GEN tests on the return and raise paths.**
  - Return (`kos_return_is_region`, `kos_return_is_region_resume`,
    `eval_event_return_at_frame`): they stay. They choose where a
    returning frame's value is delivered, which is the evaluator's work.
    The RETURN case of the GEN in `kos_dyn_handle` goes: nothing
    reaches it.
  - Raise, a GEN at `dyn_top`: `kos_dyngen_handle`. A root GEN converts
    an escaping stop and answers CONSUMED with the boundary raise. A
    flattened GEN converts and passes, and the walk's unlink leaves and
    frees it.
  - Raise, the frame standing on a GEN: `kos_dyngen_frame_raised` in
    `dyn_gen.c`, called by the walk behind a test of `KOS_DYN_CAP_GEN`.
    The conversion precedes the frame's traceback entry, and frame and
    GEN are freed together, so it is not a `handle` after a pop.
- **What a copied thunk in flight records.** `KOS_DYNF_DUD`, set by the
  WIND's and the WITH's capture and keep when the live node carries
  `KOS_DYNF_GOAL_WAIT`.
- **Where a dud fails.** At its `enter`, with the nodes above the seam
  already left, as a provider's refusal does today
  (`test_a_refusal_is_a_failed_enter`). A dud resume fails where its
  kind's `apply` runs: the frame's `enter`, or the restore of the seam's
  frame.
- **A seek from a generator's own context.** The root GEN is the chain's
  root. A seek that reaches it raises `KoskariPromptUnreachable` with
  boundary `generator`, and no transfer starts. A flattened GEN, with
  its consumer beneath it, is crossed as any other node is.

### Gates

Every stage: `make test`, `make test-asan`, `make test-valgrind`.
Counters from `tox -qe perf -- -- --log <scratch>/perf.tsv`, taken at
the stage's parent commit and at the stage, on the kernels the stage
names (`examples/churn/ki/`). A behaviour-free stage keeps
`KOS_TE_DYN_UNWIND_STEP`, `KOS_TE_DYN_HANDLE_ENTER` and
`KOS_TE_RAISE_LOCAL_WALK_ITER` equal.

### Stage 1. One `enter` and one `leave`

- **Changes.**
  - Add `kos_dyn_enter`, `kos_dyn_leave`, `kos_dyn_return_into`.
  - Remove `kos_dyn_apply` as it stands, `kos_dyn_extent_enter`,
    `kos_dyn_extent_leave`, `kos_dyn_effect_in`, `kos_dyn_effect_out`,
    `kos_dyn_uninstall_handler`, `kos_dyn_keep_leave`,
    `kos_dyn_region_leave_exc`, `kos_dyn_param_wind`,
    `kos_dyn_param_unwind`, `kos_dyn_foreach_unwind`,
    `kos_dyn_foreach_keep`.
  - `kos_dynframe_apply`, `kos_dyntry_apply`, `kos_dynfinally_apply` and
    `kos_dyngen_apply` become the kinds' `..._enter`.
    `kos_dynparam_restore` becomes `kos_dynparam_leave`.
  - New statics: the WIND and WITH `enter`, `leave` and `return_into`; the
    TRY and FINALLY `leave` (`kos_exc_slot_out`); `kos_dynforeach_leave`;
    `kos_dyngen_leave`.
  - Callers: `kos_dyn_unlink_top_take`, `kos_dyn_unlink_top_keep`,
    `kos_dyn_release_top`, `kos_dyn_return_into_top`,
    `goal_enter`, `goal_wind_out`, `goal_wind_in`, the generator's
    effect lists.
- **Behaviour.** None. Three points have their own check:
  1. a TRY or FINALLY leaving by a pop or a raise goes through
     `kos_exc_slot_out` where it went through `kos_exc_slot_leave`;
  2. a FOREACH freed by a transfer no longer clears its frame's resume;
  3. `kos_dyn_release_top` passes a node through a switch where it made
     one compare.
- **Proof.**
  - Native tests in `tests/native/test_dynchain.c`: the leave and enter
    of a handling TRY; the leave of a FOREACH with a step in flight
    (request finished, `KOS_FRAME_STEP_COPIED` set, resume kind still
    set); the leave of a plain WITH under a transfer and under a raise;
    a GEN's leave and its unlink (`SystemError` for a root).
  - No existing expectation changes.
  - A `grep` for each removed name comes back empty, and
    `grep -n 'KOS_DYN_FOREACH' koskari/lib/dynchain/dyn_walk.c` does.
  - Kernels: `gen_try`, `gen_wind`, `gen_depth`, `iter_next`,
    `list_each`, `loop`, `raise_unwind`, `wind_plain`, `reset_plain`,
    `shift_abort`.
- **If point 3 costs instructions.** `kos_dyn_release_top` calls
  `kos_dynforeach_leave` under its present test.

### Stage 2. `capture`, `apply` and capture in place per kind

- **Changes.**
  - `kos_dyn_apply_copy` is renamed `kos_dyn_apply`.
  - Each `..._clone` that serves both dispatches today is replaced by a
    static `..._capture` and a static `..._apply` in the same file.
    Each copies its fields itself; neither calls the other.
  - `kos_dynframe_clone` becomes `kos_dynframe_apply`, and
    `kos_dynframe_capture` stops calling it.
  - `kos_dyn_keep_node` gains NS and COLLECT statics.
  - `kos_dyn_node_same_phase` calls a static per kind.
- **Behaviour.** None.
- **Proof.**
  - A native test that, for each kind, the capture of a live node and
    the apply of that capture carry the kind's payload, id and caps.
  - The native tests that call a `..._clone` call the verb instead,
    with the same assertions.
  - `grep -rnE 'kos_dyn[a-z_]*_clone\('` over `koskari/lib` and
    `tests/native` shows only `clone_base`, `clone_head`,
    `clone_segment` and the resume clones.
  - Kernels: `shift_abort`, `shift_amb`, `shift_generator`,
    `reset_plain`.

### Stage 3. `handle` per kind

- **Changes.**
  - `kos_dyn_handle` holds only the switch.
  - `kos_dyntry_handle` and `kos_dynfinally_handle` take the raise as
    `kos_dyn_unwind_raise` does inline today: operands cleared, pc set,
    region disabled, the frame noted on the traceback, the slot
    displaced, the exception installed. `kos_dynfinally_handle` also
    holds the body of `finally_take_control`.
  - `kos_dyngen_handle` and `kos_dyngen_frame_raised` (Positions).
  - Remove `kos_dynnode_raise_handler_pc_for_try_finally` and
    `finally_take_control`.
- **Behaviour.** None.
- **Proof.**
  - Native tests: a flattened GEN passes a raise; a root GEN consumes
    one with the exception converted; a consumed return leaves the value
    on the stack and the pc at the handler.
  - `grep -nE 'IS_(TRY|FINALLY)\('` over `dyn_walk.c` is empty.
  - The traceback tests of
    `tests/reproducers/test_gen_raise_propagation.py` pass unchanged.
  - Kernels: `raise_unwind`, `gen_try`, `branch`, `complex_branch`.

### Stage 4. The cap changes

- **Changes.**
  - `kos_dyn_kind_caps`: PARAM is `EFFECT | MAJOR`; GEN is
    `CATCH | EFFECT | GEN`; TRY is `CATCH | MAJOR`; FINALLY is
    `INTERCEPT | CATCH | MAJOR`.
  - The TRY and FINALLY `handle` statics set `KOS_DYN_CAP_EFFECT` where
    they displace into the slot.
  - Remove `kos_dyn_effect_lists`, `kos_dyn_node_winder`,
    `kos_dyn_copy_splits`, `kos_dyn_region_frozen`,
    `kos_dyn_region_slot`. `kos_dyn_effects_collect_winds`,
    `kos_dyn_span_handles` tests the caps; the copy's pass asks
    `kos_dyn_node_has_enter`.
- **Behaviour.** None. A PARAM whose `enter` fails in a transfer is
  dropped where it was left on the chain for the raise walk; its enter
  rolls its own swap back and its leave does nothing with no saved
  cells, so the two agree.
- **Proof.**
  - Native tests: a TRY has no `EFFECT` when pushed, has it once its
    `handle` consumed a raise, and its capture has it; a resting span of
    two TRYs that handle nothing has an effect count of zero.
  - A `grep` for each removed name comes back empty.
  - Kernels: `gen_try`, `gen_wind`, `gen_depth`, `demand_call_param`,
    `raise_unwind`, `shift_amb`.
- **To check as the stage is written.** `kos_dyn_node_same_phase`
  compares the caps word first. A live TRY that is handling and its
  frozen copy must still match once both carry `EFFECT` and the slot
  comparison goes.

### Stage 5. Resume duds

- **Changes.**
  - `kos_dud_resume_kind` in `dyn_frame.c`: a capture object holding the
    name of the kind it stands for, and an `apply` that raises
    `RuntimeError` "cannot apply a continuation across native frame
    '<kind>'".
  - The four await kinds (`coroutine_await_kind`, `defer_await_kind`,
    `stepper_await_kind`, `kos_await_revive_resume_kind`) take
    `kos_resume_dud_capture` as their `capture`.
  - `iter_pending_capture` answers a dud for a waiting kind with no
    `capture`. Only transforms set an unacquired source, and every
    transform step kind has a `capture`, so nothing in the tree reaches
    it.
  - Remove `kos_dynframe_capturable`.
  - The uncloneable arm of the seam's run copy stays, as the
    check of an invariant, and its test with it.
- **Behaviour.** A capture across a frame whose resume kind has neither
  a `capture` nor a `clone` succeeds. Applying it raises, from the
  frame's `enter` or from the restore. No Koskari source is known to
  reach either.
- **Proof.**
  - `test_capture_refuses_uncapturable_frame` in
    `tests/native/test_resume.c` changes by design: its probe kind takes
    the dud capture; the capture succeeds, the copy's resume is held
    under the capture kind, and `kos_dyn_enter` of the applied copy
    raises by the kind's name.
  - `grep -rn 'kos_dynframe_capturable' koskari/lib` and
    `grep -rn 'cannot capture a continuation across' koskari/lib` are
    empty.
  - Kernels: `shift_amb`, `coro_await`, `iter_next`.

### Stage 6. Node duds and the seek

- **Changes.**
  - `KOS_DYNF_DUD`.
  - Remove `kos_dynwind_capturable`, `kos_dyn_with_capturable`,
    `kos_dyn_node_capturable`, `kos_capture_note`.
  - The WIND and WITH `capture` copy a node in flight with its phase and
    set the flag; their `enter` raises `KoskariPromptUnreachable` for
    it, with boundary `before`, `after`, `enter` or `exit` and operation
    `apply`; their `same_phase` matches a template in flight against a
    live node of its id in the same phase, where the pair above the two
    matches (`KOS_SAME_PHASE_IF_ABOVE_MATCHES`).
  - The keep of a WIND or WITH sets the flag on a kept node whose thunk
    a goal waited on.
  - `kos_prompt_seek` loses `capturing` and its walk by parents: a shift
    and an abort both follow the skip links.
    `kos_raise_prompt_unreachable` takes the tag and operation.
- **Behaviour.**

  | Source | Before | After |
  | --- | --- | --- |
  | `call/cc`, `let/cc`, `capture/cc` inside a running `__enter__`, `__exit__`, before or after | `KoskariPromptUnreachable` at the capture | the capture succeeds |
  | that continuation applied inside the same call | not reachable | works: the node in flight is neither left nor entered |
  | that continuation applied after the call returned | not reachable | `KoskariPromptUnreachable` at the application, the live nodes above the seam left |
  | `shift` inside such a call | `KoskariPromptUnreachable` at the shift, the chain whole | the shift succeeds and the call in flight is abandoned, as an `abort` from there abandons it today; applying the continuation raises as above |

- **Proof.**
  - Changed by design: `test_call_cc_inside_a_running_exit`,
    `test_call_cc_inside_a_running_after_thunk` and
    `test_shift_inside_a_running_exit_under_reset`
    (`tests/compile/specials/test_continuations.py`);
    `test_shift_inside_enter_refuses_with_message`
    (`tests/compile/specials/test_reset_shift.py`);
    `test_capture_in_an_after_thunk_is_refused` and
    `test_capture_in_an_exit_is_refused`
    (`tests/reproducers/test_capture_across_steps.py`).
  - Added, `tests/reproducers/test_capture_across_steps.py`: a loop made
    of `call/cc` inside one `__exit__` runs three times with `__exit__`
    entered once; the same inside an after thunk; a capture inside an
    after thunk that an application runs, used inside that thunk; the
    same inside an after thunk a generator's yield runs.
  - A native test that `same_phase` matches a template in flight.
  - `grep -rnE 'capturable|kos_capture_note' koskari/lib tests/native`
    is empty.
  - Kernels: `shift_abort`, `shift_amb`, `shift_generator`,
    `wind_plain`.

### Stage 7. A thunk in flight copied whole

- **Changes.**
  - The WIND and WITH `capture` copy phase, `ENTERED`, the obligation
    with references of its own, and the slot through `handled`. They set
    `KOS_DYNF_DUD` only when the live node carries
    `KOS_DYNF_GOAL_WAIT`. Their `apply` copies the same fields.
  - Their `leave` does not abort a thunk in flight under a keep: the
    node takes its slot off the thread and keeps its phase and
    obligation. `kos_dyn_unlink_top_keep` stops detaching the
    obligation.
  - Their `enter` for a copy in flight that is not a dud puts the slot
    back and answers NORMAL.
  - A WIND or WITH carries `KOS_DYN_CAP_EFFECT` while its slot holds a
    handled exception: set where `kos_dyn_ob_handle` displaces, cleared
    where the slot is given back.
- **Behaviour.** A continuation captured inside a call the node's own
  instruction made, applied after that call returned, runs the copy of
  the thunk's frame on; it returns into the node's copy and the node
  completes. An `__enter__` binds its value and the body runs; an
  `__exit__` or an after thunk finishes the leave with the obligation
  the copy holds. Inside a call a transfer or a generator's winding
  made, the copy stays a dud.
- **Proof.**
  - The tests stage 6 changed to expect a raise at the application
    expect a value.
  - Added: an `__exit__` entered for an exception captures, and inside
    the applied copy `sys.exception()` is the original exception; a
    whole copy applied twice delivers its obligation once per
    application; a thunk a transfer ran stays a dud.
  - A native test that the keep of a WIND in flight holds its
    obligation.
  - Kernels: `wind_plain`, `shift_abort`, `raise_unwind`.
- **If a phase cannot be made whole.** That phase stays a dud as stage 6
  left it. No later stage reads this one.

### Stage 8. A shift and an abort across a GEN

- **Changes.**
  - `kos_prompt_seek` loses its GEN denial (Positions, for the root).
  - `kos_dyngen_keep`: the kept node takes a reference to its owner
    (`KOS_DYNF_OWNER_HELD`), as a capture's copy does.
  - `kos_dyngen_keep` finishes the generator, the node being off the
    chain by then.
- **Behaviour.**

  | Source | Before | After |
  | --- | --- | --- |
  | `abort` across a generator a Koskari frame is stepping | `KoskariPromptUnreachable`, boundary `generator` | the abort goes to its `reset`; the generator is finished |
  | `shift` across one | the same | the continuation holds the generator's span, the GEN and the consumer's frames to the prompt; the generator is finished until the continuation is applied; each application enters a copy of the span |
  | either, from a generator Python is stepping | `KoskariPromptUnreachable`, boundary `generator` | unchanged |

- **Proof.**
  - Changed by design:
    `test_shift_across_generator_raises_prompt_unreachable`
    (`tests/compile/specials/test_reset_shift.py`), whose generator is
    stepped by `next` from Koskari: the reset answers 1.
  - Added: a `for-each` over a generator whose body shifts, the
    continuation applied once and twice; the same from a generator
    Python steps, which still raises; an abort across a stepped
    generator, with a `dyn-wind` in the generator running its after
    thunk.
  - A native test that a kept GEN holds its owner.
  - Kernels: `shift_generator`, `shift_amb`, `shift_abort`.
- **No half.** The seek serves both, and a shift the seek lets through
  must be able to keep the GEN.

### Stage 9. A GEN id per install

Taken on a ruling (Unsettled). No other stage reads it.

- **Changes.**
  - `kos_dyngen_rest` sets the node's id to 0; the id is minted on first
    read, so a generator no continuation captures never mints one.
  - `seam_mirrors_below` loses its GEN branch and its count;
    `kos_chain_common_ancestor` loses `out_gens`;
    `kos_chain_seam_debug_check` loses its GEN branch.
  - The restore covers the seam's run alone.
- **Behaviour.** A continuation applied from inside a generator, in a
  later step than its capture, with the generator stepped from the same
  place, leaves the live span and applies the template's. The span's
  `dyn-wind` and `dyn-with` run their leave and their enter, where
  today they run nothing. That is what the same application does today
  when the later step was made from another frame.
- **Proof.**
  - Added: a generator with a `dyn-wind` around two yields, the
    continuation of the first step applied in the second, the log
    holding the after and before of that application; the same from
    another frame, giving one log.
  - Native tests: a GEN has a new id after it rests; for chains whose
    GENs match, where the seam is.
  - Expected unchanged, their spans holding no winder: the tests of
    `TestGeneratorCapture` in
    `tests/reproducers/test_capture_across_steps.py`.
  - `grep -n 'IS_GEN' koskari/lib/dynchain/xfer_plan.c` is empty.
  - Kernels: `gen_depth`, `gen_try`, `gen_wind`, `iter_next`,
    `iter_send`, `yieldfrom_gen`, `shift_amb`.

### Stage 10. A run of nodes with no skip bit moves as one unit

An experiment for after the work is accepted: a possible optimization,
not part of what is accepted.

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

### Statements each stage makes stale

- `design/EVALUATOR.md`: §5.4, §5.7, §5.10, §6.2 to §6.6, §8.2, and the
  caps table of §11.
- `design/interpreter/capture-across-steps.md`: the function table of
  "The contract", rule 4, and the passages on the seam, the restore and
  the prompt seek.
- `design/JARGON.md`: "dud".
- User pages, from stage 5 on: `docs/reference/specials/` for
  `call/cc`, `let/cc`, `capture/cc`, `shift`, `abort` and `reset`;
  `docs/reference/error-codes.md`; `docs/reference/vm/index.md` and the
  `shift` and `abort` opcode pages; `docs/reference/runtime/koskari-solve.md`;
  `docs/guide/dynamic-extents.md`.
- `docs/corpus/records/solve-invalid.yaml`, record
  `module-solve-amb-in-generator-invalid-001`: `amb` inside a generator
  stepped by `next` runs after stage 8.

### Left out

- The return path's tests of the node beneath a frame.
- The generator's freeze, splice and install, and the provider's claim
  at a step. A GEN's `enter` is the application's; an install does not
  call it.
- An exception class of its own for a failed application.

### Unsettled

- **The ruling stage 9 asks for.** Whether a later-step application
  from inside the generator runs the span's winders. The alternative
  that keeps today's behaviour: the GEN's `same_phase` compares its
  parent's id, which removes the GEN branch of `seam_mirrors_below` and
  keeps the restore's run beneath each GEN.
- **Whether a GEN can be the seam under stage 9.** If never,
  `KosXferRestore.keep_step`, `KosXferGoal.restore_seam` and the `live`
  argument of a resume kind's `apply` go too. If it can, the restore
  keeps one test of `KOS_DYN_CAP_GEN` on the seam. Stage 9's native
  test of where the seam is decides it.
- **`test_abort_across_a_generator`**
  (`tests/reproducers/test_abort.py`). Its generator is consumed by
  `(list ...)`. If `list` steps it through Python the expectation
  stands; if the step is flattened the reset answers 9 after stage 8.
  Not run.
