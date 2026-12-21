# Koskari: `with` and `dyn-with` (Context Manager) Design

This document specifies the context-manager forms that stress-test dynamic-extent
extensibility while keeping semantics crisp and VM-friendly. It defines the
opcode contracts, stack/block behaviour, dynamic-chain integration, and
transfer-goal rules.

**See also:** [OPCODES.md](../OPCODES.md) (opcode reference), [extent-wind-unwind.md](extent-wind-unwind.md)
(extent contract and unlink), [execution-invariants.md](execution-invariants.md).

WITH nodes (`with`, local to its body, and `dyn-with`, which continuation transfers run, told apart by `KOS_DYN_CAP_WINDS`, which only a dyn-with carries) answer the same extent contract as WIND: `kos_dyn_enter` / `kos_dyn_leave` answer NORMAL, REPROLOGUE, AWAIT, or RAISE, `return_into` takes a returned `__enter__` / `__exit__` result off the block, and the node leaves the chain only through `kos_dyn_unlink_top`.


## Goal

- **`with`**: Local to its body. `exit` runs on normal completion, on a
  raise, and on a return, break or continue through it. A continuation
  transfer runs neither `exit` nor `enter`: a transfer out of the body
  unlinks the node, and a transfer back into a captured body does not
  re-enter it (Rule 1).
- **`dyn-with`**: Full wind/unwind participation for continuation
  transfers (shift/reset and undelimited call/cc), including re-entry.

Both forms are **auto-async**: enter/exit may return awaitables; the VM flattens
them like CALL.


## Surface forms

### `with`

```
(with [name? expr] body...)
```

- `expr` evaluates to a context-manager-like object `mgr`.
- Optional `name` binds the enter value.
- The overall expression value is the body's value, or `None` when `exit`
  swallows an exception.

### `dyn-with`

```
(dyn-with [name? expr] body...)
```

Same as `with`, but a transfer goal leaving the extent runs `exit`, and
one attaching it runs `enter` again.


## Bytecode / opcodes

Two opcode families, each taking an optional binding name (or `None`) as
argument.

### `with` opcodes

- `PUSH_WITH <name-or-None>`
- `POP_WITH`

### `dyn-with` opcodes

- `PUSH_DYN_WITH <name-or-None>`
- `POP_DYN_WITH`

