# The transfer on the chain

**Draft for discussion.** Nothing here is scheduled.

A value returning down the chain is handed to the node it returns into.
WIND and WITH take their handlers' results that way. A transfer that
runs a wind or unwind handler stands on the chain as a node beneath
that handler, takes the handler's return, and goes on. A continuation
captured inside the handler then holds the transfer.

**See also:** [dynnode-reunification.md](dynnode-reunification.md) (the
node verbs and caps); [capture-across-steps.md](capture-across-steps.md)
(the capture and apply contract);
[extent-wind-unwind.md](extent-wind-unwind.md);
[EVALUATOR.md](../EVALUATOR.md) §5 (control transit), §6 (transfer
goals), §8.2 (resumes).

## Terms

- **Handler.** What a node runs as it is entered or left: a dyn-wind's
  before or after segment, a with's `__enter__` or `__exit__`. A wind
  handler runs on the way in, an unwind handler on the way out.
- **Plan.** The state of one transfer in progress: what `KosXferGoal`
  holds today.
- **Destination.** Where a transfer is going and what it carries, with
  nothing about the chain it started on.
- **LCA pivot.** The node a transfer leaves down to and attaches its
  target at (`goal->seam` in the code).

## 1. The return intercept

### The rule

A value delivered to the chain goes to the node at `dyn_top`:

| Node at `dyn_top` | Takes the value |
| --- | --- |
| a frame | through its resume, or on its stack |
| a node that takes returns | through its return-into verb |
| any other node | not at all: the frame beneath takes it, as a frame does |

"Takes returns" is a cap, tested once by each deliverer. It is not
`KOS_DYN_CAP_INTERCEPT`, which offers a return, a break or a continue
to a FINALLY on their way out.

### The verb

`kos_dyn_return_into(ctx, node, val, ev)` carries the value, owned.
The node's static does what the kind does with it and answers as it
does now: whether a leave finished and the node is to be unlinked.

### The failure

A raise out of the frame above reaches the node through the raise
walk's offer (`kos_dyn_handle`), before the walk reaches the frame
beneath or that frame's resume. That is the node's equivalent of a
resume taking NULL with the error set.

### The deliverers

| Deliverer | Where |
| --- | --- |
| a frame's return | `eval_parent_return_deliver_impl` |
| the revive of an await | `revive_await` |
| the revive of a yield | `revive_yield` |
| a send into a generator that Koskari code steps | `agen_iter_drive` |
| a transfer's delivery | `goal_deliver` |
| a generator's winding in | `goal_wind_in` |

Each asks the rule's one question and hands the value over. None
tests a frame's resume or pushes on a frame's stack itself: that is the
frame's answer.

A node meets two of them: a frame's return, and the revive of an
`__enter__` or `__exit__` the node awaited with no frame above it.

Three keep something of their own around the hand-over:

- A frame's return goes straight to the resume when the frame is at
  `dyn_top`.
- The revive of a yield and the send replace the placeholder the
  suspended yield left on the stack.
- The send hands over only when the context is running; one that is
  not takes the value at its entry.

### What it replaces

Each deliverer writes the frame's rule out: a resume kind on the frame
means stage the value, none means push it. A returning frame also
picks its destination from the frame beneath and tells the node on top
afterwards, with no value (`kos_dyn_return_into_top`); the node fetches
the value from wherever it was put.

## 2. WIND and WITH on the intercept

| Node | Handler | What it does with the value |
| --- | --- | --- |
| WIND | before, after | releases it |
| WITH | `__enter__` | binds it to the with's name |
| WITH | `__exit__` | reads its truth against the stored exception |

Removed:

- `kos_dyn_wind_call_done`, which takes the result from the pending
  slot or pops it from the live block.
- The same fetch in `kos_dyn_with_bind_entered` and in the with's
  finish of a leave.
- A handler's result in the context's pending slot. The slot is then a
  frame's resume's alone, and the prologue no longer meets a handler's
  result there ahead of a transfer.

A frame beneath the node that is itself waiting on a resume is not
touched by the handler's return.

## 3. The transfer node

Working name; a better one is wanted.