The argument is a constant-pool reference to a symbol/string name, or a
dedicated `None` sentinel. See [OPCODES.md §18.1](../OPCODES.md#181-context-managers-with--dyn-with).


## Dynamic chain nodes

One dyn node kind serves both forms:

- `KOS_DYN_WITH` -- context manager extent. PUSH_WITH pushes it without `KOS_DYN_CAP_WINDS`; PUSH_DYN_WITH pushes it with the cap.

### Node payload (minimum)

- `mgr`: the context manager object
- `enter`: resolved enter callable (sync or async, chosen by presence heuristic;
  cached)
- `exit`: resolved exit callable (sync or async; recommended to cache)
- `entered`: bool (false until enter succeeds)
- `name`: optional binding name (or null)
- `resume_pc`: PC to resume at after the with body (pop_pc + 1); stored at push
  time from the WITH extent, so the evaluator does not look it up at unwind
- `stack_block`: reference/handle to the operand-stack block created for the body
- caps: `KOS_DYN_CAP_WINDS` for a dyn-with, absent for a with

### Invariants

- The node owns exactly one operand stack block.
- Enter/exit are invoked at most once per dynamic extent instance; each copy
  a continuation attaches is an instance of its own.
- Stack restoration is structural: pop the owned stack block; no height-mark
  arithmetic.


## Stack / block semantics

Koskari’s operand stack is block-structured. `with` and `dyn-with` push a fresh
block for the body.

### Rationale

- The body may abend (exception or non-local exit).
- The manager may swallow an exception.
- An independent operand stack segment ensures a clean, deterministic restore
  without tracking marks.

### Result value

- The overall expression result is the body's value: POP_WITH stores it on
  the node as the pop's value and the unlink pushes it once exit has run.
- When exit swallows an exception the body produced no value, and the
  result is `None`.
- **Exit return is never the with value.** The value returned by `exit` (or
  `__aexit__`) is used **only** for swallow logic (exception and truthy means
  swallow). The VM never leaves the exit return on the stack as the
  with-expression value; it is consumed and then the stored body value (or
  `None` on a swallow) is pushed. Both the sync path and the async exit path
  (sync completion and resume) enforce this.


## Enter/exit protocol and transparent async

### Method names

The VM resolves context-manager methods by name. Standard names are the Python
attribute names: `__enter__`, `__aenter__`, `__exit__`, `__aexit__`. These are
the conventional names; the VM looks them up on the manager object.

### Sync vs async heuristic

Protocol is chosen at **runtime** by checking for **presence** of the async
methods. If the manager has `__aenter__` (and typically `__aexit__`), use the
async protocol; otherwise use `__enter__`/`__exit__`. Koskari uses a single
opcode path for both `with` and `dyn-with`; the compiler does not choose
sync vs async (unlike sibilant-ceval, which had separate `with` and
`await-with` opcodes).

### Caching

Cache the resolved callables (or the protocol choice plus bound methods) so we
avoid repeated lookup. The node payload’s `enter` and `exit` fields hold these
**resolved** callables (either the sync or async pair) after the presence check.

### Prior art

In sibilant-ceval, two opcodes (PUSH_WITH and PUSH_AWAIT_WITH) were used and
handlers were resolved via `PyObject_VectorcallMethod` with the four names
`__enter__`, `__aenter__`, `__exit__`, `__aexit__` (see sibceval/lib/ceval.c:
context_enter, context_exit, get_await_enter, get_await_exit, and init).
Koskari uses a single opcode path and chooses protocol by presence check (and
cache) instead of at compile time.

### Koskari callables

The resolved enter/exit may be **Koskari callables** (e.g. KosFunction or
KosExpression), not only Python callables. Invoke them via normal **CALL**
semantics: the evaluator runs the call to completion. Any internal **AWAIT** is
handled by the existing drive loop (transparent async). So “flatten” or “inline”
means no special execution mode — we CALL and run until return (or exception).
The bound methods (or wrapper callables) are what we store and call; if they
return an awaitable (e.g. from Python or from Koskari code that yields one), we
auto-await as usual.


## Opcode contracts

### PUSH_WITH \<name-or-None\>

**Stack before:** `[..., mgr]`

**Behaviour:**

1. Pop `mgr`.
2. Resolve enter/exit by protocol heuristic (`__enter__`/`__exit__` vs
   `__aenter__`/`__aexit__`); cache at least exit (and enter if desired).
3. Call `enter`; if it returns an awaitable, auto-await.
4. On success, set `entered = true`.
5. If `name` provided: bind enter result into the current namespace under `name`.
6. Push a new operand stack block for the body.
7. Look up the WITH extent at the current PC; compute `resume_pc = pop_pc + 1`.
8. Push `KOS_DYN_WITH` on the dynamic chain with `resume_pc` stored on the node.

**Stack after:** Body executes in a fresh stack block.

**Failure in enter:** If `enter` raises, no dyn node is installed, no stack block
is pushed, and the exception propagates.


### POP_WITH

**Behaviour (normal exit):**

1. Call `exit` in the no-exception form (see “Exit calling convention”).
   Auto-await if needed.
2. Pop the operand stack block owned by the node.
3. Pop the dyn node.
4. Push the stored body value as the value of the `with` expression.

**Behaviour (exception unwinding):** When leaving due to an exception inside the
body, the runtime enters the exception path for the nearest active `with`
extent:

1. Call `exit(exc_type, exc_val, tb)`; auto-await if needed.
2. If `exit` indicates **swallow**:
   - clear exception state
   - pop the owned stack block
   - pop the dyn node
   - push `None`
   - set frame PC to the node's `resume_pc` (instruction after POP_WITH)
   - resume execution at the post-with continuation point
3. Otherwise:
   - pop the owned stack block
   - pop the dyn node
   - re-raise / propagate

**Async exit — evaluator flow:** The leave (`kos_dyn_with_leave`) sets the
node to `KOS_WITH_PHASE_PENDING_EXIT_AWAIT` and calls `exit` through
`KosContext_Call` with no resume. A value in hand is settled by
`KosContext_Settle` and classified for swallow at once; a raise from
`exit` propagates in place of the exception it was handling; anything else
(an awaitable such as `__aexit__`'s, or an installed Koskari frame) leaves
the node on the chain. The exit result must **not** become the
with-expression value.

- **Sync completion:** The exit result settled in one step and was pushed. The node's leave classifies it at once
  (`kos_dyn_return_into` pops it; a swallow leaves a SWALLOWED obligation), and the unlink
  (`kos_dyn_unlink_top`) drops the owned segment, pops the WITH node, sets
  the frame PC to `resume_pc`, and pushes the stored body value (`None`
  after a swallow).
- **Suspend:** The leave answers AWAIT; the node stays on the chain in
  `KOS_WITH_PHASE_PENDING_EXIT_AWAIT` holding the exception it is handling
  in its obligation slot. The evaluator returns `KOS_RES_AWAIT`. The driver
  sends the await result and re-enters `koskari_eval`. On re-entry,
  **revive** runs before the next opcode: `revive_await` pushes the send
  value, then `kos_dyn_return_into_top` finishes the leave of the node at `dyn_top` (pops that
  value, applies swallow) and unlinks it, which drops the segment, pops the
  node, sets the PC, and pushes the body value, `None` after a swallow (or
  re-raises the stored exception when `__exit__` did not swallow).
  Execution then continues at the instruction after POP_WITH with that
  value as the with value.

So the exit return is never observable as the with-expression result; it is
only used internally for swallow and then discarded in favour of the body
value (`None` after a swallow).


### PUSH_DYN_WITH \<name-or-None\>

Same as PUSH_WITH, except:

- Pushes the `KOS_DYN_WITH` node with `KOS_DYN_CAP_WINDS`.
- A transfer goal leaving the node runs `exit`, and one attaching it runs `enter` (ENTERING), as for a WIND or PARAM.


### POP_DYN_WITH

Same as POP_WITH for normal and exception unwind.


## Exit calling convention

The VM always uses the Python convention:

- `exit(exc_type, exc_val, tb)`; return value truthy means swallow.
- Normal exit passes `(None, None, None)`.


## Continuation / non-local transfer rules

### Rule 1: `with` is local to its body

A `with` node carries no `KOS_DYN_CAP_WINDS`, and a transfer runs nothing
of it. A continuation transfer (delimited or undelimited) that LEAVES
through an active `with` is not refused: the goal unlinks the node with
`KOS_XFER_EVENT_TRANSFER`, which does not ask it to leave, so `exit` does
not run (a call of its in flight is aborted). A shift's abort leaves a
`with` in the region this way, but keeps one whose `enter` or `exit` is
in flight as it stands. A transfer that ATTACHES a segment
containing a `with` does not run `enter`: the node is not a split point,
so ENTERING never reaches it.

WITH nodes are cloneable and may be captured in a chain segment. A copy of
a `with` is the extent its body already entered: it keeps the entered
state, and runs `exit` when that copy's body leaves it locally (completes,
raises, returns, breaks or continues). A `with` whose `enter` or `exit` is
in flight is copied whole, in that phase with what it stored: it matches
the live node while that same call runs, and a copy of it attached once
the call is over takes the return of the call's copy and completes. A
call a transfer made, a `dyn-with`'s, returns to that transfer: its copy
is a dud (`KOS_DYNF_DUD`), which raises `KoskariPromptUnreachable` where
a transfer comes to enter it.

### Rule 2: `dyn-with` participates in transfer goals

A `dyn-with` node answers the extent contract like a wind: when a goal
LEAVES through it, `kos_dyn_leave` runs `exit` (the no-exception
form; a transfer is not a raise); when a goal ATTACHES a segment containing
it, ENTERING runs `enter` and re-binds `name` if present, with only the
extents outside it on the chain. A copy of a `dyn-with` starts not
entered, and the transfer enters it afresh.

**Suspension:** `enter` / `exit` may suspend (auto-await). The leave or
enter answers AWAIT, the goal waits on the node, the driver receives
`KOS_RES_AWAIT`, and on the next `koskari_eval` the revive returns into the node
and the prologue's goal drive continues from the node it waited on. See
[extent-wind-unwind.md](extent-wind-unwind.md) for the contract and
[EVALUATOR.md §6](../EVALUATOR.md) for the driver.

**Wind/unwind ordering:** Unwind runs exit steps from **innermost** to
**outermost**. Wind runs enter steps from **outermost** to **innermost**. This
matches the ordering described in [extent-wind-unwind.md](extent-wind-unwind.md)
for other extent kinds; no special case for dyn-with.

**Notes:**

- Re-entry creates a fresh dynamic extent instance; copies of a
  continuation share no mutable node state.


## Interaction with other extents

### Exceptions

- With extents must be discoverable during exception dispatch/unwind.
- Swallowing must clear the exception state and resume at the post-with point.

### Loops (break/continue)

- If break/continue exits the with body, treat as normal non-exception exit: run
  `exit(no-exc)` and restore the stack block.

### Yield / yield-from

- If leaving the with body due to generator close/throw, `exit` must run as
  part of unwind.


## Compiler notes

- `PUSH_*_WITH <name>` should subsume the “bind enter result” behaviour so the
  compiler does not need to emit separate VAR_BIND sequences.
- The with body should compile as a normal block that ends with a `POP_*_WITH`
  at the structurally correct exit point(s).
- The body's last value is the expression value, so the compiler carries it
  to POP_WITH, which stores it on the node across the exit call.


## Required tests (minimal)

### `with`

1. Normal enter/exit; expression returns the body's value.
2. Exception inside body; exit sees exception; swallow = false ⇒ exception propagates.
3. Exception swallowed; stack restored; execution resumes; expression yields None.
4. Break/continue exits body; exit runs; stack restored.
5. A continuation transfer out of the body runs no exit, and one back into
   the captured body runs no enter; the copy's body exits locally through
   exit.
6. Async enter/exit: VM awaits enter then body then exit; expression returns
   the body's value (sync completion and suspend/resume paths). Opcode tests:
   `tests/lib/opcode/test_with.py` (sync and async). Special-form tests:
   `tests/compile/specials/test_with.py` (sync and async).

### `dyn-with`

1. Continuation capture inside `dyn-with`; invoke outside; enter/exit run on
   transfer; binding correct.
2. Multi-shot invoke twice; no shared mutable state; no double-exit.
3. Async enter/exit that suspends; correct resume.


## Non-negotiable invariants

- Stack restoration for with bodies is structural (block push/pop), never
  arithmetic marking.
- `with` is local to its body: a continuation transfer runs neither its exit nor its enter; capture of a chain containing a WITH node is permitted, and the copy exits when its body leaves it locally.
- `dyn-with` carries `KOS_DYN_CAP_WINDS` and winds/unwinds on every continuation transfer through it.
- Expression value is the body's value, or `None` when exit swallowed an
  exception.
- Enter failure installs no dyn node and no stack block.
- Swallowing clears exception state and resumes normally.