### What it is

A minor node, pushed by a transfer as it starts a handler, directly
above the node whose handler it is:

```
handler's frame
transfer node        <- takes the handler's return
WIND or WITH         <- being entered or left by the transfer
...
```

A handler the frame's own code starts has no transfer node: its frame
stands directly on its WIND or WITH and returns into that.

### What it holds

| Field | Live node | Template copy |
| --- | --- | --- |
| plan | the transfer in progress | blank |
| destination | set | set |

### Its verbs

- **return-into.** Passes the value to the node beneath as that node's
  handler result, under the transfer's event, then unlinks itself and
  goes on with the plan. A copy with a blank plan builds one first:
  from its destination, against the chain it stands on.
- **handle (raise).** The handler raised and did not catch. The node
  releases its plan and passes. For a generator's yield it makes the
  span whole and raises at the yield.
- **leave, unlink, free.** Release the plan. An inner transfer that
  leaves through the node ends the outer one by unlinking it.
- **capture.** Copies the destination and leaves the plan blank. A
  transfer whose destination cannot be copied makes a dud: the
  transfer node is the dud, by its own state.
- **apply.** Copies the destination.

### Destinations

| Transfer | Destination | A copy can hold it |
| --- | --- | --- |
| a continuation's application | the continuation and the value | yes |
| an abort | the tag and the value | yes |
| a shift | the tag, the handler, and the continuation it is building | open |
| a generator's yield, winding out | the generator and the value yielded | open |
| a generator's step, winding in | the rest of the generator's span | open |

### What a capture inside a transfer's handler then does

Applied while the handler is still running, the live transfer node is
beneath the LCA pivot and is kept, plan and all.

Applied after that run of the handler ended, the copied handler
finishes, returns into the copied transfer node, and the node goes to
its destination from where it stands:

- **A continuation.** It is applied from there. Whatever applied the
  captured continuation gets no return.
- **A tag.** The abort goes to the nearest prompt of that tag on the
  chain it stands on; with none, the existing unreachable-prompt error.

### What it replaces

- The list of plans on the context while a handler runs: `outer`,
  `frontier`, `frontier_id`, `voided_outer`.
- `KOS_DYNF_GOAL_WAIT`, `goal_wait`, `goal_end_wait`,
  `goal_void_outers_on`.
- `kos_xfer_goal_waits_on`, `kos_xfer_goal_thunk_died`,
  `kos_xfer_goal_wind_thunk_failed`, and the comparison of `dyn_top`
  with the frontier.
- `KOS_DYNF_DUD` on WIND and WITH. Neither kind tells a transfer's
  handler from the frame's own.
- The refusal of a continuation captured inside a transfer's handler,
  for every destination a copy can hold.

### What stays on the context

A transfer that has not reached a handler: one started in the raise
path, or where the calling frame may still be written to, is held for
the next prologue to start.

## Open questions

1. The node's name.
2. One entry or two: the value through return-into and the raise
   through handle, as nodes have it, or one entry taking a value or
   NULL, as resumes have it.
3. The cap. `KOS_DYN_CAP_LEAVES` says a node reacts to a return into
   it, and also that it carries an obligation slot. The transfer node
   needs the first and has no use for the second.
4. A shift's abort captured part way: the continuation it carries is
   half built.
5. A generator's winding captured part way: there is one span.
6. A copy whose transfer was entering: the chain it stands on holds
   part of the target, the top copy half entered. Finding the LCA pivot
   again must take that copy as it is.
7. A delimited capture whose LCA pivot lies outside the captured
   region: is "go to the destination from where the copy stands" the
   behaviour wanted?
8. Code that looks beneath a handler's frame for its node finds a
   transfer node first when a transfer started the handler: the LCA
   search's rule about the frames a handler runs in, and a generator's
   winding.

## Stages

1. The return intercept: the cap, the verb's value, the six
   deliverers.
2. WIND and WITH take their handlers' results through it.
3. The transfer node holds a plan while a handler runs; the frontier
   and the wait mark go.
4. The transfer node's capture by destination; the refusal narrows to
   the destinations a copy cannot hold.
